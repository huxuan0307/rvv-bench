/* Direct-entry bit capture for rounding observation or sampled RNE accuracy.
   Keep the call shapes and semantic probes; this is not a full ABI test.

   sinf G2 cell collection (SINF_CELLS=1) extends the original one-shape driver
   to 16 cells = {variable Nx, fixed N} x LMUL 1/2/4/8 x {unmasked, masked}:
     * unmasked variable cells use the Nx probe (v8 argument/return);
     * masked variable cells use the probe that builds v0 with `vlm.v` from a
       packed bit array (never a hand-rolled vboolN_t);
     * fixed cells go through collector-side C wrappers that do
       load -> `_ZGV{m}N{4m}v_sinf`/`_ZGV{m}M{4m}v_sinf` -> store, so the
       library gains no new `sinfvec_m*` API.
   Masked cells additionally capture an alternating mask (active lanes must
   match the all-active outputs lane for lane) and an all-zero mask whose
   inactive inputs are sNaN (inactive lanes must not raise exceptions). */
#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#include "rounding_case.h"
/* Nx-only runs (migrated four functions) have no array entry points. */
#ifndef NX_ONLY
#define NX_ONLY 0
#endif
/* LMULS=1 keeps single-LMUL captures (sinf Phase1 is Nx m1 only).
   CANONICAL_VL=1 always enters with the full VL so every emitted numeric lane
   is active; the default keeps the historical rotating entering-vl states. */
#ifndef LMULS
#define LMULS 2
#endif
/* LMUL_BITS selects the LMUL cells of a non-sinf run: bit m enables LMUL 1<<m.
   The default keeps the historical m1+m2 captures; the f32 cell collector emits
   it from --lmuls so one sample count can be spread over 1/2/4/8. */
#ifndef LMUL_BITS
#define LMUL_BITS 3u
#endif
#ifndef CANONICAL_VL
#define CANONICAL_VL 0
#endif
/* sinf 16-cell driver: enabled by the case header produced for --functions sinf. */
#ifndef SINF_CELLS
#define SINF_CELLS 0
#endif
#ifndef CELL_BITS
#define CELL_BITS 1u
#endif
#ifndef SEMANTIC_MIXED
#define SEMANTIC_MIXED 2
#endif
#ifndef SEMANTIC_IVS
#define SEMANTIC_IVS 4
#endif
/* Mask-only passes (alternating / all_zero) are exception and lane-mapping
   evidence, not numeric gate lanes: they run over at most this many corpus
   samples so a standard-scale corpus stays affordable. Under that count the
   pass is byte-identical to the full-corpus loop. */
#ifndef MASK_SAMPLES
#define MASK_SAMPLES 16
#endif
extern int printf_(const char *, ...);
extern void _putc(char);
#if SINGLE
typedef float real_t;
typedef uint32_t bits_t;
#define GUARD UINT32_C(0x5aa55aa5)
/* Inactive-lane input for masked captures: signaling NaN. It must never be
   processed; if it is, the invalid flag shows up in the recorded flags. */
#define INACTIVE_DANGER UINT32_C(0x7f800001)
#else
typedef double real_t;
typedef uint64_t bits_t;
#define GUARD UINT64_C(0x5aa55aa55aa55aa5)
#define INACTIVE_DANGER UINT64_C(0x7ff0000000000001)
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
#if SINF_CELLS && SINGLE
/* Fixed-width (_ZGV{m}N{4m}v_sinf / 4m lanes) entry points and their collector
   side C wrappers: load the architectural 4*LMUL lanes, call the fixed ABI
   entry, store back. No `sinfvec_m*` array API is added to the library. */
extern void NX3(void), NX4(void);
extern void NM1(void), NM2(void), NM3(void), NM4(void);
#include <riscv_vector.h>
/* Fixed-width entries: 4*LMUL lanes, architecture ABI prototype. */
#define FIXED_PROTO(LM,TF,B,SYM_N,SYM_M) \
extern vfloat##TF##_t SYM_N(vfloat##TF##_t); \
extern vfloat##TF##_t SYM_M(vbool##B##_t,vfloat##TF##_t);
FIXED_PROTO(m1,32m1,32,FX1,FM1)
FIXED_PROTO(m2,32m2,16,FX2,FM2)
FIXED_PROTO(m4,32m4,8,FX3,FM3)
FIXED_PROTO(m8,32m8,4,FX4,FM4)
#endif
typedef void (*entry_t)(void);
typedef void (*probe_t)(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
#if SINF_CELLS && SINGLE
typedef void (*mask_probe_t)(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*,const unsigned char*);
typedef void (*fixed_u_t)(const real_t*,real_t*);
typedef void (*fixed_m_t)(const unsigned char*,const real_t*,real_t*);
#if LMULS >= 4
extern void nx_probe_f32m1(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
extern void nx_probe_f32m2(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
extern void nx_probe_f32m4(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
extern void nx_probe_f32m8(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
extern void nx_mask_probe_f32m1(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*,const unsigned char*);
extern void nx_mask_probe_f32m2(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*,const unsigned char*);
extern void nx_mask_probe_f32m4(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*,const unsigned char*);
extern void nx_mask_probe_f32m8(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*,const unsigned char*);
static const probe_t probes[]={nx_probe_f32m1,nx_probe_f32m2,nx_probe_f32m4,nx_probe_f32m8};
static const mask_probe_t mask_probes[]={nx_mask_probe_f32m1,nx_mask_probe_f32m2,nx_mask_probe_f32m4,nx_mask_probe_f32m8};
#else
extern void nx_probe_f32m1(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
extern void nx_probe_f32m2(entry_t,const real_t*,const real_t*,real_t*,size_t,unsigned char*,uint64_t*);
static const probe_t probes[]={nx_probe_f32m1,nx_probe_f32m2};
static const mask_probe_t mask_probes[]={0,0};
#endif
static const entry_t entries[]={NX1,NX2,NX3,NX4};
static const entry_t mask_entries[]={NM1,NM2,NM3,NM4};
/* Fixed ABI wrappers: exactly 4*LMUL lanes per call (VLEN=128 ABI baseline).
   The predicate reaches the masked fixed entry through `vlm.v` from the same
   packed bit array the observer builds, so target and observer share one mask
   encoding and no vboolN_t is assembled by hand. */
#define FIXED_WRAP(LM,TF,B,SYM_N,SYM_M,VL) \
static void fx_u_##LM(const real_t*px,real_t*py){ \
 vfloat##TF##_t v=__riscv_vle32_v_f32##LM(px,VL);v=SYM_N(v);__riscv_vse32_v_f32##LM(py,v,VL);} \
static void fx_m_##LM(const unsigned char*mz,const real_t*px,real_t*py){ \
 vbool##B##_t b=__riscv_vlm_v_b##B(mz,VL);vfloat##TF##_t v=__riscv_vle32_v_f32##LM(px,VL);v=SYM_M(b,v);__riscv_vse32_v_f32##LM(py,v,VL);}
FIXED_WRAP(m1,32m1,32,FX1,FM1,4)
FIXED_WRAP(m2,32m2,16,FX2,FM2,8)
FIXED_WRAP(m4,32m4,8,FX3,FM3,16)
FIXED_WRAP(m8,32m8,4,FX4,FM4,32)
static const fixed_u_t fixed_u[]={fx_u_m1,fx_u_m2,fx_u_m4,fx_u_m8};
static const fixed_m_t fixed_m[]={fx_m_m1,fx_m_m2,fx_m_m4,fx_m_m8};
#else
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
#endif
#if !NX_ONLY
static const array_t arrays[]={ARRAY1,ARRAY2};
#endif
static real_t x[CAP],z[CAP],y[CAP+2];
static bits_t input_x[CAP],input_z[CAP];
static unsigned char snapshot[15*MAX_VLENB];
static uint64_t state[4];
#if SINF_CELLS
/* Packed predicate for `vlm.v`: bit i of byte i/8, LSB first. The buffer is
   sized for any VLEN up to 2048 and only the low VLMAX bits are meaningful. */
static unsigned char mask_buf[MAX_VLENB];
#endif
static real_t val(bits_t b){real_t r;__builtin_memcpy(&r,&b,sizeof r);return r;}
static bits_t bits(real_t r){bits_t b;__builtin_memcpy(&b,&r,sizeof b);return b;}
/* Fixed-width hex written directly to serial: no per-lane printf formatting. */
static void hex(bits_t b){static const char d[]="0123456789abcdef";for(int i=(int)(2*sizeof b)-1;i>=0;--i)_putc(d[(b>>(i*4))&15]);}
static void put(char c){_putc(c);}
static unsigned errors;
static uint64_t groups,lanes;
#if SINF_CELLS
/* Lane count of one call for a cell: variable entries take the LMUL-wide VL,
   fixed entries always process the architectural 4*LMUL lanes (VLEN=128 ABI
   baseline, independent of the measured VLEN). */
static size_t cell_lanes(unsigned iface,unsigned m,size_t vlenb){
 /* m is the 0..3 LMUL index: LMUL = 1<<m, fixed lanes = 4*LMUL. */
 if(iface)return 4u*(1u<<m);
 return (1u<<m)*vlenb/sizeof(real_t);
}
static int lane_active(unsigned kmode,size_t i,size_t emit){
 if(kmode==0)return 1;
 if(kmode==1)return i<emit;
 if(kmode==2)return i<emit && (i&1u)==0;
 return 0;
}
static void build_mask(unsigned kmode,size_t n,size_t emit){
 for(size_t b=0;b<16;++b)mask_buf[b]=0;
 for(size_t i=0;i<n;++i)if(lane_active(kmode,i,emit))mask_buf[i>>3]|=(unsigned char)(1u<<(i&7u));
}
#endif
static void call(unsigned iface,unsigned m,unsigned kmode,unsigned rm,char kind,size_t id,size_t n,size_t emit,size_t incoming){
 for(size_t i=0;i<n;++i){input_x[i]=bits(x[i]);input_z[i]=bits(z[i]);}
 for(size_t i=0;i<n+2;++i)y[i]=val(GUARD);
 errno=0;
 /* Volatile asm memory clobbers, no LTO, no fast-math or builtin math.
    nx_probe reads vl/vtype/vstart then frm, with no intervening call or FP. */
 __asm__ volatile("fsflags zero\n\tfsrm %0"::"r"(rm):"memory");
#if SINF_CELLS && SINGLE
 build_mask(kmode,n,emit);
 if(iface){
  if(kmode==0)fixed_u[m](x,y+1);else fixed_m[m](mask_buf,x,y+1);
 }else if(kmode==0){
  probes[m](entries[m],x,z,y+1,incoming,snapshot,state);
 }else{
  mask_probes[m](mask_entries[m],x,z,y+1,incoming,snapshot,state,mask_buf);
 }
#else
#if NX_ONLY
 probes[m](entries[m],x,z,y+1,incoming,snapshot,state);
#else
 if(iface) arrays[m](n,x,BINARY?z:0,y+1);
 else probes[m](entries[m],x,z,y+1,incoming,snapshot,state);
#endif
#endif
 unsigned after,flags;
 __asm__ volatile("frrm %0\n\tfrflags %1":"=r"(after),"=r"(flags)::"memory");
 int err=errno;
 __asm__ volatile("fsrmi 0":::"memory");
 if(after!=rm
#if SINF_CELLS
    ||(!iface&&state[3]!=rm)
#else
    ||(!iface&&state[3]!=rm)
#endif
    ||bits(y[0])!=GUARD||bits(y[n+1])!=GUARD){
  ++errors;printf_("RA_ERROR kind=state iface=%u m=%u rm=%u id=%u after=%u probe=%llu\n",iface,1u<<m,rm,(unsigned)id,after,(unsigned long long)state[3]);
 }
 /* One line per original call; encode all n lanes, including padding, while
    emit counts only genuine samples. mask_mode is the pass the call belongs
    to (0=unmasked, 1=all_active, 2=alternating, 3=all_zero). */
 /* The LMUL field carries the real LMUL value (1/2/4/8) so the analyzer and the
    cell bookkeeping share one identity instead of a 1-based lane index. */
 printf_("RA_GROUP %u %u %u %u %c %u %u %u %u %u %d ",iface,1u<<m,rm,(unsigned)kmode,kind,(unsigned)id,(unsigned)n,(unsigned)emit,(unsigned)incoming,after,err);
 printf_("%u ",flags);
 for(size_t i=0;i<n;++i){hex(input_x[i]);if(BINARY)hex(input_z[i]);hex(bits(y[i+1]));}
 put('\n');++groups;
 /* The observer's lane accounting covers gate lanes only: semantic and
    mask-only groups emit their own evidence rows, not gate lanes, so adding
    their `emit` here would break the coverage identity. Keep RA_COMPLETE's
    second counter equal to the number of gate rows written to lanes.csv. */
 if(kind=='C')lanes+=emit;
}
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
#if SINF_CELLS && SINGLE
/* One pass (kmode) of one cell at one frm: numeric/mask lanes then the ±0
   semantic probes (only for the unmasked/all-active pass; the alternating and
   all-zero passes are the mask evidence themselves). */
static void cell_pass(unsigned iface,unsigned m,unsigned kmode,unsigned rm,size_t full){
 size_t li=0;
 size_t limit=SAMPLE_COUNT;
 if(kmode>1&&MASK_SAMPLES<SAMPLE_COUNT)limit=(size_t)MASK_SAMPLES;
 for(size_t p=0;p<limit;){
  /* Variable cells enter with exactly the remaining active lanes (any vl in
     1..VLMAX is a legal VLA call), fixed cells always enter with 4*LMUL lanes
     because that is the architectural fixed width. Padding fixed lanes beyond
     `emit` are inactive for masked passes and never judged. */
  size_t width=iface?4u*(1u<<m):full;
  size_t emit=width>SAMPLE_COUNT-p?SAMPLE_COUNT-p:width;
  size_t n=iface?width:emit;
  for(size_t i=0;i<n;++i){
   size_t j=p+i;if(j>=SAMPLE_COUNT)j=SAMPLE_COUNT-1;
   j=j*ORACLE_COUNT/SAMPLE_COUNT;
   int active=kmode==0?1:kmode==1?(i<emit):kmode==2?(i<emit&&(i&1u)==0):0;
   if(kmode==3||!active){x[i]=val(INACTIVE_DANGER);z[i]=val(0);}
   else{x[i]=val(ORACLE_X[j]);
#if BINARY
    z[i]=val(ORACLE_Z[j]);
#else
    z[i]=val(0);
#endif
   }
  }
  /* The cell call width is exactly `n` active lanes; record that vl so the
     probe stores only the lanes that were part of the call. */
  size_t incoming=iface?0:n;
  call(iface,m,kmode,rm,(kmode<=1)?'C':'M',p,n,emit,incoming);
  p+=emit;++li;
 }
 if(kmode>1)return;
 size_t ns=sizeof semantic/sizeof *semantic;
 for(unsigned mix=0;mix<SEMANTIC_MIXED;++mix)for(size_t s=0;s<ns;++s)for(unsigned iv=0;iv<SEMANTIC_IVS;++iv){
  for(size_t i=0;i<full;++i){
   size_t j=mix?(s+i)%ns:s;x[i]=val(semantic[j][0]);z[i]=val(semantic[j][1]);
  }
  size_t incoming=iface?0:(iv==0?0:iv==1?1:iv==2?full-1:full);
  call(iface,m,kmode,rm,'S',((size_t)mix*ns+s)*SEMANTIC_IVS+iv,full,full,incoming);
 }
}
#endif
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
#if SINF_CELLS
 /* 16-cell loop: iface -> lmul -> pass kind -> frm. Every enabled pass emits
    exactly one frm block; the observer mirrors this order. */
 for(unsigned iface=0;iface<(NX_ONLY?1:2);++iface)for(unsigned m=0;m<LMULS;++m)for(unsigned kmode=0;kmode<4;++kmode){
  if(!((CELL_BITS>>(((iface*4u)+m)*4u+kmode))&1u))continue;
  size_t full=cell_lanes(iface,m,vlenb);
  for(unsigned rm=0;rm<FRM_COUNT;++rm)cell_pass(iface,m,kmode,rm,full);
 }
#else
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
    call(iface,m,0,rm,'C',p,n,emit,incoming);p+=emit;++li;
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
     call(0,m,0,rm,'S',((size_t)mixed*ns+s)*4+iv,full,full,incoming);
    }
   }else{
    for(size_t s=0;s<ns;++s){x[0]=val(semantic[s][0]);z[0]=val(semantic[s][1]);call(1,m,0,rm,'S',s,1,1,0);}
    for(size_t s=0;s<ns;++s){x[s]=val(semantic[s][0]);z[s]=val(semantic[s][1]);}call(1,m,0,rm,'S',ns,ns,ns,0);
   }
  }
 }
#endif
 printf_("RA_COMPLETE %s %llu %llu %u\n",FN_TEXT,(unsigned long long)groups,(unsigned long long)lanes,errors);
 return errors?1:0;
}
