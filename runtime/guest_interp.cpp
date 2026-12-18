// Exact fallback interpreter for untranslated guest code in RAM.
// See guest_interp.h for the contract. Every effect below is written as the
// expression the translator emits for that encoding (third_party/N64Recomp/
// src/vegas_codegen.h for the Vegas extensions, src/cgenerator.cpp and
// src/operations.cpp for the base table), so that interpreted and translated
// execution of the same words leave identical state. tests/runtime_tests.cpp
// (guest_interpreter_tests) runs hand translations in the generator's form
// side by side with this interpreter and compares the whole context.
#include "guest_interp.h"
#include "gdl_runtime.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

#pragma STDC FENV_ACCESS ON

namespace {
const bool stop_on_untranslated=std::getenv("GDL_STOP_ON_UNTRANSLATED")!=nullptr;

struct Stats {
    uint64_t instructions=0,units=0,entries=0;
    std::set<uint32_t> distinct;
    // Entry addresses already in `distinct`, direct-mapped: the widescreen gameplay variants enter the interpreter
    // about 3 million times in benchmark1 at a few dozen addresses, and a std::set insert on each was measurable.
    uint32_t seen[256]={};
    uint32_t expected_next=0;
    bool logged_cap=false;
    ~Stats() {
        if(entries)std::fprintf(stderr,"GDL interpreter: %llu untranslated instructions in %llu units, %llu entries at %zu distinct addresses\n",
            (unsigned long long)instructions,(unsigned long long)units,(unsigned long long)entries,distinct.size());
    }
} stats;

// Physical address of an instruction fetch. KSEG0/KSEG1 are direct; any
// other segment goes through the TLB exactly as the hook's fetch check does,
// so an unmapped target raises the guest's TLB refill / address error
// exception (as the R5000 and MAME do) instead of stopping the port.
inline uint32_t fetch_physical(gdl::Machine &m,uint32_t pc) {
    if((pc&0xc0000000u)==0x80000000u)return pc&0x1fffffffu;
    return m.translate(pc,4,false);
}
inline uint32_t fetch(gdl::Machine &m,uint32_t pc) {
    const uint32_t physical=fetch_physical(m,pc);
    uint32_t word=0;
    if((uint64_t)physical+4<=m.ram.size())std::memcpy(&word,m.ram.data()+physical,4); // little-endian host (see direct_ram_address)
    return word;
}
inline gpr S32G(uint64_t v){return (gpr)(int64_t)(int32_t)(uint32_t)v;}
inline void set_gpr(recomp_context *ctx,unsigned n,gpr v){if(n)ctx->regs[n]=v;}

[[noreturn]] void unsupported(recomp_context *ctx,uint32_t pc,uint32_t w){gdl_unsupported_instruction(ctx,pc,w);}

// Floating point. Each arithmetic form is begin / volatile result / end /
// store, exactly the generator's per-operation form (cgenerator.cpp
// process_binary_op/process_unary_op, vegas_codegen.h COP1X and recip).
template<typename F>
inline void fp_op_s(recomp_context *ctx,uint32_t pc,unsigned fd,F f){
    gdl_fp_begin(ctx);volatile float r=f();gdl_fp_end(ctx,pc);*gdl_fpr_s(ctx,fd)=r;
}
template<typename F>
inline void fp_op_d(recomp_context *ctx,uint32_t pc,unsigned fd,F f){
    gdl_fp_begin(ctx);volatile double r=f();gdl_fp_end(ctx,pc);*gdl_fpr_d(ctx,fd)=r;
}
template<typename F>
inline void fp_op_w(recomp_context *ctx,uint32_t pc,unsigned fd,F f){
    gdl_fp_begin(ctx);volatile uint32_t r=f();gdl_fp_end(ctx,pc);*gdl_fpr_u32(ctx,fd)=r;
}
template<typename F>
inline void fp_op_l(recomp_context *ctx,uint32_t pc,unsigned fd,F f){
    gdl_fp_begin(ctx);volatile uint64_t r=f();gdl_fp_end(ctx,pc);*gdl_fpr_u64(ctx,fd)=r;
}

void exec_cop1(uint8_t *rdram,recomp_context *ctx,uint32_t pc,uint32_t w) {
    (void)rdram;
    const unsigned rs=(w>>21)&31,rt=(w>>16)&31,rd=(w>>11)&31,sa=(w>>6)&31,fn=w&63;
    const gpr b=ctx->regs[rt];
    switch(rs){
    case 0:set_gpr(ctx,rt,(gpr)(int64_t)(int32_t)*gdl_fpr_u32(ctx,rd));return;      // MFC1
    case 1:set_gpr(ctx,rt,*gdl_fpr_u64(ctx,rd));return;                              // DMFC1
    case 2:set_gpr(ctx,rt,S32G(gdl_fcr_read(ctx,rd)));return;                         // CFC1
    case 4:*gdl_fpr_u32(ctx,rd)=(uint32_t)b;return;                                  // MTC1
    case 5:*gdl_fpr_u64(ctx,rd)=b;return;                                            // DMTC1
    case 6:gdl_fcr_write(ctx,rd,(uint32_t)b);return;                                 // CTC1
    default:break;
    }
    const unsigned fs=rd,ft=rt,fd=sa;
    if(rs==16){
        float *const s=gdl_fpr_s(ctx,fs);
        switch(fn){
        case 0x00:fp_op_s(ctx,pc,fd,[&]{return *s+*gdl_fpr_s(ctx,ft);});return;
        case 0x01:fp_op_s(ctx,pc,fd,[&]{return *s-*gdl_fpr_s(ctx,ft);});return;
        case 0x02:fp_op_s(ctx,pc,fd,[&]{return MUL_S(*s,*gdl_fpr_s(ctx,ft));});return;
        case 0x03:fp_op_s(ctx,pc,fd,[&]{return DIV_S(*s,*gdl_fpr_s(ctx,ft));});return;
        case 0x04:fp_op_s(ctx,pc,fd,[&]{return sqrtf(*s);});return;
        case 0x05:fp_op_s(ctx,pc,fd,[&]{return fabsf(*s);});return;
        case 0x06:*gdl_fpr_s(ctx,fd)=*s;return;                                      // MOV.S (no FP environment)
        case 0x07:fp_op_s(ctx,pc,fd,[&]{return -*s;});return;
        case 0x08:fp_op_l(ctx,pc,fd,[&]{return (uint64_t)llroundf(*s);});return;
        case 0x09:fp_op_l(ctx,pc,fd,[&]{return (uint64_t)TRUNC_L_S(*s);});return;
        case 0x0a:fp_op_l(ctx,pc,fd,[&]{return (uint64_t)S64(ceilf(*s));});return;
        case 0x0b:fp_op_l(ctx,pc,fd,[&]{return (uint64_t)S64(floorf(*s));});return;
        case 0x0c:fp_op_w(ctx,pc,fd,[&]{return (uint32_t)lroundf(*s);});return;
        case 0x0d:fp_op_w(ctx,pc,fd,[&]{return (uint32_t)TRUNC_W_S(*s);});return;
        case 0x0e:fp_op_w(ctx,pc,fd,[&]{return (uint32_t)S32(ceilf(*s));});return;
        case 0x0f:fp_op_w(ctx,pc,fd,[&]{return (uint32_t)S32(floorf(*s));});return;
        case 0x11:if((ctx->fcc[(rt>>2)&7]!=0)==((rt&1)!=0))*gdl_fpr_u32(ctx,fd)=*gdl_fpr_u32(ctx,fs);return; // MOVF/MOVT.S
        case 0x12:if(b==0)*gdl_fpr_u32(ctx,fd)=*gdl_fpr_u32(ctx,fs);return;           // MOVZ.S
        case 0x13:if(b!=0)*gdl_fpr_u32(ctx,fd)=*gdl_fpr_u32(ctx,fs);return;           // MOVN.S
        case 0x15:fp_op_s(ctx,pc,fd,[&]{return 1.0f/(*s);});return;                  // RECIP.S
        case 0x16:fp_op_s(ctx,pc,fd,[&]{return 1.0f/(sqrtf(*s));});return;           // RSQRT.S
        case 0x21:fp_op_d(ctx,pc,fd,[&]{return CVT_D_S(*s);});return;
        case 0x24:fp_op_w(ctx,pc,fd,[&]{return (uint32_t)CVT_W_S(*s);});return;
        case 0x25:fp_op_l(ctx,pc,fd,[&]{return (uint64_t)CVT_L_S(*s);});return;
        default:
            if(fn>=0x30){gdl_fp_compare_s(ctx,*s,*gdl_fpr_s(ctx,ft),fn&15,(w>>8)&7,pc);return;}
            break;
        }
    }else if(rs==17){
        double *const s=gdl_fpr_d(ctx,fs);
        switch(fn){
        case 0x00:fp_op_d(ctx,pc,fd,[&]{return *s+*gdl_fpr_d(ctx,ft);});return;
        case 0x01:fp_op_d(ctx,pc,fd,[&]{return *s-*gdl_fpr_d(ctx,ft);});return;
        case 0x02:fp_op_d(ctx,pc,fd,[&]{return MUL_D(*s,*gdl_fpr_d(ctx,ft));});return;
        case 0x03:fp_op_d(ctx,pc,fd,[&]{return DIV_D(*s,*gdl_fpr_d(ctx,ft));});return;
        case 0x04:fp_op_d(ctx,pc,fd,[&]{return sqrt(*s);});return;
        case 0x05:fp_op_d(ctx,pc,fd,[&]{return fabs(*s);});return;
        case 0x06:*gdl_fpr_d(ctx,fd)=*s;return;                                      // MOV.D
        case 0x07:fp_op_d(ctx,pc,fd,[&]{return -*s;});return;
        case 0x08:fp_op_l(ctx,pc,fd,[&]{return (uint64_t)llround(*s);});return;
        case 0x09:fp_op_l(ctx,pc,fd,[&]{return (uint64_t)TRUNC_L_D(*s);});return;
        case 0x0a:fp_op_l(ctx,pc,fd,[&]{return (uint64_t)S64(ceil(*s));});return;
        case 0x0b:fp_op_l(ctx,pc,fd,[&]{return (uint64_t)S64(floor(*s));});return;
        case 0x0c:fp_op_w(ctx,pc,fd,[&]{return (uint32_t)lround(*s);});return;
        case 0x0d:fp_op_w(ctx,pc,fd,[&]{return (uint32_t)TRUNC_W_D(*s);});return;
        case 0x0e:fp_op_w(ctx,pc,fd,[&]{return (uint32_t)S32(ceil(*s));});return;
        case 0x0f:fp_op_w(ctx,pc,fd,[&]{return (uint32_t)S32(floor(*s));});return;
        case 0x11:if((ctx->fcc[(rt>>2)&7]!=0)==((rt&1)!=0))*gdl_fpr_u64(ctx,fd)=*gdl_fpr_u64(ctx,fs);return;
        case 0x12:if(b==0)*gdl_fpr_u64(ctx,fd)=*gdl_fpr_u64(ctx,fs);return;
        case 0x13:if(b!=0)*gdl_fpr_u64(ctx,fd)=*gdl_fpr_u64(ctx,fs);return;
        case 0x15:fp_op_d(ctx,pc,fd,[&]{return 1.0/(*s);});return;
        case 0x16:fp_op_d(ctx,pc,fd,[&]{return 1.0/(sqrt(*s));});return;
        case 0x20:fp_op_s(ctx,pc,fd,[&]{return CVT_S_D(*s);});return;
        case 0x24:fp_op_w(ctx,pc,fd,[&]{return (uint32_t)CVT_W_D(*s);});return;
        case 0x25:fp_op_l(ctx,pc,fd,[&]{return (uint64_t)CVT_L_D(*s);});return;
        default:
            if(fn>=0x30){gdl_fp_compare_d(ctx,*s,*gdl_fpr_d(ctx,ft),fn&15,(w>>8)&7,pc);return;}
            break;
        }
    }else if(rs==20){                                                                // W
        if(fn==0x20){fp_op_s(ctx,pc,fd,[&]{return CVT_S_W(*gdl_fpr_u32(ctx,fs));});return;}
        if(fn==0x21){fp_op_d(ctx,pc,fd,[&]{return CVT_D_W(*gdl_fpr_u32(ctx,fs));});return;}
    }else if(rs==21){                                                                // L
        if(fn==0x20){fp_op_s(ctx,pc,fd,[&]{return CVT_S_L(*gdl_fpr_u64(ctx,fs));});return;}
        if(fn==0x21){fp_op_d(ctx,pc,fd,[&]{return CVT_D_L(*gdl_fpr_u64(ctx,fs));});return;}
    }
    unsupported(ctx,pc,w);
}

void exec_cop1x(uint8_t *rdram,recomp_context *ctx,uint32_t pc,uint32_t w) {
    const unsigned rs=(w>>21)&31,rt=(w>>16)&31,rd=(w>>11)&31,sa=(w>>6)&31,fn=w&63;
    const uint64_t indexed=ctx->regs[rs]+ctx->regs[rt];
    switch(fn){
    case 0x00:*gdl_fpr_u32(ctx,sa)=gdl_load32(ctx,rdram,indexed);return;            // LWXC1
    case 0x01:*gdl_fpr_u64(ctx,sa)=gdl_load64(ctx,rdram,indexed);return;            // LDXC1
    case 0x08:gdl_store32(ctx,rdram,indexed,*gdl_fpr_u32(ctx,rd));return;           // SWXC1 (fs in bits 15:11, MIPS IV)
    case 0x09:gdl_store64(ctx,rdram,indexed,*gdl_fpr_u64(ctx,rd));return;           // SDXC1
    case 0x0f:gdl_pref(ctx,rd,indexed,pc);return;                                   // PREFX
    default:break;
    }
    if(fn>=0x20&&(fn&7)<=1){
        // MADD/MSUB/NMADD/NMSUB: fd(sa) = [-]((fs(rd) * ft(rt)) +/- fr(rs)),
        // product and sum separately rounded (R5000 is not fused).
        const bool wide=fn&1,subtract=fn&8,negate=fn&16;
        gdl_fp_begin(ctx);
        if(wide){
            volatile double product=*gdl_fpr_d(ctx,rd)**gdl_fpr_d(ctx,rt);
            volatile double sum=subtract?product-*gdl_fpr_d(ctx,rs):product+*gdl_fpr_d(ctx,rs);
            gdl_fp_end(ctx,pc);*gdl_fpr_d(ctx,sa)=negate?-sum:sum;
        }else{
            volatile float product=*gdl_fpr_s(ctx,rd)**gdl_fpr_s(ctx,rt);
            volatile float sum=subtract?product-*gdl_fpr_s(ctx,rs):product+*gdl_fpr_s(ctx,rs);
            gdl_fp_end(ctx,pc);*gdl_fpr_s(ctx,sa)=negate?-sum:sum;
        }
        return;
    }
    unsupported(ctx,pc,w);
}

// One non-control instruction after its hook. Returns true when a helper
// owns the continuation (SYSCALL, BREAK, ERET), as the generated "return;".
bool exec(uint8_t *rdram,recomp_context *ctx,uint32_t pc,uint32_t w) {
    const unsigned op=w>>26,rs=(w>>21)&31,rt=(w>>16)&31,rd=(w>>11)&31,sa=(w>>6)&31,fn=w&63;
    const gpr a=ctx->regs[rs],b=ctx->regs[rt];
    const int64_t simm=(int16_t)(w&0xffff);
    const uint64_t uimm=w&0xffffu;
    const uint64_t address=a+(uint64_t)simm;
    switch(op){
    case 0x00:
        switch(fn){
        case 0x00:set_gpr(ctx,rd,S32G(b<<sa));return false;                                   // SLL
        case 0x01:if((ctx->fcc[(rt>>2)&7]!=0)==((rt&1)!=0))set_gpr(ctx,rd,a);return false;    // MOVF/MOVT
        case 0x02:set_gpr(ctx,rd,S32G((uint32_t)b>>sa));return false;                         // SRL
        case 0x03:set_gpr(ctx,rd,S32G((uint64_t)((int64_t)b>>sa)));return false;               // SRA (S32(SIGNED(rt) >> sa))
        case 0x04:set_gpr(ctx,rd,S32G(b<<(a&31)));return false;                                // SLLV
        case 0x06:set_gpr(ctx,rd,S32G((uint32_t)b>>(a&31)));return false;                      // SRLV
        case 0x07:set_gpr(ctx,rd,S32G((uint64_t)((int64_t)b>>(a&31))));return false;           // SRAV
        case 0x0a:if(b==0)set_gpr(ctx,rd,a);return false;                                      // MOVZ
        case 0x0b:if(b!=0)set_gpr(ctx,rd,a);return false;                                      // MOVN
        case 0x0c:gdl_syscall(rdram,ctx,pc);return true;
        case 0x0d:gdl_break(rdram,ctx,pc);return true;
        case 0x0f:gdl_sync(ctx,pc);return false;
        case 0x10:set_gpr(ctx,rd,ctx->hi);return false;
        case 0x11:ctx->hi=a;return false;
        case 0x12:set_gpr(ctx,rd,ctx->lo);return false;
        case 0x13:ctx->lo=a;return false;
        case 0x14:set_gpr(ctx,rd,b<<(a&63));return false;                                      // DSLLV
        case 0x16:set_gpr(ctx,rd,b>>(a&63));return false;                                      // DSRLV
        case 0x17:set_gpr(ctx,rd,(uint64_t)((int64_t)b>>(a&63)));return false;                 // DSRAV
        case 0x18:{const uint64_t result=(uint64_t)(S64(S32(a))*S64(S32(b)));ctx->lo=S32G(result);ctx->hi=S32G(result>>32);return false;}
        case 0x19:{const uint64_t result=U64(U32(a))*U64(U32(b));ctx->lo=S32G(result);ctx->hi=S32G(result>>32);return false;}
        case 0x1a:{const int32_t va=(int32_t)a,vb=(int32_t)b;
            if(vb==0){ctx->lo=va<0?1:UINT64_MAX;ctx->hi=(gpr)(int64_t)va;}
            else if(va==INT32_MIN&&vb==-1){ctx->lo=(gpr)(int64_t)va;ctx->hi=0;}
            else{ctx->lo=S32G((uint32_t)(va/vb));ctx->hi=S32G((uint32_t)(va%vb));}
            return false;}
        case 0x1b:{const uint32_t va=(uint32_t)a,vb=(uint32_t)b;
            if(vb==0){ctx->lo=UINT64_MAX;ctx->hi=S32G(va);}
            else{ctx->lo=S32G(va/vb);ctx->hi=S32G(va%vb);}
            return false;}
        case 0x1c:DMULT(S64(a),S64(b),(int64_t*)&ctx->lo,(int64_t*)&ctx->hi);return false;
        case 0x1d:DMULTU(U64(a),U64(b),&ctx->lo,&ctx->hi);return false;
        case 0x1e:{const int64_t va=(int64_t)a,vb=(int64_t)b;
            if(vb==0){ctx->lo=va<0?1:UINT64_MAX;ctx->hi=(gpr)(int64_t)va;}
            else if(va==INT64_MIN&&vb==-1){ctx->lo=(gpr)(int64_t)va;ctx->hi=0;}
            else{ctx->lo=U64(va/vb);ctx->hi=U64(va%vb);}
            return false;}
        case 0x1f:{const uint64_t va=a,vb=b;
            if(vb==0){ctx->lo=UINT64_MAX;ctx->hi=va;}
            else{ctx->lo=U64(va/vb);ctx->hi=U64(va%vb);}
            return false;}
        case 0x20:case 0x22:{const uint32_t va=(uint32_t)a,vb=(uint32_t)b;const uint32_t vr=fn==0x22?va-vb:va+vb;  // ADD/SUB
            const uint32_t ovf=fn==0x22?((va^vb)&(va^vr)):(~(va^vb)&(va^vr));
            if((ovf>>31)!=0)gdl_overflow(ctx,pc);
            set_gpr(ctx,rd,S32G(vr));return false;}
        case 0x21:set_gpr(ctx,rd,ADD32(a,b));return false;
        case 0x23:set_gpr(ctx,rd,SUB32(a,b));return false;
        case 0x24:set_gpr(ctx,rd,a&b);return false;
        case 0x25:set_gpr(ctx,rd,a|b);return false;
        case 0x26:set_gpr(ctx,rd,a^b);return false;
        case 0x27:set_gpr(ctx,rd,~(a|b));return false;
        case 0x2a:set_gpr(ctx,rd,SIGNED(a)<SIGNED(b)?1:0);return false;
        case 0x2b:set_gpr(ctx,rd,a<b?1:0);return false;
        case 0x2c:case 0x2e:{const uint64_t va=a,vb=b;const uint64_t vr=fn==0x2e?va-vb:va+vb;                  // DADD/DSUB
            const uint64_t ovf=fn==0x2e?((va^vb)&(va^vr)):(~(va^vb)&(va^vr));
            if((ovf>>63)!=0)gdl_overflow(ctx,pc);
            set_gpr(ctx,rd,vr);return false;}
        case 0x2d:set_gpr(ctx,rd,a+b);return false;
        case 0x2f:set_gpr(ctx,rd,a-b);return false;
        case 0x30:if(S64(a)>=S64(b))gdl_trap(ctx,pc,(w>>6)&1023);return false;
        case 0x31:if(a>=b)gdl_trap(ctx,pc,(w>>6)&1023);return false;
        case 0x32:if(S64(a)<S64(b))gdl_trap(ctx,pc,(w>>6)&1023);return false;
        case 0x33:if(a<b)gdl_trap(ctx,pc,(w>>6)&1023);return false;
        case 0x34:if(a==b)gdl_trap(ctx,pc,(w>>6)&1023);return false;
        case 0x36:if(a!=b)gdl_trap(ctx,pc,(w>>6)&1023);return false;
        case 0x38:set_gpr(ctx,rd,b<<sa);return false;
        case 0x3a:set_gpr(ctx,rd,b>>sa);return false;
        case 0x3b:set_gpr(ctx,rd,(uint64_t)((int64_t)b>>sa));return false;
        case 0x3c:set_gpr(ctx,rd,b<<(sa+32));return false;
        case 0x3e:set_gpr(ctx,rd,b>>(sa+32));return false;
        case 0x3f:set_gpr(ctx,rd,(uint64_t)((int64_t)b>>(sa+32)));return false;
        default:break;
        }
        break;
    case 0x01:
        if(rt>=8&&rt<=14&&rt!=13){                                                             // TGEI..TNEI
            const gpr rhs=(gpr)simm;bool c=false;
            switch(rt-8){case 0:c=S64(a)>=S64(rhs);break;case 1:c=a>=rhs;break;case 2:c=S64(a)<S64(rhs);break;
                         case 3:c=a<rhs;break;case 4:c=a==rhs;break;case 6:c=a!=rhs;break;}
            if(c)gdl_trap(ctx,pc,0);
            return false;
        }
        break;
    case 0x08:case 0x18:{                                                                     // ADDI/DADDI
        if(op==0x08){const uint32_t va=(uint32_t)a,vb=(uint32_t)simm,vr=va+vb;
            if(((~(va^vb)&(va^vr))>>31)!=0)gdl_overflow(ctx,pc);set_gpr(ctx,rt,S32G(vr));}
        else{const uint64_t va=a,vb=(uint64_t)simm,vr=va+vb;
            if(((~(va^vb)&(va^vr))>>63)!=0)gdl_overflow(ctx,pc);set_gpr(ctx,rt,vr);}
        return false;}
    case 0x09:set_gpr(ctx,rt,ADD32(a,(uint64_t)simm));return false;
    case 0x0a:set_gpr(ctx,rt,SIGNED(a)<simm?1:0);return false;
    case 0x0b:set_gpr(ctx,rt,a<(uint64_t)simm?1:0);return false;
    case 0x0c:set_gpr(ctx,rt,a&uimm);return false;
    case 0x0d:set_gpr(ctx,rt,a|uimm);return false;
    case 0x0e:set_gpr(ctx,rt,a^uimm);return false;
    case 0x0f:set_gpr(ctx,rt,S32G(uimm<<16));return false;
    case 0x10:
        if(rs==0){set_gpr(ctx,rt,S32G(gdl_cp0_read(ctx,rd,w&7)));return false;}
        if(rs==1){set_gpr(ctx,rt,gdl_cp0_read(ctx,rd,w&7));return false;}
        if(rs==4){gdl_cp0_write(ctx,rd,w&7,U32(b));return false;}
        if(rs==5){gdl_cp0_write(ctx,rd,w&7,b);return false;}
        if(rs==16&&(fn==1||fn==2||fn==6||fn==8)){gdl_tlb(ctx,fn,pc);return false;}
        if(rs==16&&fn==0x18){gdl_eret(rdram,ctx,pc);return true;}
        break;
    case 0x11:exec_cop1(rdram,ctx,pc,w);return false;
    case 0x13:exec_cop1x(rdram,ctx,pc,w);return false;
    case 0x19:set_gpr(ctx,rt,a+(uint64_t)simm);return false;
    case 0x1a:set_gpr(ctx,rt,gdl_do_ldl(ctx,rdram,b,a,(gpr)simm));return false;
    case 0x1b:set_gpr(ctx,rt,gdl_do_ldr(ctx,rdram,b,a,(gpr)simm));return false;
    case 0x20:set_gpr(ctx,rt,(gpr)(int64_t)(int8_t)gdl_load8(ctx,rdram,GDL_EA(a,simm)));return false;
    case 0x21:set_gpr(ctx,rt,(gpr)(int64_t)(int16_t)gdl_load16(ctx,rdram,GDL_EA(a,simm)));return false;
    case 0x22:set_gpr(ctx,rt,gdl_do_lwl(ctx,rdram,b,a,(gpr)simm));return false;
    case 0x23:set_gpr(ctx,rt,(gpr)(int64_t)(int32_t)gdl_load32(ctx,rdram,GDL_EA(a,simm)));return false;
    case 0x24:set_gpr(ctx,rt,gdl_load8(ctx,rdram,GDL_EA(a,simm)));return false;
    case 0x25:set_gpr(ctx,rt,gdl_load16(ctx,rdram,GDL_EA(a,simm)));return false;
    case 0x26:set_gpr(ctx,rt,gdl_do_lwr(ctx,rdram,b,a,(gpr)simm));return false;
    case 0x27:set_gpr(ctx,rt,gdl_load32(ctx,rdram,GDL_EA(a,simm)));return false;
    case 0x28:gdl_store8(ctx,rdram,address,b);return false;
    case 0x29:gdl_store16(ctx,rdram,address,b);return false;
    case 0x2a:gdl_swl(ctx,rdram,address,b);return false;
    case 0x2b:gdl_store32(ctx,rdram,address,b);return false;
    case 0x2c:gdl_sdl(ctx,rdram,address,b);return false;
    case 0x2d:gdl_sdr(ctx,rdram,address,b);return false;
    case 0x2e:gdl_swr(ctx,rdram,address,b);return false;
    case 0x2f:gdl_cache(ctx,rt,address,pc);return false;
    case 0x30:set_gpr(ctx,rt,gdl_ll32(ctx,rdram,address));return false;
    case 0x31:*gdl_fpr_u32(ctx,rt)=(uint32_t)(int32_t)gdl_load32(ctx,rdram,GDL_EA(a,simm));return false;
    case 0x33:gdl_pref(ctx,rt,address,pc);return false;
    case 0x34:set_gpr(ctx,rt,gdl_ll64(ctx,rdram,address));return false;
    case 0x35:*gdl_fpr_u64(ctx,rt)=gdl_load64(ctx,rdram,GDL_EA(a,simm));return false;
    case 0x37:set_gpr(ctx,rt,gdl_load64(ctx,rdram,GDL_EA(a,simm)));return false;
    case 0x38:set_gpr(ctx,rt,gdl_sc32(ctx,rdram,address,b));return false;
    case 0x39:gdl_store32(ctx,rdram,address,*gdl_fpr_u32(ctx,rt));return false;
    case 0x3c:set_gpr(ctx,rt,gdl_sc64(ctx,rdram,address,b));return false;
    case 0x3d:gdl_store64(ctx,rdram,address,*gdl_fpr_u64(ctx,rt));return false;
    case 0x3f:gdl_store64(ctx,rdram,address,b);return false;
    default:break;
    }
    unsupported(ctx,pc,w);
}
} // namespace

namespace gdl {
bool guest_interp_eligible(const Machine &m,uint32_t pc) {
    if(stop_on_untranslated||!m.options.interpret_untranslated||(pc&3))return false;
    // KSEG0/KSEG1 outside RAM keeps the stop. Mapped segments are decided by
    // guest_interpret: the TLB either raises the fetch exception or yields
    // the physical word (outside RAM: missing_translation stop).
    if((pc&0xc0000000u)!=0x80000000u)return m.game_loaded;
    return (uint64_t)(pc&0x1fffffffu)+4<=m.ram.size();
}

GuestInterpStats guest_interp_stats() {
    return {stats.instructions,stats.units,stats.entries,stats.distinct.size()};
}

namespace {
// One unit (see guest_interpret). Returns false when a helper owns the continuation (SYSCALL, BREAK, ERET), as the
// generated "return;": the caller must then go back to the dispatcher.
bool interpret_unit(Machine &m,uint8_t *rdram,recomp_context *ctx,uint32_t pc) {
    if((pc&0xc0000000u)!=0x80000000u) {
        const uint32_t physical=fetch_physical(m,pc); // may raise the TLB/address-error fetch exception
        if((uint64_t)physical+4>m.ram.size())
        {char text[96];std::snprintf(text,sizeof text,"no generated code chunk contains 0x%08x (mapped to non-RAM physical 0x%08x)",pc,physical);
            throw Stop("missing_translation",text,pc,pc);}
    }
    if(pc!=stats.expected_next) {
        ++stats.entries;
        uint32_t &seen=stats.seen[(pc>>2)&255u];
        if(seen!=pc) {
            seen=pc;
            if(stats.distinct.insert(pc).second) {
                if(stats.distinct.size()<=64)
                    std::fprintf(stderr,"GDL interpreter: running untranslated RAM code at 0x%08x (ra=0x%08x, word 0x%08x)\n",
                        pc,(uint32_t)ctx->r31,fetch(m,pc));
                else if(!stats.logged_cap){stats.logged_cap=true;std::fprintf(stderr,"GDL interpreter: more than 64 distinct addresses, further ones are only counted\n");}
            }
        }
    }
    ++stats.units;
    const uint64_t before=ctx->instructions;
    struct Count { const uint64_t &now; uint64_t start; ~Count(){stats.instructions+=now-start;} } count{ctx->instructions,before};
    stats.expected_next=0;
    const uint32_t w=fetch(m,pc);
    if(!GDL_INSTRUCTION_IS_BRANCH(w)) {
        gdl_step(ctx,pc,w);
        if(exec(rdram,ctx,pc,w))return false;
        ctx->pc=pc+4;stats.expected_next=ctx->pc;
        return true;
    }
    // Control transfer: hook, condition/target captured before the delay
    // slot, link write, then the delay slot (only when taken for a likely
    // branch), exactly the generator's emit_vegas_control order.
    gdl_step(ctx,pc,w);
    const unsigned op=w>>26,rs=(w>>21)&31,rt=(w>>16)&31,rd=(w>>11)&31,fn=w&63;
    const gpr a=ctx->regs[rs],b=ctx->regs[rt];
    bool taken=true,likely=false;
    uint32_t target;
    if(op==2||op==3) {
        target=((pc+4)&0xf0000000u)|((w&0x03ffffffu)<<2);
        if(op==3)ctx->r31=S32G(pc+8);
    }else if(op==0&&(fn==8||fn==9)) {
        target=(uint32_t)a;
        if(fn==9)set_gpr(ctx,rd,S32G(pc+8));
    }else {
        target=pc+4+uint32_t(int32_t(int16_t(w&0xffff))*4);
        bool link=false;
        if(op>=4&&op<=7){
            taken=op==4?a==b:op==5?a!=b:op==6?S64(a)<=0:S64(a)>0;
        }else if(op>=0x14&&op<=0x17){
            likely=true;taken=op==0x14?a==b:op==0x15?a!=b:op==0x16?S64(a)<=0:S64(a)>0;
        }else if(op==1){
            likely=(rt&2)!=0;link=(rt&16)!=0;taken=(rt&1)?S64(a)>=0:S64(a)<0;
        }else { // COP1 BC1x
            likely=(rt&2)!=0;taken=(rt&1)?ctx->fcc[(rt>>2)&7]!=0:ctx->fcc[(rt>>2)&7]==0;
        }
        if(link)ctx->r31=S32G(pc+8);
    }
    if(likely&&!taken){ctx->pc=pc+8;stats.expected_next=ctx->pc;return true;}
    ctx->in_delay_slot=1;ctx->branch_pc=pc;
    const uint32_t d=fetch(m,pc+4);
    if(GDL_INSTRUCTION_IS_BRANCH(d)) {
        gdl_step(ctx,pc+4,d);
        unsupported(ctx,pc+4,d); // a branch in a delay slot is undefined; the translator rejects it too
    }
    gdl_step(ctx,pc+4,d);
    if(exec(rdram,ctx,pc+4,d))return false;
    ctx->in_delay_slot=0;
    ctx->pc=taken?target:pc+8;stats.expected_next=ctx->pc;
    return true;
}
} // namespace

void guest_interpret(uint8_t *rdram,recomp_context *ctx,uint32_t pc) {
    interpret_unit(*static_cast<Machine*>(ctx->runtime),rdram,ctx,pc);
}

void guest_interpret_run(uint8_t *rdram,recomp_context *ctx,uint32_t pc) {
    auto &m=*static_cast<Machine*>(ctx->runtime);
    // gdl_dispatch, given the next PC, would: retire the pending instruction, reject a misaligned PC, offer it to
    // pc_hook, look for a translated chunk and, finding none, hand an eligible RAM address straight back here.
    // While that is the outcome, stay here instead. Skipping the dispatcher's retirement only leaves the instruction
    // pending for the next unit's own hook, which retires it exactly as the dispatcher would (or, inside a proved
    // quiet interval, defers it as it does between two translated instructions). The next unit's hook therefore
    // makes the same decisions: interrupts, host poll, slice and budget stops. A pc_hook sees every dispatched PC,
    // so with one installed every unit still goes back through the dispatcher. The bound only keeps a guest loop
    // that never reaches translated code from staying here unobserved; returning is always exact.
    // Each unit was a dispatcher round trip with the fully hooked instruction path (the widescreen gameplay
    // variants: about 13 units per EnemyIsOnScreen call, 37 million units in one benchmark1 replay).
    for(unsigned n=0;n<4096u;++n) {
        if(!interpret_unit(m,rdram,ctx,pc))return;
        const uint32_t next=ctx->pc,low=next&0x1fffffffu;
        if(ctx->in_delay_slot||(next&3)||m.pc_hook||(low>=0x1fc00000u&&low<0x1fc80000u)||   // boot ROM: dispatcher stop
           m.find_function(next)||!guest_interp_eligible(m,next))return;
        ctx->pc_bias=(next>=0xa0000000u&&next<0xc0000000u)?0x20000000u:0;
        pc=next;
    }
}
}
