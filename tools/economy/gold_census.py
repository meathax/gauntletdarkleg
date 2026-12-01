"""Gold census: the gold each level holds, from the level RAM snapshots (docs/gold_economy.md).

Usage: python -I tools/economy/gold_census.py   (reads build/cinematic-grade-tools/captures.jsonl)
loose_gold: placed coins and treasure (item value +0xC8); container_gold: expected gold of chest/barrel
contents (random choices averaged); gold_containers: containers that can hold gold; generators: class-3 items."""
import json,struct,collections
seen=set(); out=[]
VAL={}
for l in open("build/cinematic-grade-tools/captures.jsonl"):
    r=json.loads(l)
    if r["slug"] in seen: continue
    seen.add(r["slug"])
    ram=open(r["file"],"rb").read()
    u32=lambda x:struct.unpack_from("<I",ram,x&0x7FFFFF)[0]; s32=lambda x:struct.unpack_from("<i",ram,x&0x7FFFFF)[0]
    s16=lambda x:struct.unpack_from("<h",ram,x&0x7FFFFF)[0]; u16=lambda x:struct.unpack_from("<H",ram,x&0x7FFFFF)[0]
    defs=u32(0x8022C054); items=u32(0x8021CDA8); n=s32(0x8021CDA0)
    if not (0x80000000<=items<0x80800000) or n<=0: out.append((r["slug"],0,0,0,0,0)); continue
    def gold_ev(d,depth=0):
        cls=s32(d)
        if cls==-1 and depth<4:
            k=s32(d+4); 
            if k<=0: return 0.0
            return sum(gold_ev(defs+0x50*s16(d+8+2*i),depth+1) for i in range(k))/k
        return float(s16(d+0x40)) if (cls==1 and s32(d+4)==1) else 0.0
    loose=cont=0.0; ncont=0; nbar=0; gens=0; enemies=0
    for i in range(min(n,2000)):
        it=items+0xD8*i
        if u16(it+0xAC)==0xFFFF: continue
        d=u32(it)
        if not(0x80000000<=d<0x80800000): continue
        cls,sub=s32(d),s32(d+4)
        if cls==1 and sub==1: loose+=s32(it+0xC8)
        elif cls==2:
            k=s16(it+0xC4)
            if k>=0:
                g=gold_ev(defs+0x50*k)
                cont+=g; ncont+=g>0
            nbar+=1
        elif cls==3: gens+=1
        elif cls==4: enemies+=1
    out.append((r["slug"],int(loose),int(cont),ncont,nbar,gens))
print("slug loose_gold container_gold(EV) gold_containers containers generators")
for o in out: print(*o)
