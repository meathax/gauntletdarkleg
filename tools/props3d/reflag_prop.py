import struct,sys
src,dst=sys.argv[1],sys.argv[2]; ch=dict((kv.split('=')[0],kv.split('=')[1].split(':')) for kv in sys.argv[3:])  # NAME=flags:fit:lift
b=open(src,'rb').read(); o=bytearray(b[:16]); n=struct.unpack_from('<I',b,12)[0]; p=16
for i in range(n):
    nc=struct.unpack_from('<I',b,p)[0]; names=[b[p+4+16*k:p+20+16*k].split(b'\0')[0].decode() for k in range(nc)]
    q=p+4+16*nc; fit,spin,lift,flags,nv,ni=struct.unpack_from('<fffIII',b,q)
    if 'ALL' in ch: fit=float(ch['ALL'][0])
    for nm in names:
        if nm in ch:
            c=ch[nm]; flags=int(c[0]); fit=float(c[1]) if len(c)>1 else fit; lift=float(c[2]) if len(c)>2 else lift
    e=q+24+nv*32+ni*4; w,h=struct.unpack_from('<II',b,e); e2=e+8+w*h*4
    o+=b[p:q]+struct.pack('<fffIII',fit,spin,lift,flags,nv,ni)+b[q+24:e2]; p=e2
    print(names,round(fit,3),flags)
open(dst,'wb').write(o)
