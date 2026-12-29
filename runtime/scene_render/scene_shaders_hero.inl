R"HLSL(
// The sprite batch packs a profile every four UV units, leaving a gutter
// between profiles. Keep the rays white-hot and the falloff deeply tinted.
float3 hero_spark(float2 p, float4 colour) {
    float profile = floor((p.x + 2.) * .25);
    p.x -= 4. * profile;
    float r2 = dot(p,p);
    float fade = saturate(1.-r2);
    float3 hot = lerp(colour.rgb, 1., .68);
    float3 light;
    if (profile < .5) {
        light = colour.rgb * (exp2(-5.4*r2) + .38*exp2(-21.*r2));
    } else if (profile < 1.5) {
        float2 q = abs(p);
        float rays = exp2(-47.*min(q.x,q.y) - 3.*r2);
        light = colour.rgb*(.36*exp2(-7.*r2)+rays) + hot*exp2(-52.*r2);
    } else if (profile < 2.5) {
        // A split, slowly turning rose window around the moonstone.
        float r = sqrt(r2);
        float2 axis = p/max(r,.001);
        float petals = abs((axis.x*axis.x-axis.y*axis.y)*axis.x*axis.y*4.);
        float arc = abs(r-.61-.074*petals);
        float width = clamp(fwidth(r)*.75,.009,.09);
        float etch = saturate(1.-arc/width)*(.012/width);
        float outer = saturate(1.-abs(r-.75)/width)*(.012/width);
        light = colour.rgb*(etch*1.8 + outer*petals*petals*2.4 + .26*exp2(-6.*r2));
    } else if (profile < 3.5) {
        float cut = abs(p.x)+abs(p.y);
        light = hot*saturate(1.-2.2*cut) + colour.rgb*exp2(-6.*r2);
    } else {
        float r = sqrt(r2);
        float aa = clamp(fwidth(r),.009,.085);
        float2 axis = p/max(r,.001);
        float wave = 2.*axis.x*axis.y;
        if (profile < 4.5) {
            // Circular projected sphere. Rotate the light within the sphere,
            // keeping the silhouette independent of the card angle.
            const float radius = .318;
            float rim = abs(r-radius);
            float inside = 1.-smoothstep(radius-aa,radius+aa,r);
            float3 n = float3(p/radius,sqrt(saturate(1.-r2/(radius*radius))));
            float facing = saturate(dot(n,float3(-.46,-.68,.57)));
            float shell = exp2(-rim*58.)*(.58+.77*facing);
            // Two curved sheets of energy intersect the front hemisphere.
            float a = dot(n,float3(.34,.81,.47))-.25+.16*sin(5.*n.x+2.*n.z);
            float b = dot(n,float3(-.68,.29,.63))-.49+.12*sin(6.*n.y-3.*n.z);
            float strands = (.59*exp2(-14.*abs(a))+.40*exp2(-19.*abs(b)))*inside;
            float core = exp2(-8.*dot(n.xy,n.xy));
            light = colour.rgb*(.41*exp2(-10.*r2)+.25*exp2(-20.*rim)+
                    inside*(.12+.21*facing)+shell*.88+strands) +
                    hot*(.99*core+shell*.34+strands*.67+.60*pow(facing,24.)*inside);
        } else if (profile < 5.5) {
            // Crescent and lone star above the open book.
            float crescent = smoothstep(-aa,aa,.34-r)*smoothstep(-aa,aa,length(p-float2(.11,-.095))-.293);
            float2 star = abs(p-float2(.17,-.13));
            float glint = exp2(-37.*min(star.x,star.y)-46.*dot(star,star));
            light = hot*(crescent+glint) + colour.rgb*.44*exp2(-11.*r2);
        } else {
            // Paired broken arcs with tapered ends and small luminous knots.
            float d = abs(r-.575-.095*wave);
            float stroke = saturate(1.-d/aa)*(.022/aa);
            float ends = smoothstep(.12,.85,abs(axis.x));
            float knot = abs(abs(p.x)-.575)+abs(p.y);
            light = colour.rgb*(stroke*2.1+exp2(-27.*d)*.45)*ends + hot*exp2(-30.*knot);
        }
    }
    return light*(colour.a*fade*fade);
}
// Only this path owns the rim for a fitted hero. The legacy material
// variant shares the shade modes but has no packed roughness.
bool fitted_hero_surface() {
    return shademode >= 5u && shademode <= 8u && particle.z > 0.;
}
// The HD pass uses the fitted surface IDs directly. Light in view space,
// using the stage light as well as broad camera-relative portrait lights.
// particle.zw hold the tunic roughness and sheen of this class.
float3 fitted_hero_light(VsOut i, float3 base, float3 texel, uint surface) {
    bool skin = surface == 4u || shademode >= 7u;
    bool hair = surface == 5u;
    bool hide = surface == 6u;
    bool mail = surface == 7u;
    bool steel = surface == 2u || mail;
    bool cloth = !(skin || hair || hide || steel);
    float3 V = normalize(-i.vp.xyz+1.e-7);
    float3 N = normalize(i.nv.xyz+1.e-7);
    if(dot(N,V)<0.0) N=-N;
    float3 L=normalize(float3(-.66,.72,-.54)-.42*light.xyz);
    float3 H=normalize(V+L+1.e-7);
    // Fitted draws reuse the procedural-card constants. The hero pass
    // binds the preceding view's small lighting atlas to t2.
    float4 rig=slime0;                  // gain, distant view, history valid, atlas row
    float4 action=slime1;               // tile x, rage pulse, clock, combat weight
    float gain=rig.x;
    float3 room=float3(.16,.16,.19);
    [branch] if(rig.z>.5)room=dsttex.Load(int3(int(action.x),int(rig.w),0)).rgb;
    float level=dot(room,float3(.24,.67,.09));
    float dark=1.-smoothstep(.055,.30,level);
    float bright=smoothstep(.31,.68,level);
    float fire=saturate((room.r-max(room.b,room.g*.72))*4.);
    float poison=saturate((room.g-max(room.r,room.b))*5.);
    float3 moon=lerp(float3(.36,.65,1.),float3(.16,.69,1.),fire);
    moon=lerp(moon,float3(.81,.61,1.),poison);
    float3 edge=normalize(float3(.78,.56,.53));
    float3 bounce=normalize(float3(.78,-.26,-.72));
    float nv=saturate(dot(N,V)), nl=dot(N,L);
    float facing=saturate(dot(N,world_y.xyz)*.5+.5);
    float grazing=1.-nv;
    float wrap=grazing*grazing;
    float rim=wrap*grazing;
    if(particle.y<=-4. && i.uv2.x>1.05){
        float palette=particle.y;
        float3 hue=palette==-4.?float3(1.,.50,.022):
                   palette==-5.?float3(.038,.39,1.):
                   palette==-6.?float3(1.,.036,.006):float3(.018,.98,.33);
        float t=particle.x;
        float wave=sin(dot(N,float3(13.,7.,-9.))+4.*t+2.4*sin(11.*N.y-2.*t));
        float seam=pow(saturate(1.-abs(wave)),3.);
        float pulse=.5+.5*cos(t*6.+dot(N,float3(3.,-6.,2.)));
        float3 heart=lerp(hue,1.,.052+.75*pow(nv,6.)+.22*seam);
        if(i.uv2.x<1.15)return heart*(.84+.42*pulse+.72*seam+rim);
        return lerp(hue,1.,.07+.26*pulse)*(1.13+.42*seam+.28*nv);
    }
    float recess=saturate(i.uv2.x);
    float occ=1.0-recess*(hair?.32:skin?.44:.5);
    float3 dye=pow(saturate(base),1.68);
    // Per-pixel, three-channel wrap approximates short and long scattering
    // distances in skin. Keep the specular response independent of pigment.
    float3 w=skin?float3(.49,.28,.20):float3(.16,.16,.16);
    float3 diffuse=saturate((nl+w)/(1.0+w));
    float3 fill=lerp(float3(.16,.122,.115),float3(.255,.285,.365),facing);
    fill+=.16*saturate(dot(N,bounce))*float3(1.0,.76,.56);
    float3 warmKey=normalize(float3(-.54,.44,-.72));
    float warm=saturate(.19+.81*dot(N,warmKey));
    float3 ground=lerp(float3(.23,.155,.11),min(room,.56),.52);
    fill+=gain*(float3(1.,.67,.39)*warm*(.13+.20*dark)+ground*(1.-facing)*.53);
    fill*=1.-.26*bright*gain*(1.-warm);
    // The complete diffuse term receives cavity shade below. Applying it
    // twice to the fill crushed the unlit side of joints and armour.
    float3 irradiance=fill+diffuse*float3(.83,.735,.63)
                       +.18*saturate(i.col.a-.32);
    float3 cool=float3(.59,.78,1.);
    float edgeDot=dot(N,edge);
    float back=saturate(edgeDot);
    irradiance+=cool*.14*back;
    float3 lit=dye*irradiance*occ;
    float grain=dot(texel,float3(.24,.64,.12));
    float rough=skin?.485:hide?.53:mail?.385:steel?.305:particle.z;
    rough=clamp(rough+.14*(.53-grain),.26,.89);
    float nh=saturate(dot(N,H)), vh=saturate(dot(V,H));
    float a2=rough*rough*rough*rough;
    float d=1.0+(a2-1.0)*nh*nh;
    float k=.125*(rough+1.)*(rough+1.);
    float spec=a2*saturate(nl)/max(.0002,12.56637*d*d*lerp(nv,1.,k)*lerp(saturate(nl),1.,k));
    float3 f0=steel?lerp(float3(.04,.04,.04),dye,mail?.60:.83):float3(.034,.034,.034);
    float3 gloss=lerp(f0,float3(1.,1.,1.),pow(1.-vh,5.0));
    float3 highlight=min(gloss*spec,1.35)*float3(1.,.93,.83);
    if(steel) {
        // Wide strip reflections with dark intervals to describe plate
        // curvature even when the key misses a bevel.
        float3 r=reflect(-V,N);
        float strip=pow(saturate(1.0-abs(r.y+.32*r.x-.44)),6.);
        float floorLight=pow(saturate(1.0-abs(r.y-.15*r.x+.55)),11.);
        float3 reflected=cool*(.095+.62*strip)+float3(.34,.20,.105)*floorLight;
        lit=lit*(mail?.69:.46)+occ*(reflected*lerp(f0,float3(1.,1.,1.),.24*rim)+.86*highlight);
    } else if(hair) {
        // A ribbon bends across its width faster than along its length.
        // The smaller curvature axis follows the animated lock, even when
        // its UVs point at a single colour swatch.
        float3 dx=ddx(N),dy=ddy(N);
        float3 t=cross(N,dot(dx,dx)>dot(dy,dy)?dx:dy);
        float3 down=-world_y.xyz+N*dot(N,world_y.xyz);
        float3 T=normalize(t*(dot(t,down)<0.?-1.:1.)+down*.035+1.e-6);
        float th=dot(T,H);
        float primary=exp2(-64.*(th-.085)*(th-.085));
        float secondary=exp2(-19.*(th+.18)*(th+.18));
        float3 streak=primary*float3(.13,.101,.081)+secondary*sqrt(dye)*.29;
        lit=lit*.84+occ*(streak*saturate(nl+.18)+cool*back*.085);
    } else if(skin) {
        float scatter=pow(saturate(.5-.5*nl),2.)*(.35+.65*rim);
        lit+=occ*(highlight*.61+float3(.33,.086,.041)*scatter*sqrt(dye));
    } else {
        lit+=occ*highlight*(hide?.86:.41);
    }
    // Keep the gameplay aura visible even with portrait lighting disabled.
    float3 team=slime6.rgb,secondary=slime7.rgb;
    float3 aura=c0.rgb;
    [branch] if(gain>0.){
        float skySide=smoothstep(-.28,.72,edgeDot);
        float teamSide=smoothstep(-.25,.80,dot(N,float3(-.82,.40,.41)));
        float distanceWrap=lerp(wrap,grazing,.26*rig.y);
        float3 R=reflect(-V,N);
        float stripGlint=pow(saturate(1.-abs(R.y+.41*R.x-.28)),14.);
        float steelEdge=lerp(rim,distanceWrap,rough)*(.91+.58*stripGlint);
        float velvet=distanceWrap*(.84+.32*rough+particle.w);
        float response=steel?steelEdge:skin?distanceWrap*.43:hair?distanceWrap*.80:
                       hide?lerp(rim,distanceWrap,.64)*.91:velvet;
        float height=saturate(dot(i.vp.xyz-slime5.xyz,world_y.xyz)/slime5.w);
        float upper=.7+.3*smoothstep(.16,.68,height);
        float3 colour=lerp(team,secondary,.12+.37*stripGlint);
        float energy=(1.+.41*dark+.23*rig.y)*(1.-.59*bright);
        float3 rimLight=moon*(.1+skySide*(.71+.28*dark))+
            colour*(.13+.75*teamSide)*(.9+.35*action.w+.48*action.y);
        float3 reflectedRim=rimLight*response*lerp(float3(1.,1.,1.),sqrt(dye),.24);
        // Bright ground needs a darker silhouette, especially on polished gear.
        lit*=1.-.36*bright*distanceWrap*gain;
        float3 extra=reflectedRim*energy*upper;
        if(skin)extra+=float3(.39,.105,.042)*distanceWrap*back*sqrt(dye);
        if(hair)extra+=secondary*distanceWrap*back*(.10+.24*grain);
        if(steel)extra+=secondary*stripGlint*.115*skySide;
        // Sweep a broad reflection over invulnerable armour. A frozen clock
        // retains a still metallic highlight when reduced motion is selected.
        if(slime4.w>.5){
            float3 metal=slime4.w>1.5?float3(1.,.61,.105):float3(.64,.82,1.);
            float band=.5+.5*sin(6.*height+3.1*R.x+2.2*R.y-3.4*action.z);
            extra+=metal*(.04+.44*band*band*band)*(.26+.74*grazing);
            aura=lerp(aura,metal*max(aura.r,max(aura.g,aura.b)),.68);
        }
        // The moving palm or weapon, in view space, is the casting light.
        if(slime3.w>0.){
            float3 delta=(slime3.xyz-i.vp.xyz)/slime5.w;
            float d2=dot(delta,delta);
            float falloff=saturate(.21+.79*dot(N,delta*rsqrt(d2+.0001)))/(1.+9.*d2);
            float sweep=1.-abs(sqrt(d2)-(.08+.8*(1.-slime3.w)));
            extra+=slime4.rgb*slime3.w*falloff*(.55+.92*pow(saturate(sweep),5.));
        }
        float hit=saturate(dot(N,slime2.xyz)*.78+.22)*slime2.w*slime2.w;
        extra+=float3(1.,.29,.10)*hit*.69;
        lit+=gain*extra*occ*saturate(1.-lit);
        aura*=.43+.57*team;
    }
    lit+=aura*(grazing*1.25+wrap*.75)*occ*saturate(1.-lit);
    // Rest-space falloff spreads a dim reflection onto the setting. The
    // hotter core and moving glints stay inside the gemstone silhouette.
    if(particle.y<0. && i.uv2.y>0.) {
        float t=particle.x;
        bool lunar=particle.y> -1.5 || particle.y== -5.;
        bool jade=particle.y== -2. || particle.y== -7.;
        float3 colour=lunar?float3(.19,.66,1.):jade?float3(.055,1.,.39):float3(1.,.32,.059);
        if(particle.y== -4.) colour=float3(1.,.69,.13);
        if(particle.y== -6.) colour=float3(1.,.085,.041);
        float wave=sin((lunar?2.6:jade?3.9:5.3)*t+dot(N,float3(2.,3.,1.)));
        float flash=pow(saturate(dot(N,normalize(float3(cos(t*2.),sin(t*2.),-.84)))),16.);
        float core=smoothstep(.42,.93,i.uv2.y);
        lit+=i.uv2.y*colour*(.55+core*(.64+.24*wave));
        lit+=core*(.16*rim+.86*flash)*lerp(colour,float3(1.,1.,1.),.74);
    }
    return max(lit,0.);
}
)HLSL"
