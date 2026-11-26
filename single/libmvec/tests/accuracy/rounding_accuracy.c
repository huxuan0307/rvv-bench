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
static void call(unsigned iface,unsigned m,unsigned rm,char kind,size_t id,size_t n,size_t emit,size_t incoming){
 for(size_t i=0;i<n;++i){input_x[i]=bits(x[i]);input_z[i]=bits(z[i]);}
 for(size_t i=0;i<n+2;++i)y[i]=val(GUARD);
 errno=0;
 /* Volatile asm memory clobbers, no LTO, no fast-math or builtin math.
    nx_probe reads vl/vtype/vstart then frm, with no intervening call or FP. */
 __asm__ volatile("fsflags zero\n\tfsrm %0"::"r"(rm):"memory");
#if NX_ONLY
 probes[m](entries[m],x,z,y+1,incoming,snapshot,state);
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
 printf_("RA_COMPLETE %s %llu %llu %u\n",FN_TEXT,(unsigned long long)groups,(unsigned long long)lanes,errors);
 return errors?1:0;
}
