#pragma once
// The pictures between full hero solves: a vertex of a solved mesh rides with its own bones' motion since that solve, and
// the picture blends two solves carried this way. The graphics card does that (HeroCarryGpu): a solve uploads its mesh
// once, and a picture costs the render thread one small constant block per hero.
#include "hero_ensemble.h"

#include <d3d12.h>
#include <d3dcompiler.h>

namespace gdl::hero {
// What the compute shader reads for each vertex.
struct CarryFixed {               // once per model
    uint8_t bone[4];
    uint16_t weight[3],flags;     // of bone[1..3]; bone[0] has the rest. flags: see HeroCarryGpu
    float uv[2],uv2[2],shade;
};
static_assert(sizeof(CarryFixed)==32);
struct CarrySolved {              // once per solve
    Vec p;
    int16_t n[4];
};
static_assert(sizeof(CarrySolved)==20);

// After a solve: keep its mesh in `solved` and write it for the graphics card. `out` is write-combined memory: it is
// only written, in order.
inline void keep_solved(VertexWorkers* workers,const std::vector<Vec>& positions,const std::vector<Vec>& normals,
                        std::vector<Vec>& solved,CarrySolved* out){
    solved.resize(positions.size());
    const auto small=[](float v){return int16_t(std::clamp(v*32767.f,-32767.f,32767.f)+(v<0?-.5f:.5f));};
    for_vertices(workers,positions.size(),[&](size_t i){
        const Vec p=positions[i],n=finite(normals[i])?normals[i]:Vec{0,1,0};
        solved[i]=p;
        out[i]=CarrySolved{p,{small(n.x),small(n.y),small(n.z),0}};
    });
}

struct CarryConstants {
    float bone[2][ensemble::joints*3][4];   // rows: the motion of each bone since the older and the newer solve
    uint32_t count;float mix;uint32_t spell;float perScale;
    float magic[3],unused;
};

// Writes a hero's vertices (scene_renderer.cpp Vertex, 44 bytes) from CarryFixed, CarrySolved and CarryConstants.
class HeroCarryGpu {
public:
    enum:uint16_t{kPalmLight=1,kSpellQuad=2};           // CarryFixed::flags
    enum:uint32_t{kNoSpell=0,kSpellLit=1,kSpellHidden=2}; // CarryConstants::spell
    static constexpr uint32_t kCbStride=4096;
    static_assert(sizeof(CarryConstants)<=kCbStride);
    static_assert(ensemble::joints==40);                 // the shader's array

    HeroCarryGpu(ID3D12Device* device,const std::string& cache_dir){
        D3D12_ROOT_PARAMETER p[5]{};
        p[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
        p[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;p[2].Descriptor.ShaderRegister=1;
        p[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;p[3].Descriptor.ShaderRegister=2;
        p[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters=5;rd.pParameters=p;
        ID3DBlob *blob=nullptr,*error=nullptr;
        HRESULT hr=D3D12SerializeRootSignature(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&error);
        if(error)error->Release();
        if(SUCCEEDED(hr))hr=device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
            __uuidof(ID3D12RootSignature),reinterpret_cast<void**>(&root_));
        if(blob)blob->Release();
        if(FAILED(hr))return;
        ID3DBlob* code=compile(cache_dir);
        if(!code)return;
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature=root_;
        d.CS={code->GetBufferPointer(),code->GetBufferSize()};
        if(FAILED(gdl::pso::create_compute(device,&d,GDL_PSO_SITE,reinterpret_cast<void**>(&state_))))state_=nullptr;
        code->Release();
    }
    ~HeroCarryGpu(){if(state_)state_->Release();if(root_)root_->Release();}
    HeroCarryGpu(const HeroCarryGpu&)=delete;
    HeroCarryGpu& operator=(const HeroCarryGpu&)=delete;
    bool ok()const{return state_!=nullptr;}

    // `out` is in the UAV state. Leaves the compute pipeline state bound.
    void run(ID3D12GraphicsCommandList* cmd,D3D12_GPU_VIRTUAL_ADDRESS cb,D3D12_GPU_VIRTUAL_ADDRESS fixed,
             D3D12_GPU_VIRTUAL_ADDRESS older,D3D12_GPU_VIRTUAL_ADDRESS newer,D3D12_GPU_VIRTUAL_ADDRESS out,uint32_t count)const{
        cmd->SetComputeRootSignature(root_);
        cmd->SetPipelineState(state_);
        cmd->SetComputeRootConstantBufferView(0,cb);
        cmd->SetComputeRootShaderResourceView(1,fixed);
        cmd->SetComputeRootShaderResourceView(2,older);
        cmd->SetComputeRootShaderResourceView(3,newer);
        cmd->SetComputeRootUnorderedAccessView(4,out);
        cmd->Dispatch((count+63u)/64u,1,1);
    }
private:
    static constexpr const char* kShader=R"hlsl(
cbuffer Carry : register(b0) {
    float4 bone[240];
    uint count; float blend; uint spell; float per_scale;
    float3 magic; float unused;
};
ByteAddressBuffer model : register(t0);
ByteAddressBuffer older : register(t1);
ByteAddressBuffer newer : register(t2);
RWByteAddressBuffer result : register(u0);
float3 place(uint b, float4 p) { b *= 3u; return float3(dot(bone[b], p), dot(bone[b + 1u], p), dot(bone[b + 2u], p)); }
float2 snorm2(uint v) { return float2(int2(int(v << 16) >> 16, int(v) >> 16)) / 32767.0; }
void carry(uint4 s, uint nz, uint4 j, float3 w, out float3 p, out float3 n) {
    const float4 p0 = float4(asfloat(s.xyz), 1.0), n0 = float4(snorm2(s.w), snorm2(nz).x, 0.0);
    const float3 p1 = place(j.x, p0), n1 = place(j.x, n0);
    p = p1; n = n1;
    if (w.x > 0.0) { p += (place(j.y, p0) - p1) * w.x; n += (place(j.y, n0) - n1) * w.x; }
    if (w.y > 0.0) { p += (place(j.z, p0) - p1) * w.y; n += (place(j.z, n0) - n1) * w.y; }
    if (w.z > 0.0) { p += (place(j.w, p0) - p1) * w.z; n += (place(j.w, n0) - n1) * w.z; }
    n /= max(length(n), 1e-7);
}
[numthreads(64, 1, 1)]
void CSCarry(uint3 id : SV_DispatchThreadID) {
    const uint i = id.x;
    if (i >= count) return;
    const uint4 a = model.Load4(i * 32u), b = model.Load4(i * 32u + 16u);
    const uint4 j = (a.xxxx >> uint4(0, 8, 16, 24)) & 255u;
    const float3 w = float3(a.y & 65535u, a.y >> 16, a.z & 65535u) / 65535.0;
    const uint flags = a.z >> 16;
    float3 p, n;
    carry(newer.Load4(i * 20u), newer.Load(i * 20u + 16u), j + 40u, w, p, n);
    if (blend < 1.0) {
        float3 p0, n0;
        carry(older.Load4(i * 20u), older.Load(i * 20u + 16u), j, w, p0, n0);
        p = lerp(p0, p, blend);
        n = lerp(n0, n, blend);
        n /= max(length(n), 1e-7);
    }
    float shade = asfloat(b.w);
    if (spell == 1u && (flags & 1u)) {
        // the orb lights the palm that holds it: four bits of energy above the surface and cavity bits
        const float3 d = magic - p;
        const float r = length(d);
        const float energy = clamp((.435 - r * per_scale) * 1.2, 0.0, .36) * max(0.0, dot(n, d / max(r, 1e-7)));
        shade += 512.0 * floor(energy * 15.0 + .5);
    }
    if (spell == 2u && (flags & 2u)) p = magic;      // the game hides the orb: its own triangles collapse
    const uint at = i * 44u;
    result.Store4(at, uint4(asuint(p), a.w));
    result.Store4(at + 16u, uint4(b.xyz, asuint(n.x)));
    result.Store3(at + 32u, uint3(asuint(n.yz), asuint(shade)));
}
)hlsl";
    static ID3DBlob* compile(const std::string& cache_dir){
        std::string cache;
        if(!cache_dir.empty()){
            uint64_t h=1469598103934665603ull;
            for(const char* p=kShader;*p;++p){h^=static_cast<uint8_t>(*p);h*=1099511628211ull;}
            char name[64];
            std::snprintf(name,sizeof name,"/hero_carry_%016llx.cso",static_cast<unsigned long long>(h));
            cache=cache_dir+name;
            std::string bytes;
            ID3DBlob* blob=nullptr;
            if(gdl::shader_cache_read(cache,bytes)&&gdl::shader_cache_valid_dxbc(bytes)&&
               SUCCEEDED(D3DCreateBlob(bytes.size(),&blob))){
                std::memcpy(blob->GetBufferPointer(),bytes.data(),bytes.size());
                return blob;
            }
        }
        ID3DBlob *code=nullptr,*error=nullptr;
        const HRESULT hr=D3DCompile(kShader,std::strlen(kShader),"hero_carry",nullptr,nullptr,"CSCarry","cs_5_0",
                                    D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_IEEE_STRICTNESS,0,&code,&error);
        if(FAILED(hr)){
            std::fprintf(stderr,"hero carry shader: %.*s\n",error?int(error->GetBufferSize()):0,error?static_cast<const char*>(error->GetBufferPointer()):"");
            code=nullptr;
        }
        if(error)error->Release();
        if(code&&!cache.empty())gdl::shader_cache_store(cache,code->GetBufferPointer(),code->GetBufferSize());
        return code;
    }
    ID3D12RootSignature* root_=nullptr;
    ID3D12PipelineState* state_=nullptr;
};
} // namespace gdl::hero
