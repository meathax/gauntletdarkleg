"""Offline texture enhancement worker. Frozen with ONNX Runtime; no user Python required.

Only the native world-texture upload path consumes this cache. UI bindings stay original.
Original game data is read-only. Completed packs are published via an atomic CURRENT file.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import sys
import time

import numpy as np
from PIL import Image, ImageFilter
import onnxruntime as ort

ROOT=Path(__file__).resolve().parents[2]
sys.path[:0]=[str(ROOT/'tools'),str(ROOT/'tools/scene_export')]
import gdl_disk
from export_scene import decode_texels

VERSION='gdl-sr-v1'
def identity(rgba,width,height):
    value=14695981039346656037
    for c in struct.pack('<II',width,height)+rgba:
        value=((value^c)*1099511628211)&0xffffffffffffffff
    return f'{value:016x}'

def atomic(path,data):
    tmp=path.with_suffix(path.suffix+'.tmp')
    tmp.write_bytes(data); os.replace(tmp,path)

def catalogue(disk,cancel_check=lambda:None):
    entries={e.path.lower():e.path for e in disk.entries() if not e.is_directory}
    seen={}; unsupported=[]
    for low,path in sorted(entries.items()):
        cancel_check()
        if not low.endswith('/objects.rom') or low.startswith('/movies/'): continue
        b=disk.read_file(path)
        if len(b)<104: continue
        ver=struct.unpack_from('<I',b,64)[0]
        if ver not in (0,0xf00b0001):
            unsupported.append(dict(path=path,reason=f'objects version {ver:#x}')); continue
        no,nt=struct.unpack_from('<II',b,96); start=104+no*140
        if nt>16384 or start+nt*80>len(b): raise ValueError(f'Invalid texture table: {path}')
        tp=entries.get(low[:-11]+'textures.rom')
        if not tp: continue
        raw=disk.read_file(tp)
        for i in range(nt):
            rec=b[start+i*80:start+(i+1)*80]
            _,_,fmt,flags,ww,hh,off=struct.unpack_from('<4B2HI',rec)
            if not (0<ww<=256 and 0<hh<=256) or fmt in (5,6,7,14) or fmt>=15: continue
            end=off+ww*hh*(2 if fmt>=8 else 1)
            if end>len(raw): continue  # runtime aliases resolve against their owning file
            rgba=decode_texels(raw[off:end],fmt,struct.unpack_from('<12I',rec,32))
            key=identity(rgba,ww,hh)
            translucent=any(rgba[j] not in (0,255) for j in range(3,len(rgba),4))
            kind='effects' if translucent or flags&0x20 else 'terrain' if '/levels/' in low and min(ww,hh)>=64 else 'player' if '/players/' in low else 'items'
            # Shared pixels get the more conservative treatment.
            priority={'effects':0,'player':1,'items':2,'terrain':3}
            r=seen.get(key)
            if r is None: seen[key]=dict(key=key,width=ww,height=hh,rgba=rgba,kind=kind,path=tp,index=i,offset=off)
            elif priority[kind]<priority[r['kind']]: r['kind']=kind
    return list(seen.values()),unsupported

def extend_rgb(im):
    a=np.asarray(im); rgb=a[:,:,:3].copy(); valid=a[:,:,3]>0
    for _ in range(max(im.size)):
        if valid.all() or not valid.any(): break
        acc=np.zeros(rgb.shape,np.float32); count=np.zeros(valid.shape,np.float32)
        vp=np.pad(valid,1); rp=np.pad(rgb,((1,1),(1,1),(0,0)))
        for dy,dx in [(-1,0),(1,0),(0,-1),(0,1)]:
            v=vp[1+dy:1+dy+im.height,1+dx:1+dx+im.width]
            acc+=rp[1+dy:1+dy+im.height,1+dx:1+dx+im.width]*v[:,:,None]; count+=v
        take=(~valid)&(count>0); rgb[take]=(acc[take]/count[take,None]+0.5).astype(np.uint8); valid|=take
    return rgb

def upscale(r,sessions):
    ww,hh=r['width'],r['height']; im=Image.frombytes('RGBA',(ww,hh),r['rgba']); rgb=extend_rgb(im)
    terrain=r['kind']=='terrain'; pad=32
    x=np.pad(rgb,((pad,pad),(pad,pad),(0,0)),mode='wrap' if terrain else 'edge')
    h,w=x.shape[:2]; x=np.pad(x,((0,(-h)%64),(0,(-w)%64),(0,0)),mode='wrap' if terrain else 'edge')
    session=sessions['terrain' if terrain else 'general']; inp=x.astype(np.float32).transpose(2,0,1)[None]/255
    y=session.run(None,{session.get_inputs()[0].name:np.ascontiguousarray(inp)})[0][0].transpose(1,2,0)
    y=np.clip(y[pad*4:pad*4+hh*4,pad*4:pad*4+ww*4]*255,0,255)
    size=(ww*4,hh*4); lz=np.array(Image.fromarray(rgb).resize(size,Image.Resampling.LANCZOS),dtype=np.float32)
    strength={'terrain':0.85,'player':0.8,'items':0.95,'effects':0.4}[r['kind']]
    y=strength*y+(1-strength)*lz
    if r['kind']=='player':
        target=np.array(Image.fromarray(rgb).filter(ImageFilter.GaussianBlur(0.45)),dtype=np.float32)
        for _ in range(4):
            err=target-y.reshape(hh,4,ww,4,3).mean(axis=(1,3))
            y=np.clip(y+np.stack([np.array(Image.fromarray(err[:,:,c]).resize(size,Image.Resampling.BILINEAR)) for c in range(3)],axis=2),0,255)
    result=Image.fromarray((y+0.5).astype(np.uint8)).convert('RGBA')
    result.putalpha(im.getchannel('A').resize(size,Image.Resampling.LANCZOS))
    return result

def main():
    p=argparse.ArgumentParser(); p.add_argument('--disk',type=Path,required=True); p.add_argument('--out',type=Path,required=True)
    p.add_argument('--models',type=Path); p.add_argument('--inventory',action='store_true'); p.add_argument('--limit',type=int,default=0)
    a=p.parse_args(); a.out.mkdir(parents=True,exist_ok=True)
    lock=None
    if not a.inventory and os.name=='nt':
        import msvcrt
        lock=(a.out/'generation.lock').open('a+b');lock.seek(0)
        try:msvcrt.locking(lock.fileno(),msvcrt.LK_NBLCK,1)
        except OSError:raise RuntimeError('Texture enhancement is already running for this data folder')
    last_progress=0.0
    def check_cancel():
        if (a.out/'cancel').exists(): raise InterruptedError('Texture enhancement cancelled; original textures remain available')
    def progress(n,total,message):
        nonlocal last_progress
        now=time.monotonic()
        if n==0 or n==total or now-last_progress>=0.15:
            atomic(a.out/'progress.txt',f'{n}\n{total}\n{message}\n'.encode('utf-8'));last_progress=now
    check_cancel()
    progress(0,0,'Reading game textures')
    rows,unsupported=catalogue(gdl_disk.FsysDisk(a.disk),check_cancel)
    summary=dict(version=VERSION,count=len(rows),unsupported=unsupported,classes={k:sum(r['kind']==k for r in rows) for k in ['terrain','player','items','effects']})
    atomic(a.out/'inventory.json',json.dumps(summary,indent=2).encode())
    print(json.dumps(summary),flush=True)
    if a.inventory: return
    if not rows: raise ValueError('No supported game textures found')
    models=a.models or Path(sys.executable).parent/'models'
    hashes={name:hashlib.sha256((models/(name+'.onnx')).read_bytes()).hexdigest() for name in ['general','terrain']}
    recipe=hashlib.sha256((VERSION+json.dumps(hashes,sort_keys=True)).encode()).hexdigest()[:16]
    name=VERSION+'-'+recipe; pack=a.out/name; pack.mkdir(exist_ok=True)
    opts=ort.SessionOptions(); opts.enable_mem_pattern=False; opts.intra_op_num_threads=4
    providers=['DmlExecutionProvider','CPUExecutionProvider'] if 'DmlExecutionProvider' in ort.get_available_providers() else ['CPUExecutionProvider']
    class LazySessions(dict):
        def __missing__(self,key):
            check_cancel()
            value=ort.InferenceSession(str(models/(key+'.onnx')),sess_options=opts,providers=providers)
            self[key]=value
            return value
    sessions=LazySessions()
    selected=rows[:a.limit] if a.limit else rows
    for i,r in enumerate(selected):
        check_cancel()
        target=pack/(r['key']+'.png')
        good=False
        if target.exists():
            try:
                with Image.open(target) as check: check.load(); good=check.size==(r['width']*4,r['height']*4) and check.mode=='RGBA'
            except Exception: pass
        if not good:
            im=upscale(r,sessions); tmp=target.with_suffix('.tmp'); im.save(tmp,format='PNG'); os.replace(tmp,target)
        progress(i+1,len(selected),f"Upscaling textures: {i+1} / {len(selected)}")
    receipt=dict(summary,models=hashes,recipe=recipe,complete=not a.limit,generated=len(selected),providers=providers,
                 entries=[{k:v for k,v in r.items() if k!='rgba'} for r in selected])
    atomic(pack/'manifest.json',json.dumps(receipt,indent=2).encode())
    if not a.limit: atomic(a.out/'CURRENT',(name+'\n').encode())
    progress(len(selected),len(selected),'Enhanced textures ready' if not a.limit else 'Partial diagnostic cache; not published')

if __name__=='__main__':
    try: main()
    except Exception as e:
        if '--out' in sys.argv:
            try:atomic(Path(sys.argv[sys.argv.index('--out')+1])/'error.txt',str(e).encode('utf-8'))
            except Exception:pass
        print(str(e),file=sys.stderr,flush=True); sys.exit(1)
