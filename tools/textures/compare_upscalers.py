"""Reproducible 4x model comparison on the player's extracted assets, never image generation.

Dependencies and downloaded models stay in --work; generated assets are not a shipping pack.
RGB inference uses wrapped context for tiling surfaces and edge context for sprites.
All methods share the same resized alpha, isolating RGB quality from cutout changes.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

p = argparse.ArgumentParser()
p.add_argument('--work', type=Path, required=True)
a = p.parse_args()
w = a.work.resolve()
sys.path.insert(0, str(w/'python'))
import numpy as np
from PIL import Image, ImageDraw, ImageFont
import onnxruntime as ort

SAMPLES = [
    ('terrain_moss','09_0013.png','Terrain - moss',True),
    ('terrain_stone','09_0007.png','Terrain - stone',True),
    ('water_candidate','09_0026.png','Swamp surface candidate*',True),
    ('health_apple','15_0034.png','Health food - apple',False),
    ('health_meat','15_0157.png','Health food - drumstick',False),
    ('potion','15_0212.png','Potion pickup',False),
    ('powerup','15_0224.png','Skull powerup',False),
    ('character','01_0013.png','Sorceress face texture',False),
    ('effects','15_0103.png','Fire effect frame',False),
]
methods = ['Nearest','Lanczos','RealESRGAN','Anime6B','TextureDAT']
for folder in ['inputs','RealESRGAN','Anime6B','results']:
    (w/folder).mkdir(exist_ok=True)
prepared = {}
pad = 32
for key,file,label,wrap in SAMPLES:
    src = Image.open(w/'originals'/file).convert('RGBA')
    rgb = np.array(src)[:,:,:3].copy()
    valid = np.array(src)[:,:,3] > 0
    # Propagate colour into transparent texels, without changing alpha or opaque texels.
    for _ in range(max(src.size)):
        if valid.all() or not valid.any(): break
        acc = np.zeros(rgb.shape, np.float32); count=np.zeros(valid.shape,np.float32)
        vp=np.pad(valid,1); rp=np.pad(rgb,((1,1),(1,1),(0,0)))
        for dy,dx in [(-1,0),(1,0),(0,-1),(0,1)]:
            v=vp[1+dy:1+dy+rgb.shape[0],1+dx:1+dx+rgb.shape[1]]
            acc+=rp[1+dy:1+dy+rgb.shape[0],1+dx:1+dx+rgb.shape[1]]*v[:,:,None]
            count+=v
        take=(~valid)&(count>0)
        rgb[take]=(acc[take]/count[take,None]+0.5).astype(np.uint8)
        valid|=take
    padded=np.pad(rgb,((pad,pad),(pad,pad),(0,0)),mode='wrap' if wrap else 'edge')
    Image.fromarray(padded).save(w/'inputs'/f'{key}.png')
    prepared[key]=(src,rgb,padded)

timings={}
exe=w/'models/ncnn/realesrgan-ncnn-vulkan.exe'
for method,model in [('RealESRGAN','realesrgan-x4plus'),('Anime6B','realesrgan-x4plus-anime')]:
    start=time.monotonic()
    with (w/f'{method}.log').open('w') as log:
        subprocess.run([str(exe),'-i',str(w/'inputs'),'-o',str(w/method),'-m',str(exe.parent/'models'),'-n',model,'-s','4','-t','0','-j','1:1:1'],stdout=log,stderr=log,check=True)
    timings[method]=time.monotonic()-start
    print(method,'complete',round(timings[method],2),flush=True)

opts=ort.SessionOptions(); opts.enable_mem_pattern=False; opts.execution_mode=ort.ExecutionMode.ORT_SEQUENTIAL
opts.intra_op_num_threads=4
session=ort.InferenceSession(str(w/'models/texture_dat.onnx'),sess_options=opts,providers=['DmlExecutionProvider','CPUExecutionProvider'])
print('DAT providers',session.get_providers(),flush=True)
name=session.get_inputs()[0].name
records=[]
font=ImageFont.truetype('C:/Windows/Fonts/arial.ttf',19)
small=ImageFont.truetype('C:/Windows/Fonts/arial.ttf',15)
for key,file,label,wrap in SAMPLES:
    src,rgb,padded=prepared[key]
    # DAT windows require multiples of 64; extra context is cropped away afterwards.
    ph,pw=padded.shape[:2]
    x=np.pad(padded,((0,(-ph)%64),(0,(-pw)%64),(0,0)),mode='wrap' if wrap else 'edge')
    x=x.astype(np.float32).transpose(2,0,1)[None]/255
    start=time.monotonic()
    y=session.run(None,{name:np.ascontiguousarray(x)})[0][0].transpose(1,2,0)
    elapsed=time.monotonic()-start
    y=Image.fromarray((np.clip(y,0,1)*255+0.5).astype(np.uint8))
    size=(src.width*4,src.height*4)
    crop=(pad*4,pad*4,pad*4+size[0],pad*4+size[1])
    results={'Nearest':src.resize(size,Image.Resampling.NEAREST),'Lanczos':Image.fromarray(rgb).resize(size,Image.Resampling.LANCZOS),
             'TextureDAT':y.crop(crop)}
    for method in ['RealESRGAN','Anime6B']:
        results[method]=Image.open(w/method/f'{key}.png').convert('RGB').crop(crop)
    alpha=src.getchannel('A').resize(size,Image.Resampling.LANCZOS)
    tile=max(256,min(512,max(size)))
    sheet=Image.new('RGB',(5*(tile+12)+12,tile+112),(24,26,32)); draw=ImageDraw.Draw(sheet)
    draw.text((12,10),f'{label} | original {src.width} x {src.height} | 4x outputs, equal display size',font=font,fill='white')
    metrics={}
    for n,method in enumerate(methods):
        im=results[method].convert('RGBA')
        if method!='Nearest': im.putalpha(alpha)
        im.save(w/'results'/f'{key}_{method}.png')
        thumb=im.copy(); thumb.thumbnail((tile,tile),Image.Resampling.LANCZOS)
        if max(thumb.size)<tile:
            thumb=thumb.resize((thumb.width*max(1,tile//max(thumb.size)),thumb.height*max(1,tile//max(thumb.size))),Image.Resampling.NEAREST)
        x0=12+n*(tile+12); y0=72
        for yy in range(0,tile,16):
            for xx in range(0,tile,16):
                c=55 if (xx//16+yy//16)%2 else 75
                draw.rectangle((x0+xx,y0+yy,x0+xx+15,y0+yy+15),fill=(c,c,c))
        sheet.paste(thumb,(x0+(tile-thumb.width)//2,y0+(tile-thumb.height)//2),thumb)
        draw.text((x0,43),method,font=font,fill='white')
        down=np.array(im.convert('RGB').resize(src.size,Image.Resampling.BOX),dtype=np.float32)
        mask=np.array(src)[:,:,3]>0
        mse=float(np.mean((down[mask]-np.array(src)[:,:,:3][mask])**2))
        metrics[method]=round(float(10*np.log10(255**2/max(mse,1e-10))),3)
    note='* Surface identity requires in-game confirmation. ' if key=='water_candidate' else ''
    draw.text((12,tile+83),note+'Still-image quality does not qualify animation or seams.',font=small,fill=(190,195,205))
    sheet.save(w/'results'/f'{key}_comparison.png')
    records.append(dict(key=key,source=file,label=label,wrap=wrap,original_size=src.size,dat_seconds=elapsed,roundtrip_psnr=metrics,source_sha256=hashlib.sha256((w/'originals'/file).read_bytes()).hexdigest()))
    print(key,'complete',round(elapsed,2),flush=True)
(w/'results/receipt.json').write_text(json.dumps(dict(samples=records,ncnn_seconds=timings,providers=session.get_providers(),models={str(f.relative_to(w)):hashlib.sha256(f.read_bytes()).hexdigest() for f in (w/'models').rglob('*') if f.suffix in ['.onnx','.bin','.param','.exe']}),indent=2),encoding='utf-8')
