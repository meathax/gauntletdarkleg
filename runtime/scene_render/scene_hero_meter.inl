R"HLSL(
// A quarter of the atlas width belongs to each hero. Row zero is the
// background meter. The 32x32 tile below it holds only local highlights.
#if SP_SAMPLES > 1
Texture2DMS<float4> heroScene : register(t1);
#endif
float3 read_scene(int2 p) {
#if SP_SAMPLES > 1
    return .5*(heroScene.Load(p,0).rgb+heroScene.Load(p,SP_SAMPLES-1).rgb);
#else
    return tex1.Load(int3(p,0)).rgb;
#endif
}
float4 VSMeter(uint id:SV_VertexID):SV_Position {
    return float4(id==1?3.:-1.,id==2?3.:-1.,.5,1.);
}
float3 portrait_rect(float4 chest) {
    float4 c=project(chest.xyz);
    float2 center=(float2(.5,-.5)*c.xy/c.w+.5)*tgt.xy;
    float size=chest.w*vproj.y*tgt.y/(scr.y*c.w);
    return float3(center,max(size,1.));
}
float4 PSMeter(float4 pos:SV_Position):SV_Target {
    int slot=int(pos.x)/32;
    int row=int(prm[16].w);
    int2 tile=int2(pos.xy)-int2(slot*32,row);
    float4 chest=prm[slot*4];
    if(chest.w<=0.)return 0;
    float4 bounds=win;
    float2 pane=prm[slot*4+3].xy;
    if(pane.y>0.)bounds.xz=pane;
    float3 r=portrait_rect(chest);
    if(tile.y==0) {
        if(tile.x!=0)return 0;
        // Two staggered rings outside the torso reject foreground walls
        // and downweight isolated fireballs and specular pixels.
        float3 sum=0;
        float weight=0,visible=0;
        [loop] for(int j=0;j<24;j++){
            float a=j*2.399963;
            float2 axis=float2(cos(a),sin(a));
            float2 q=r.xy+axis*float2(.48,.62)*r.z*((j&1)?.92:1.25);
            if(all(q>=bounds.xy)&&all(q<bounds.zw)){
                int2 p=int2(q);
                float z=scene_z(p);
                float3 rgb=read_scene(p);
                float w=smoothstep(-.6,.08,(z-chest.z)/chest.w);
                w*=1.-.58*smoothstep(.82,1.,max(rgb.r,max(rgb.g,rgb.b)));
                sum+=rgb*w;weight+=w;
            }
            float2 body=r.xy+axis*r.z*float2(.119,.235);
            if(all(body>=bounds.xy)&&all(body<bounds.zw))
                visible+=1.-smoothstep(.28,.54,abs(scene_z(int2(body))-chest.z)/chest.w);
        }
        float3 mean=weight>.1?sum/weight:float3(.16,.16,.19);
        float alpha=prm[slot*4+2].w;
        [branch] if(alpha<1.){
            float3 last=tex2.Load(int3(slot*32,row,0)).rgb;
            mean=lerp(last,mean,alpha);
        }
        return float4(mean,saturate(visible/9.));
    }
    float2 offset=(float2(tile.x,tile.y-1)+.5)/32.-.5;
    float2 q=r.xy+offset*1.38*r.z;
    if(any(q<bounds.xy)||any(q>=bounds.zw))return 0;
    int2 p=int2(q);
    float z=scene_z(p);
    float gate=1.-smoothstep(.24,.44,abs(z-chest.z)/chest.w);
    float3 rgb=read_scene(p);
    float peak=max(rgb.r,max(rgb.g,rgb.b));
    gate*=1.-smoothstep(.32,.5,length(offset*float2(1.42,1.)));
    return float4(rgb*gate*smoothstep(.54,.97,peak),gate);
}
struct HeroQuad { float4 pos:SV_Position; nointerpolation uint slot:TEXCOORD0; };
HeroQuad VSVolume(uint id:SV_VertexID,uint slot:SV_InstanceID){
    const float2 corners[6]={float2(-1,-1),float2(-1,1),float2(1,1),float2(-1,-1),float2(1,1),float2(1,-1)};
    HeroQuad o;o.slot=slot;
    float4 chest=prm[slot*4];
    float3 r=portrait_rect(float4(chest.xy,max(.001,chest.z),chest.w));
    float2 px=r.xy+corners[id]*(.74*r.z);
    float2 pane=prm[slot*4+3].xy;
    if(pane.y>0.)px.x=clamp(px.x,pane.x,pane.y);
    o.pos=chest.w>0.?pixel_clip(px):float4(-2,-2,0,1);
    return o;
}
float4 PSVolume(HeroQuad i):SV_Target {
    int id=int(i.slot)*4;
    float4 chest=prm[id], team=prm[id+1];
    float3 floorPos=prm[id+2].xyz;
    float3 up=prm[16].xyz;
    int2 base=int2(32*i.slot,int(prm[16].w));
    float4 meter=tex2.Load(int3(base,0));
    if(meter.w<=.001)return 0;
    float z=scene_z(int2(i.pos.xy));
    float h=chest.w;
    if(z<chest.z-.66*h)return 0;
    float3 r=portrait_rect(chest);
    float2 q=(i.pos.xy-r.xy)/r.z;
    float2 ndc=(i.pos.xy*tgt.zw-.5)*float2(2.,-2.)-tm.xy;
    float3 ray=float3(((ndc+1.)*.5*scr.xy-vproj.zw)/vproj.xy,1.);
    float3 dir=normalize(ray);
    float3 toMist=chest.xyz+dir*(.19*h)+up*(.18*h);
    // Analytic integral of a soft sphere along the camera ray, truncated
    // at the nearest surface. It sits just behind the shoulders.
    float center=dot(dir,toMist);
    float3 side=(toMist-center*dir)/h;
    float chord=sqrt(saturate(.172-dot(side,side)));
    float travel=min(z,chest.z+2.*h)/dir.z;
    float fog=chord*chord*saturate(((travel-center)/h+chord)/max(.001,2.*chord));
    float3 delta=(ray*min(z,chest.z+2.*h)-floorPos)/h;
    float y=dot(delta,up);
    float3 planar=delta-up*y;
    float dist2=dot(planar,planar);
    float floorGate=1.-smoothstep(.016,.086,abs(y));
    float shadow=exp2(-60.*dist2)*floorGate*.34;
    float pool=exp2(-12.*dist2)*floorGate;
    float dark=1.-smoothstep(.09,.48,dot(meter.rgb,float3(.25,.65,.1)));
    float3 col=lerp(float3(.28,.48,.86),team.rgb,.23)*fog*(.12+.23*dark);
    col+=team.rgb*(.016+.035*dark)*pool*(1.-shadow*2.);
    // Restrict the halo to bright fragments in this hero's depth interval.
    float2 uv=float2(base)+float2(16,17)+q*(32./1.38);
    float3 bloom=0;
    [unroll] for(int j=0;j<4;j++){
        float2 tap=uv+float2((j&1)?1.:-1.,(j&2)?1.:-1.)*.72;
        tap=clamp(tap,float2(base)+float2(.5,1.5),float2(base)+float2(31.5,32.5));
        bloom+=tex2.SampleLevel(lin,tap/float2(128.,165.),0.).rgb;
    }
    col+=bloom*.035*smoothstep(-.43,-.07,(z-chest.z)/h);
    float edge=1.-smoothstep(.59,.74,max(abs(q.x),abs(q.y)));
    return float4(col*team.w,shadow)*edge*meter.w;
}
)HLSL"
