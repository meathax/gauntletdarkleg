"""Export the already-shipped DNI0.15 SRVGG weights as portable ONNX; verify numerically."""
import argparse
from pathlib import Path
import numpy as np
import onnx
from onnx import helper as H, numpy_helper as N, TensorProto as T
import torch
from spandrel import ModelLoader
import onnxruntime as ort
p=argparse.ArgumentParser();p.add_argument('--weights',type=Path,required=True);p.add_argument('--out',type=Path,required=True);a=p.parse_args()
def read(name):
 d=torch.load(a.weights/name,map_location='cpu',weights_only=True);return d.get('params',d)
wa=read('realesr-general-x4v3.pth');wb=read('realesr-general-wdn-x4v3.pth')
sd={k:wa[k]*0.15+wb[k]*0.85 for k in wa};nodes=[];init=[];last='input'
def tensor(name,v):init.append(N.from_array(np.asarray(v,dtype=np.float32),name));return name
for i in range(67):
 key=f'body.{i}.weight'
 if key not in sd:continue
 weight=sd[key].numpy();name=f'layer{i}'
 if weight.ndim==4:
  nodes.append(H.make_node('Conv',[last,tensor(key,weight),tensor(f'body.{i}.bias',sd[f'body.{i}.bias'].numpy())],[name],pads=[1,1,1,1]))
 else:nodes.append(H.make_node('PRelu',[last,tensor(key,weight.reshape(-1,1,1))],[name]))
 last=name
nodes.append(H.make_node('DepthToSpace',[last],['detail'],blocksize=4,mode='CRD'))
nodes.append(H.make_node('Resize',['input',tensor('roi',[]),tensor('scales',[1,1,4,4])],['base'],mode='nearest',coordinate_transformation_mode='asymmetric',nearest_mode='floor'))
nodes.append(H.make_node('Add',['detail','base'],['output']))
g=H.make_graph(nodes,'GDL General DNI015',[H.make_tensor_value_info('input',T.FLOAT,[1,3,'height','width'])],[H.make_tensor_value_info('output',T.FLOAT,[1,3,'out_height','out_width'])],init)
m=H.make_model(g,opset_imports=[H.make_opsetid('',17)]);m.ir_version=9;onnx.checker.check_model(m)
a.out.parent.mkdir(parents=True,exist_ok=True);onnx.save(m,a.out)
torch.set_num_threads(4);model=ModelLoader().load_from_state_dict(sd).eval()
x=np.random.default_rng(123).random((1,3,40,48),dtype=np.float32)
with torch.inference_mode():ref=model(torch.from_numpy(x)).numpy()
actual=ort.InferenceSession(str(a.out),providers=['CPUExecutionProvider']).run(None,{'input':x})[0]
err=float(np.max(np.abs(ref-np.clip(actual,0,1))));assert err<0.0003,err
print('PASS ONNX vs PyTorch max absolute error',err)
