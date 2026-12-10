/* Direct-entry bit capture for rounding observation or sampled RNE accuracy.
   Keep the call shapes and semantic probes; this is not a full ABI test. */
#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#include "rounding_case.h"
/* Nx-only runs (migrated four functions) have no array entry points. */
#ifndef NX_ONLY
#define NX_ONLY 0
#endif
/* RA_ABI_GATE turns the expf cell collector into the executable contract hard
   gate: sentinel probes, vstart/v-register evidence and the directed
   sticky-flag/errno set.  Only the expf cell header defines it, so the cosf
   cell path keeps its historical collector shape. */
#ifndef RA_ABI_GATE
#define RA_ABI_GATE 0
#endif
/* CANONICAL_VL=1 always enters with the full VL so every emitted numeric lane
   is active; the default keeps the historical rotating entering-vl states. */
/* LMUL_BITS selects the LMUL cells of an f32 cell run: bit m enables LMUL 1<<m.
   The default keeps the historical m1+m2 captures; the cell collector emits it
   from --lmuls so one sample count can be spread over 1/2/4/8. */
#ifndef LMUL_BITS
#define LMUL_BITS 3u
#endif
#ifndef CANONICAL_VL
#define CANONICAL_VL 0
#endif
#ifndef SEMANTIC_MIXED
#define SEMANTIC_MIXED 2
#endif
#ifndef SEMANTIC_IVS
#define SEMANTIC_IVS 4
#endif
extern int printf_(const char *, ...);
extern void _putc(char);
#if SINGLE
typedef float real_t;
typedef uint32_t bits_t;
#define GUARD UINT32_C(0x5aa55aa5)
#else
typedef double real_t;
typedef uint64_t bits_t;
#define GUARD UINT64_C(0x5aa55aa55aa55aa5)
#endif
#define MAX_VLENB 2048
#define MAX_LANES 512
#define CAP 512
#ifndef SAMPLE_COUNT
#define SAMPLE_COUNT ORACLE_COUNT
#define FRM_COUNT 5
#else
#define FRM_COUNT 1
#endif
#ifndef ERRNO_TLS_OFFSET
#error ERRNO_TLS_OFFSET must come from the final ELF TLS symbol table
#endif
extern char __tls_base[];
extern __thread unsigned char scalar_vec_tls_anchor;
extern void NX1(void), NX2(void);
#if !NX_ONLY
extern void ARRAY1(size_t,const real_t*,const real_t*,real_t*);
extern void ARRAY2(size_t,const real_t*,const real_t*,real_t*);
typedef void (*array_t)(size_t,const real_t*,const real_t*,real_t*);
#endif
typedef void (*entry_t)(void);
typedef void (*probe_t)(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
#if SINGLE
extern void nx_probe_f32m1(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
extern void nx_probe_f32m2(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
#if LMUL_BITS > 3u
/* LMUL 4/8 cells need the wide probes and the wide Nx entries. */
extern void NX3(void), NX4(void);
extern void nx_probe_f32m4(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
extern void nx_probe_f32m8(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
static const probe_t probes[]={nx_probe_f32m1,nx_probe_f32m2,nx_probe_f32m4,nx_probe_f32m8};
static const entry_t entries[]={NX1,NX2,NX3,NX4};
#else
static const probe_t probes[]={nx_probe_f32m1,nx_probe_f32m2};
static const entry_t entries[]={NX1,NX2};
#endif
#else
extern void nx_probe_f64m1(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
extern void nx_probe_f64m2(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
static const probe_t probes[]={nx_probe_f64m1,nx_probe_f64m2};
static const entry_t entries[]={NX1,NX2};
#endif
#if !NX_ONLY
static const array_t arrays[]={ARRAY1,ARRAY2};
#endif
static real_t x[CAP],z[CAP],y[CAP+2];
static bits_t input_x[CAP],input_z[CAP];
static unsigned char snapshot[15*MAX_VLENB];
static uint64_t state[4];
static real_t val(bits_t b){real_t r;__builtin_memcpy(&r,&b,sizeof r);return r;}
static bits_t bits(real_t r){bits_t b;__builtin_memcpy(&b,&r,sizeof b);return b;}
/* Fixed-width hex written directly to serial: no per-lane printf formatting. */
static void hex(bits_t b){static const char d[]="0123456789abcdef";for(int i=(int)(2*sizeof b)-1;i>=0;--i)_putc(d[(b>>(i*4))&15]);}
static void put(char c){_putc(c);}
static unsigned errors;
static uint64_t groups,lanes;
#if RA_ABI_GATE && SINGLE
/* The sentinel probe also snapshots s1-s11, f8/f9/f18-f27 and the restored sp;
   s0 is its frame anchor and is not a sentinel (a corrupted anchor makes the
   post-call evidence unreachable, which surfaces as a crash = failure). */
typedef void (*sentinel_probe_t)(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*,uint64_t*);
extern void nx_probe_f32m1_sentinel(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*,uint64_t*);
extern void nx_probe_f32m2_sentinel(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*,uint64_t*);
extern void nx_probe_f32m4_sentinel(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*,uint64_t*);
extern void nx_probe_f32m8_sentinel(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*,uint64_t*);
static const sentinel_probe_t sentinel_probes[]={nx_probe_f32m1_sentinel,nx_probe_f32m2_sentinel,nx_probe_f32m4_sentinel,nx_probe_f32m8_sentinel};
#define ABI_INT_SENTINELS 11u
#define ABI_FP_SENTINELS 12u
#define ABI_SENT_WORDS (ABI_INT_SENTINELS+ABI_FP_SENTINELS+1u)
static uint64_t abi_state[ABI_SENT_WORDS];
static const unsigned char abi_preserved[]={1,2,3,4,5,6,7,24,25,26,27,28,29,30,31};
static const unsigned abi_fp_regs[]={8,9,18,19,20,21,22,23,24,25,26,27};
static uint64_t abi_int_pattern(unsigned r){return (uint64_t)(r*37u+11u);}
static uint64_t abi_fp_pattern(unsigned r){return UINT64_C(0xffffffff00000000)|(uint64_t)(r*53u+17u);}
static void abi_verify(unsigned m,char kind,size_t id){
 size_t vlenb;__asm__ volatile("csrr %0,vlenb":"=r"(vlenb));
 if(state[2]!=0){++errors;printf_("RA_ERROR kind=abi-vstart m=%u kind=%c id=%u got=%llu\n",1u<<m,kind,(unsigned)id,(unsigned long long)state[2]);}
 for(unsigned k=0;k<sizeof abi_preserved/sizeof *abi_preserved;++k){
  unsigned char want=(unsigned char)(abi_preserved[k]*7u+3u);
  for(size_t j=0;j<vlenb;++j)if(snapshot[k*vlenb+j]!=want){
   ++errors;printf_("RA_ERROR kind=abi-vector-byte m=%u kind=%c id=%u reg=v%u byte=%u got=%u want=%u\n",1u<<m,kind,(unsigned)id,(unsigned)abi_preserved[k],(unsigned)j,(unsigned)snapshot[k*vlenb+j],(unsigned)want);break;
  }
 }
 for(unsigned k=0;k<ABI_INT_SENTINELS;++k)if(abi_state[k]!=abi_int_pattern(k+1u)){
  ++errors;printf_("RA_ERROR kind=abi-int-sentinel m=%u kind=%c id=%u reg=s%u got=%llu want=%llu\n",1u<<m,kind,(unsigned)id,k+1u,(unsigned long long)abi_state[k],(unsigned long long)abi_int_pattern(k+1u));break;
 }
 for(unsigned k=0;k<ABI_FP_SENTINELS;++k)if(abi_state[ABI_INT_SENTINELS+k]!=abi_fp_pattern(abi_fp_regs[k])){
  ++errors;printf_("RA_ERROR kind=abi-fp-sentinel m=%u kind=%c id=%u reg=f%u got=%llu want=%llu\n",1u<<m,kind,(unsigned)id,abi_fp_regs[k],(unsigned long long)abi_state[ABI_INT_SENTINELS+k],(unsigned long long)abi_fp_pattern(abi_fp_regs[k]));break;
 }
 if(abi_state[ABI_SENT_WORDS-1]){
  ++errors;printf_("RA_ERROR kind=abi-sp m=%u kind=%c id=%u\n",1u<<m,kind,(unsigned)id);
 }
}
#endif
static void call(unsigned iface,unsigned m,unsigned rm,char kind,size_t id,size_t n,size_t emit,size_t incoming){
 for(size_t i=0;i<n;++i){input_x[i]=bits(x[i]);input_z[i]=bits(z[i]);}
 for(size_t i=0;i<n+2;++i)y[i]=val(GUARD);
 errno=0;
 /* Volatile asm memory clobbers, no LTO, no fast-math or builtin math.
    nx_probe reads vl/vtype/vstart then frm, with no intervening call or FP. */
 __asm__ volatile("fsflags zero\n\tfsrm %0"::"r"(rm):"memory");
#if NX_ONLY
#if RA_ABI_GATE
 sentinel_probes[m](entries[m],x,z,y+1,incoming,snapshot,state,abi_state);
#else
 probes[m](entries[m],x,z,y+1,incoming,snapshot,state);
#endif
#else
 if(iface) arrays[m](n,x,BINARY?z:0,y+1);
 else probes[m](entries[m],x,z,y+1,incoming,snapshot,state);
#endif
 unsigned after,flags;
 __asm__ volatile("frrm %0\n\tfrflags %1":"=r"(after),"=r"(flags)::"memory");
 int err=errno;
 __asm__ volatile("fsrmi 0":::"memory");
 if(after!=rm
    ||(!iface&&state[3]!=rm)
    ||bits(y[0])!=GUARD||bits(y[n+1])!=GUARD){
  ++errors;printf_("RA_ERROR kind=state iface=%u m=%u rm=%u id=%u after=%u probe=%llu\n",iface,1u<<m,rm,(unsigned)id,after,(unsigned long long)state[3]);
 }
#if RA_ABI_GATE && NX_ONLY
 abi_verify(m,kind,id);
#endif
 /* One line per original call; encode all n lanes, including padding, while
    emit counts only genuine samples. The mask_mode column stays 0: these cells
    are unmasked Nx entries only. */
 /* The LMUL field carries the real LMUL value (1/2/4/8) so the analyzer and the
    cell bookkeeping share one identity instead of a 1-based lane index. */
 printf_("RA_GROUP %u %u %u %u %c %u %u %u %u %u %d ",iface,1u<<m,rm,0u,kind,(unsigned)id,(unsigned)n,(unsigned)emit,(unsigned)incoming,after,err);
 printf_("%u ",flags);
 for(size_t i=0;i<n;++i){hex(input_x[i]);if(BINARY)hex(input_z[i]);hex(bits(y[i+1]));}
 put('\n');++groups;
 /* The observer's lane accounting covers gate lanes only: semantic groups
    emit their own evidence rows, not gate lanes, so adding their `emit` here
    would break the coverage identity. Keep RA_COMPLETE's second counter equal
    to the number of gate rows written to lanes.csv. */
 if(kind=='C')lanes+=emit;
}
#if RA_ABI_GATE && SINGLE
/* Directed hard gate: RNE only, full entering VL, pre-set errno=89 and sticky
   NV|DZ.  The function must preserve both and raise exactly the flags the
   verifier derives from each named/mixed input (and from the MPFR truth for
   the overflow/underflow classes).  Every record carries the observed flags,
   errno and both the input and output bits so the Python verifier can confirm
   the values and the effective running version. */
typedef struct{const char *tag;bits_t bits;}directed_named_t;
/* The tag names only identify the input; the expected fflags come from the
   MPFR truth class (_cell_required_flags), never from the tag spelling.  The
   0x42b17217/0x42b17218 pair straddles the overflow threshold: the former must
   still be finite NX and the latter OF|NX, both decided by the verifier.  The
   0xc2aeac4f/0xc2aeac50 pair straddles the smallest-normal output boundary
   (0x00800026 vs 0x007fffe6), and 0xc2cff1b4/0xc2cff1b5 straddles the final
   underflow step to zero (0x00000001 vs 0x00000000). */
static const directed_named_t directed_named[]={
 {"pos_zero",UINT32_C(0x00000000)},{"neg_zero",UINT32_C(0x80000000)},
 {"pos_inf",UINT32_C(0x7f800000)},{"neg_inf",UINT32_C(0xff800000)},
 {"qnan",UINT32_C(0x7fc00000)},{"qnan_payload",UINT32_C(0x7fc00123)},{"neg_qnan",UINT32_C(0xffc00001)},
 {"snan",UINT32_C(0x7f800001)},{"snan_payload",UINT32_C(0x7f801234)},{"neg_snan",UINT32_C(0xff800123)},
 {"one",UINT32_C(0x3f800000)},{"neg_one",UINT32_C(0xbf800000)},
 {"min_subnormal",UINT32_C(0x00000001)},{"neg_min_subnormal",UINT32_C(0x80000001)},
 {"max_subnormal",UINT32_C(0x007fffff)},{"min_normal",UINT32_C(0x00800000)},
 {"normal_two",UINT32_C(0x40000000)},{"neg_normal_two",UINT32_C(0xc0000000)},
 {"exp_below_overflow",UINT32_C(0x42b17217)},{"exp_at_overflow",UINT32_C(0x42b17218)},{"exp_of_max",UINT32_C(0x7f7fffff)},
 {"exp_uf_low",UINT32_C(0xc2cff1b4)},{"exp_uf_high",UINT32_C(0xc2d00000)},
 {"exp_min_normal_hi",UINT32_C(0xc2aeac4f)},{"exp_min_normal_lo",UINT32_C(0xc2aeac50)},
 {"exp_uf_zero",UINT32_C(0xc2cff1b5)},
 {"exp_b0_region",UINT32_C(0x42b00000)},{"exp_neg_b0_region",UINT32_C(0xc2b00000)}};
#define DIRECTED_NAMED_COUNT (sizeof directed_named/sizeof *directed_named)
static void directed_call(unsigned m,size_t n,const bits_t *xs,unsigned id,const char *tag){
 for(size_t i=0;i<n;++i){x[i]=val(xs[i]);z[i]=val(0);}
 for(size_t i=0;i<n+2;++i)y[i]=val(GUARD);
 unsigned preset=24u,rm=0u;
 errno=89;
 __asm__ volatile("fsflags %0\n\tfsrm %1"::"r"(preset),"r"(rm):"memory");
 sentinel_probes[m](entries[m],x,z,y+1,n,snapshot,state,abi_state);
 unsigned after,flags;int err=errno;
 __asm__ volatile("frrm %0\n\tfrflags %1":"=r"(after),"=r"(flags)::"memory");
 __asm__ volatile("fsrmi 0":::"memory");
 if(after!=rm||state[3]!=rm||err!=89||(flags&24u)!=24u||bits(y[0])!=GUARD||bits(y[n+1])!=GUARD){
  ++errors;printf_("RA_ERROR kind=directed-state tag=%s m=%u id=%u after=%u probe=%llu errno=%d flags=%u\n",tag,1u<<m,id,after,(unsigned long long)state[3],err,flags);
 }
 abi_verify(m,'D',(size_t)id);
 printf_("RA_DIRECTED %s %u %u %u %u %u %u %u ",tag,1u<<m,id,(unsigned)n,(unsigned)n,flags,(unsigned)err,preset);
 for(size_t i=0;i<n;++i){hex(xs[i]);hex(bits(y[i+1]));}
 put('\n');
}
#endif
static size_t array_length(size_t p,size_t li){
#if KIND == 1
 (void)li;return SAMPLE_COUNT-p<257?SAMPLE_COUNT-p:257;
#elif BINARY
 /* Keep the split at the first sampled index in the second stratum. */
 const size_t split=(115422UL*SAMPLE_COUNT+ORACLE_COUNT-1)/ORACLE_COUNT;
 (void)li;size_t n=SAMPLE_COUNT-p<257?SAMPLE_COUNT-p:257;
 if(p<split && p+n>split)n=split-p;
 return n;
#else
 static const unsigned lengths[]={1,2,3,4,5,7,8,9,15,16,17,31,65,129,257};
 size_t n=lengths[li%15];return n>SAMPLE_COUNT-p?SAMPLE_COUNT-p:n;
#endif
}
int main(void){
 uintptr_t tp,base=(uintptr_t)__tls_base,anchor=(uintptr_t)&scalar_vec_tls_anchor;
 __asm__ volatile("mv %0,tp":"=r"(tp));
 uintptr_t errno_addr=(uintptr_t)&errno;
 if(tp!=base || anchor!=base || scalar_vec_tls_anchor!=1 || errno_addr!=base+(uintptr_t)ERRNO_TLS_OFFSET){
  printf_("RA_ERROR kind=tls tp=%llu base=%llu anchor=%llu errno=%llu expected=%llu\n",(unsigned long long)tp,(unsigned long long)base,(unsigned long long)anchor,(unsigned long long)errno_addr,(unsigned long long)(base+(uintptr_t)ERRNO_TLS_OFFSET));return 1;
 }
 printf_("RA_TLS %s %llu %llu %llu %u %llu %llu\n",FN_TEXT,(unsigned long long)tp,(unsigned long long)base,(unsigned long long)anchor,(unsigned)scalar_vec_tls_anchor,(unsigned long long)(errno_addr-base),(unsigned long long)ERRNO_TLS_OFFSET);
 size_t vlenb;__asm__ volatile("csrr %0,vlenb":"=r"(vlenb));
 if(vlenb<16 || (vlenb&(vlenb-1)) || vlenb>MAX_VLENB || 2*vlenb/sizeof(real_t)>MAX_LANES){printf_("RA_ERROR kind=vlen\n");return 1;}
 printf_("RA_CONFIG %s %u %u %u %u\n",FN_TEXT,(unsigned)vlenb,(unsigned)SAMPLE_COUNT,(unsigned)(sizeof semantic/sizeof *semantic),ORACLE_LIMIT);
 for(unsigned iface=0;iface<(NX_ONLY?1:2);++iface)for(unsigned m=0;m<4u;++m){
  if(!((LMUL_BITS>>m)&1u))continue;
  size_t full=(1u<<m)*vlenb/sizeof(real_t);
  for(unsigned rm=0;rm<FRM_COUNT;++rm){
   size_t li=0;
   for(size_t p=0;p<SAMPLE_COUNT;){
    size_t n=iface?array_length(p,li):full,emit=n;
    if(emit>SAMPLE_COUNT-p)emit=SAMPLE_COUNT-p;
    for(size_t i=0;i<n;++i){
     size_t j=p+i;
     if(j>=SAMPLE_COUNT)j=SAMPLE_COUNT-1;
     j=j*ORACLE_COUNT/SAMPLE_COUNT;
     x[i]=val(ORACLE_X[j]);
#if BINARY
     z[i]=val(ORACLE_Z[j]);
#else
     z[i]=val(0);
#endif
    }
    size_t incoming=iface?0:CANONICAL_VL?full:li%4==0?0:li%4==1?1:li%4==2?full-1:full;
    call(iface,m,rm,'C',p,n,emit,incoming);p+=emit;++li;
   }
   /* Nx uses the historic broadcast/rotation and all incoming VL values.
      Array uses isolated and one mixed call, not in-place or tail tests. */
   size_t ns=sizeof semantic/sizeof *semantic;
   if(!iface){
    /* SEMANTIC_MIXED/SEMANTIC_IVS keep the historical 2x4 grid by default; the
       cell collector sets 1x4 so one input is broadcast over every lane and the
       call's aggregated fflags are attributable to that single input. */
    for(unsigned mixed=0;mixed<SEMANTIC_MIXED;++mixed)for(size_t s=0;s<ns;++s)for(unsigned iv=0;iv<4;++iv){
     if(iv>=SEMANTIC_IVS)continue;
     for(size_t i=0;i<full;++i){size_t j=mixed?(s+i)%ns:s;x[i]=val(semantic[j][0]);z[i]=val(semantic[j][1]);}
     size_t incoming=iv==0?0:iv==1?1:iv==2?full-1:full;
     call(0,m,rm,'S',((size_t)mixed*ns+s)*4+iv,full,full,incoming);
    }
   }else{
    for(size_t s=0;s<ns;++s){x[0]=val(semantic[s][0]);z[0]=val(semantic[s][1]);call(1,m,rm,'S',s,1,1,0);}
    for(size_t s=0;s<ns;++s){x[s]=val(semantic[s][0]);z[s]=val(semantic[s][1]);}call(1,m,rm,'S',ns,ns,ns,0);
   }
  }
 }
#if RA_ABI_GATE && SINGLE
 /* Directed contract set: broadcast every named input over the full VL (capped
    at CAP lanes for very large VLEN), then tile the named values into mixed
    calls; only RNE and the same full entering VL. */
 for(unsigned m=0;m<4u;++m){
  if(!((LMUL_BITS>>m)&1u))continue;
  size_t full=(1u<<m)*vlenb/sizeof(real_t);
  size_t n=full<CAP?full:CAP;
  bits_t row[CAP];
  unsigned id=0;
  for(size_t k=0;k<DIRECTED_NAMED_COUNT;++k){
   for(size_t i=0;i<n;++i)row[i]=directed_named[k].bits;
   directed_call(m,n,row,id++,directed_named[k].tag);
  }
  for(size_t i=0;i<n;++i)row[i]=directed_named[i%DIRECTED_NAMED_COUNT].bits;
  directed_call(m,n,row,id++,"mixed_named");
  for(size_t i=0;i<n;++i)row[i]=directed_named[(DIRECTED_NAMED_COUNT-1u-(i%DIRECTED_NAMED_COUNT))].bits;
  directed_call(m,n,row,id++,"mixed_named_reverse");
 }
#endif
 printf_("RA_COMPLETE %s %llu %llu %u\n",FN_TEXT,(unsigned long long)groups,(unsigned long long)lanes,errors);
 return errors?1:0;
}
