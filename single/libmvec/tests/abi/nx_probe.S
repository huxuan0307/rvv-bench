/* Scalar-ABI test callers for unmasked vector-PCS entry points.
   a0=entry, a1=x, a2=y, a3=out, a4=incoming_vl,
   a5=15*vlenb register snapshot, a6=state[vl,vtype,vstart,frm].
   Every v1-v7 and v24-v31 byte is checked by the C driver.

   NX_PROBE_SENTINEL adds the integer/LP64D callee-saved sentinels used by the
   expf cell hard gate: the same seven arguments plus a7=abi_state, which the C
   driver compares against the sentinel patterns.  s0 is the frame anchor (it
   must stay intact for any post-call evidence to be reachable); s1-s11,
   f8/f9/f18-f27 and the restored sp are the sentinels under test. */
.text
.macro NX_PROBE name, sew, lm, second
.globl \name
.type \name,@function
\name:
 addi sp,sp,-80
 sd ra,0(sp)
 sd s0,8(sp)
 sd s1,16(sp)
 sd s2,24(sp)
 sd s3,32(sp)
 sd s4,40(sp)
 sd s5,48(sp)
 sd s6,56(sp)
 mv s0,a0
 mv s1,a1
 mv s2,a2
 mv s3,a3
 mv s4,a4
 mv s5,a5
 mv s6,a6
 vsetvli t0,zero,e8,m1,tu,mu
 .irp r,1,2,3,4,5,6,7,24,25,26,27,28,29,30,31
 li t0,(\r * 7 + 3)
 vmv.v.x v\r,t0
 .endr
 vsetvli t0,zero,e\sew,m\lm,tu,mu
 vle\sew\().v v8,(s1)
 vle\sew\().v v\second,(s2)
 vsetvli zero,s4,e\sew,m\lm,tu,mu
 jalr ra,s0,0
 csrr t0,vl
 sd t0,0(s6)
 csrr t0,vtype
 sd t0,8(s6)
 csrr t0,vstart
 sd t0,16(s6)
 frrm t0
 sd t0,24(s6)
 vsetvli t0,zero,e\sew,m\lm,tu,mu
 vse\sew\().v v8,(s3)
 csrr t1,vlenb
 vsetvli t0,zero,e8,m1,tu,mu
 .irp r,1,2,3,4,5,6,7,24,25,26,27,28,29,30,31
 vse8.v v\r,(s5)
 add s5,s5,t1
 .endr
 ld ra,0(sp)
 ld s0,8(sp)
 ld s1,16(sp)
 ld s2,24(sp)
 ld s3,32(sp)
 ld s4,40(sp)
 ld s5,48(sp)
 ld s6,56(sp)
 addi sp,sp,80
 ret
.size \name,.-\name
.endm
NX_PROBE nx_probe_f64m1,64,1,9
NX_PROBE nx_probe_f64m2,64,2,10
NX_PROBE nx_probe_f32m1,32,1,9
NX_PROBE nx_probe_f32m2,32,2,10
NX_PROBE nx_probe_f32m4,32,4,12
NX_PROBE nx_probe_f32m8,32,8,16

/* Binary32 VLA-nomask hard gate: vector sentinels plus integer (s1-s11) and
   LP64D (f8,f9,f18-f27) callee-saved sentinels.  abi_state layout:
   [0..10]  observed s1-s11
   [11..22] observed f8,f9,f18-f27 (fsd words, NaN-boxed)
   [23]     0 when sp was restored to the caller value, 1 otherwise */
.macro NX_PROBE_SENTINEL name, sew, lm, second
.globl \name
.type \name,@function
\name:
 addi sp,sp,-272
 sd ra,0(sp)
 sd s0,8(sp)
 sd s1,16(sp)
 sd s2,24(sp)
 sd s3,32(sp)
 sd s4,40(sp)
 sd s5,48(sp)
 sd s6,56(sp)
 sd s7,64(sp)
 sd s8,72(sp)
 sd s9,80(sp)
 sd s10,88(sp)
 sd s11,96(sp)
 fsd f8,104(sp)
 fsd f9,112(sp)
 fsd f18,120(sp)
 fsd f19,128(sp)
 fsd f20,136(sp)
 fsd f21,144(sp)
 fsd f22,152(sp)
 fsd f23,160(sp)
 fsd f24,168(sp)
 fsd f25,176(sp)
 fsd f26,184(sp)
 fsd f27,192(sp)
 mv s0,sp
 sd s0,200(s0)
 sd a0,208(s0)
 sd a1,216(s0)
 sd a2,224(s0)
 sd a3,232(s0)
 sd a4,240(s0)
 sd a5,248(s0)
 sd a6,256(s0)
 sd a7,264(s0)
 .irp r,1,2,3,4,5,6,7,8,9,10,11
 li t0,(\r * 37 + 11)
 mv s\r,t0
 .endr
 .irp r,8,9,18,19,20,21,22,23,24,25,26,27
 li t0,(\r * 53 + 17)
 fmv.w.x f\r,t0
 .endr
 vsetvli t0,zero,e8,m1,tu,mu
 .irp r,1,2,3,4,5,6,7,24,25,26,27,28,29,30,31
 li t0,(\r * 7 + 3)
 vmv.v.x v\r,t0
 .endr
 ld a1,216(s0)
 ld a2,224(s0)
 vsetvli t0,zero,e\sew,m\lm,tu,mu
 vle\sew\().v v8,(a1)
 vle\sew\().v v\second,(a2)
 ld a4,240(s0)
 vsetvli zero,a4,e\sew,m\lm,tu,mu
 ld a0,208(s0)
 jalr ra,a0,0
 ld t1,256(s0)
 csrr t0,vl
 sd t0,0(t1)
 csrr t0,vtype
 sd t0,8(t1)
 csrr t0,vstart
 sd t0,16(t1)
 frrm t0
 sd t0,24(t1)
 ld t2,232(s0)
 vsetvli t0,zero,e\sew,m\lm,tu,mu
 vse\sew\().v v8,(t2)
 ld t3,248(s0)
 csrr t4,vlenb
 vsetvli t0,zero,e8,m1,tu,mu
 .irp r,1,2,3,4,5,6,7,24,25,26,27,28,29,30,31
 vse8.v v\r,(t3)
 add t3,t3,t4
 .endr
 ld t5,264(s0)
 sd s1,0(t5)
 sd s2,8(t5)
 sd s3,16(t5)
 sd s4,24(t5)
 sd s5,32(t5)
 sd s6,40(t5)
 sd s7,48(t5)
 sd s8,56(t5)
 sd s9,64(t5)
 sd s10,72(t5)
 sd s11,80(t5)
 fsd f8,88(t5)
 fsd f9,96(t5)
 fsd f18,104(t5)
 fsd f19,112(t5)
 fsd f20,120(t5)
 fsd f21,128(t5)
 fsd f22,136(t5)
 fsd f23,144(t5)
 fsd f24,152(t5)
 fsd f25,160(t5)
 fsd f26,168(t5)
 fsd f27,176(t5)
 ld t0,200(s0)
 sub t0,sp,t0
 snez t0,t0
 sd t0,184(t5)
 ld ra,0(s0)
 ld t0,16(s0)
 mv s1,t0
 ld t0,24(s0)
 mv s2,t0
 ld t0,32(s0)
 mv s3,t0
 ld t0,40(s0)
 mv s4,t0
 ld t0,48(s0)
 mv s5,t0
 ld t0,56(s0)
 mv s6,t0
 ld t0,64(s0)
 mv s7,t0
 ld t0,72(s0)
 mv s8,t0
 ld t0,80(s0)
 mv s9,t0
 ld t0,88(s0)
 mv s10,t0
 ld t0,96(s0)
 mv s11,t0
 fld f8,104(s0)
 fld f9,112(s0)
 fld f18,120(s0)
 fld f19,128(s0)
 fld f20,136(s0)
 fld f21,144(s0)
 fld f22,152(s0)
 fld f23,160(s0)
 fld f24,168(s0)
 fld f25,176(s0)
 fld f26,184(s0)
 fld f27,192(s0)
 ld t1,8(s0)
 addi t0,s0,272
 mv sp,t0
 mv s0,t1
 ret
.size \name,.-\name
.endm
NX_PROBE_SENTINEL nx_probe_f32m1_sentinel,32,1,9
NX_PROBE_SENTINEL nx_probe_f32m2_sentinel,32,2,10
NX_PROBE_SENTINEL nx_probe_f32m4_sentinel,32,4,12
NX_PROBE_SENTINEL nx_probe_f32m8_sentinel,32,8,16

.section .note.GNU-stack,"",@progbits
