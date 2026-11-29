"""Second SR comparison: fidelity-focused models on actual player/item textures.

Uses spandrel/PyTorch in an isolated research environment. No production replacement pack.
Source-constrained output is an explicitly labelled postprocess, not a pretrained model.
"""
import argparse
import hashlib
import json
from pathlib import Path
import time
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter
import torch
from spandrel import ModelLoader

p=argparse.ArgumentParser()
p.add_argument('--work',type=Path,required=True)
a=p.parse_args(); w=a.work.resolve(); out=w/'fidelity'; out.mkdir(exist_ok=True)
torch.set_num_threads(4)
samples=[('character','01_0013.png','Sorceress face'),('health_apple','15_0034.png','Health apple'),
         ('health_meat','15_0157.png','Health drumstick'),('potion','15_0212.png','Potion'),
         ('powerup','15_0224.png','Skull powerup')]
loader=ModelLoader()
def state(path):
    d=torch.load(path,map_location='cpu',weights_only=True)
    return d.get('params_ema',d.get('params',d))
weight_dir=Path('build/coordination_20261117/movie_sr')
wa=state(weight_dir/'realesr-general-x4v3.pth'); wb=state(weight_dir/'realesr-general-wdn-x4v3.pth')
definitions=[('RealESRNet',w/'models/RealESRNet_x4plus.pth'),('SwinIR-classical',w/'models/SwinIR_classical_x4.pth'),
             ('SwinIR-dedither',w/'models/SwinIR_classical_x4.pth'),
             ('General-dn0',None),('General-dn015',None)]
timings=[]
for method,path in definitions:
    if path:
        model=loader.load_from_state_dict(state(path)).eval()
    else:
        dn=0.15 if method.endswith('015') else 0.0
        model=loader.load_from_state_dict({k:wa[k]*dn+wb[k]*(1-dn) for k in wa}).eval()
    print(method,model.architecture.id,flush=True)
    for key,file,label in samples:
        src=Image.open(w/'originals'/file).convert('RGBA')
        inp=Image.open(w/'inputs'/f'{key}.png').convert('RGB')
        if method=='SwinIR-dedither': inp=inp.filter(ImageFilter.GaussianBlur(0.45))
        rgb=np.asarray(inp,dtype=np.float32)/255
        x=torch.from_numpy(np.ascontiguousarray(rgb.transpose(2,0,1)[None]))
        start=time.monotonic()
        with torch.inference_mode(): y=model(x).clamp(0,1)[0].permute(1,2,0).numpy()
        y=y[128:128+src.height*4,128:128+src.width*4]
        assert y.shape==(src.height*4,src.width*4,3)
        im=Image.fromarray((y*255+0.5).astype(np.uint8)).convert('RGBA')
        im.putalpha(src.getchannel('A').resize(im.size,Image.Resampling.LANCZOS))
        im.save(out/f'{key}_{method}.png')
        timings.append(dict(sample=key,method=method,seconds=time.monotonic()-start))
        print(key,round(timings[-1]['seconds'],2),flush=True)
    del model

font=ImageFont.truetype('C:/Windows/Fonts/arial.ttf',19)
small=ImageFont.truetype('C:/Windows/Fonts/arial.ttf',15)
rows=[]
for key,file,label in samples:
    src=Image.open(w/'originals'/file).convert('RGBA'); size=(src.width*4,src.height*4)
    alpha=src.getchannel('A').resize(size,Image.Resampling.LANCZOS)
    # Constrain tonal/shading drift with a 50:50 Lanczos/SR mixture, then 4 smooth
    # residual backprojections. This cannot establish true high-resolution detail.
    lz=np.array(Image.open(w/'results'/f'{key}_Lanczos.png').convert('RGB'),dtype=np.float32)
    sr=np.array(Image.open(out/f'{key}_General-dn015.png').convert('RGB'),dtype=np.float32)
    y=(lz+sr)*0.5
    padded=np.asarray(Image.open(w/'inputs'/f'{key}.png'),dtype=np.float32)
    target=padded[32:32+src.height,32:32+src.width]
    for _ in range(4):
        low=y.reshape(src.height,4,src.width,4,3).mean(axis=(1,3))
        err=target-low
        correction=np.stack([np.array(Image.fromarray(err[:,:,c]).resize(size,Image.Resampling.BILINEAR)) for c in range(3)],axis=2)
        y=np.clip(y+correction,0,255)
    faithful=Image.fromarray((y+0.5).astype(np.uint8)).convert('RGBA'); faithful.putalpha(alpha)
    faithful.save(out/f'{key}_Source-constrained.png')
    # A second variant anchors to gently filtered source shading instead of forcing
    # every dithered source pixel back into the output. Retain both experiments.
    soft=np.asarray(Image.fromarray(target.astype(np.uint8)).filter(ImageFilter.GaussianBlur(0.45)),dtype=np.float32)
    anchored=0.8*sr+0.2*lz
    for _ in range(4):
        low=anchored.reshape(src.height,4,src.width,4,3).mean(axis=(1,3))
        err=soft-low
        correction=np.stack([np.array(Image.fromarray(err[:,:,c]).resize(size,Image.Resampling.BILINEAR)) for c in range(3)],axis=2)
        anchored=np.clip(anchored+correction,0,255)
    anchored=Image.fromarray((anchored+0.5).astype(np.uint8)).convert('RGBA'); anchored.putalpha(alpha)
    anchored.save(out/f'{key}_Tone-anchored.png')
    panels=[('Original (nearest)',w/'results'/f'{key}_Nearest.png'),
            ('Earlier RealESRGAN',w/'results'/f'{key}_RealESRGAN.png'),
            ('RealESRNet (MSE)',out/f'{key}_RealESRNet.png'),
            ('SwinIR classical',out/f'{key}_SwinIR-classical.png'),
            ('General, denoise 0.15',out/f'{key}_General-dn015.png'),
            ('Source-constrained blend',out/f'{key}_Source-constrained.png')]
    tile=256; gap=16; sheet=Image.new('RGB',(3*(tile+gap)+gap,2*(tile+44)+88),(24,26,32)); d=ImageDraw.Draw(sheet)
    d.text((16,12),f'{label} | original {src.width}x{src.height} | all outputs 4x',font=font,fill='white')
    metrics={}
    for i,(title,path) in enumerate(panels):
        im=Image.open(path).convert('RGBA'); assert im.size==size
        if i>0: assert np.array_equal(np.array(im.getchannel('A')),np.array(alpha))
        xx=16+(i%3)*(tile+gap); yy=52+(i//3)*(tile+44)
        d.text((xx,yy),title,font=small,fill='white')
        yy+=26
        for ty in range(0,tile,16):
            for tx in range(0,tile,16):
                shade=55 if (tx//16+ty//16)%2 else 75
                d.rectangle((xx+tx,yy+ty,xx+tx+15,yy+ty+15),fill=(shade,)*3)
        show=im.resize((tile,tile),Image.Resampling.NEAREST)
        sheet.paste(show,(xx,yy),show)
        lo=np.array(im.convert('RGB').resize(src.size,Image.Resampling.BOX),dtype=np.float32)
        mask=np.array(src)[:,:,3]>0
        mse=float(np.mean((lo[mask]-np.asarray(src)[:,:,:3][mask])**2))
        metrics[title]=round(float(10*np.log10(255**2/max(mse,1e-10))),2)
    d.text((16,sheet.height-24),'Same alpha for every processed image. Source consistency is not proof of recovered detail.',font=small,fill=(190,195,205))
    sheet.save(out/f'{key}_comparison.png')
    # A focused second sheet keeps the original and raw model visible beside tuning.
    focused=[('Original (nearest)',w/'results'/f'{key}_Nearest.png'),
             ('General, denoise 0.15',out/f'{key}_General-dn015.png'),
             ('Tone-anchored General',out/f'{key}_Tone-anchored.png'),
             ('SwinIR classical',out/f'{key}_SwinIR-classical.png'),
             ('SwinIR + mild dedither',out/f'{key}_SwinIR-dedither.png'),
             ('Source-constrained blend',out/f'{key}_Source-constrained.png')]
    for i,(title,path) in enumerate(focused):
        im=Image.open(path).convert('RGBA'); assert im.size==size
        if i: assert np.array_equal(np.array(im.getchannel('A')),np.array(alpha))
        xx=16+(i%3)*(tile+gap); yy=52+(i//3)*(tile+44)
        d.rectangle((xx,yy,xx+tile,yy+25),fill=(24,26,32)); d.text((xx,yy),title,font=small,fill='white'); yy+=26
        for ty in range(0,tile,16):
            for tx in range(0,tile,16):
                shade=55 if (tx//16+ty//16)%2 else 75
                d.rectangle((xx+tx,yy+ty,xx+tx+15,yy+ty+15),fill=(shade,)*3)
        show=im.resize((tile,tile),Image.Resampling.NEAREST); sheet.paste(show,(xx,yy),show)
    sheet.save(out/f'{key}_tuned_comparison.png')
    rows.append(dict(sample=key,source=file,source_sha256=hashlib.sha256((w/'originals'/file).read_bytes()).hexdigest(),roundtrip_psnr=metrics))
paths=[p for _,p in definitions if p]+[weight_dir/'realesr-general-x4v3.pth',weight_dir/'realesr-general-wdn-x4v3.pth']
(out/'receipt.json').write_text(json.dumps(dict(samples=rows,timings=timings,torch=torch.__version__,device='CPU float32',validation='PASS exact 4x dimensions and identical alpha on comparison panels',models={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in paths},postprocess='Source-constrained: 50% Lanczos + 50% General dn0.15, four bilinear box-residual corrections. Tone-anchored: 20% Lanczos + 80% General, four corrections to GaussianBlur(0.45) source. SwinIR-dedither: GaussianBlur(0.45) input.'),indent=2),encoding='utf-8')
print('PASS fidelity comparison',flush=True)
