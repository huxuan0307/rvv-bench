/* SPDX-License-Identifier: BSD-3-Clause */
/* Copyright (C) 2008-2026 Advanced Micro Devices, Inc. */
/* Derived from aocl-libm-ose (amd/aocl-libm-ose) @155b5ab00879dd0d4fcf89aa602415ced5546218: src/optimized/vec/vrs4_cosf.c, src/optimized/vec/vrs8_cosf.c, src/optimized/cosf.c, src/optimized/remainder_piby2_f.h, src/alm_special.c */
/* Full license text: see ../LICENSES.md */

/* amd_aocl cosf: provenance, algorithm notes and the constant-table declarations.

   Algorithm source
   ----------------
   aocl-libm-ose commit 155b5ab00879dd0d4fcf89aa602415ced5546218
     src/optimized/vec/vrs4_cosf.c   (4-lane C path, MAX ULP = 1)
     src/optimized/vec/vrs8_cosf.c   (8-lane C path, MAX ULP = 1)
   The 16-lane AVX-512 file (src/optimized/vec/avx512/vrs16_cosf.c) is NOT
   used: its stated bound is MAX ULP = 4.

   Both selected files carry the same algorithm, identical constants and the
   same argument split, so the same RVV kernel shape serves all four LMUL
   cells (each cell is its own translation unit, see ../cosf/):

     1. Argument reduction.  With  |x| = N*pi + f,  -pi/2 <= f <= pi/2,
          cos(x) = sin(x + pi/2) = (-1)^N * sin(f)
        and the source computes, on dinput = |x|,
          dn = (dinput + pi/2) * (1/pi) + 1.5*2^23     (round-to-integer)
          n  = bits(dn)                                (parity in bit 0)
          dn = dn - 1.5*2^23 - 0.5
          frac = dinput - dn*(pi_head + pi_tail1 + pi_tail2)
        i.e. dn = N - 1/2 and frac = |x| + pi/2 - N*pi.
     2. Polynomial.  sin(frac) = frac*(C0 + C1*f^2 + C2*f^4 + C3*f^6 + C4*f^8)
        evaluated with POLY_EVAL_ODD_9 (Estrin, two fused groups).
     3. Sign.  result ^= (n << 31)  -- an exact sign flip for odd N.
     4. Cold lanes.  AOCL bounds the f32 reduction at
        |x| <= COSF_ARG_MAX = 5000000 and sends every lane above it to the
        scalar optimized cosf (vrs4: call_v4_f32; vrs8: per-lane loop).  This
        port keeps that split: if any lane of the register is cold the whole
        register is stored, the cold lanes are recomputed by the self-contained
        scalar port inlined in each cell, and the register is reloaded.  Inf and
        NaN are above the bound, so they take the same road.

   Fixed-width -> VLA mapping
   --------------------------
   * __m128/__m256 lane-wise arithmetic becomes one RVV operation per step; the
     lane count is vsetvlmax of the cell (VLEN/32*LMUL), so the four cells are
     separate translation units with separate symbols.
   * `as_v4/v8_u32_f32(x)` -> vreinterpret_v_f32m*_u32m*; `ux & 0x7fffffff` ->
     vand_vx; `n << 31` -> vsll_vx; `bits(poly) ^ odd` -> vxor_vv.
   * The source relies on the compiler contracting `a + b*c` into FMA (the
     AVX2/FMA3 builds of these files do); every contracted step is written as
     an explicit vfmacc so the single rounding is not a compiler option.  The
     reductions in the fast path depend on it: dn*pi_head and dinput cancel
     almost completely, and only a fused multiply-add keeps the reduced
     argument at full precision.
   * `cond = (ux & MASK_32) > ARG_MAX` -> vmsgtu_vx + vcpop_m, an unsigned
     compare so that Inf/NaN (huge |bits|) are included, exactly as the source
     does.
   * No x86 intrinsic, type or header is used anywhere in this port.

   Cold-lane scalar port
   ---------------------
   aocl-libm-ose commit 155b5ab00879dd0d4fcf89aa602415ced5546218
     src/optimized/cosf.c              (scalar optimized cosf: double
                                        Cody-Waite reduction below 2^22,
                                        Payne-Hanek above, minimax sin/cos)
     src/optimized/remainder_piby2_f.h (Payne-Hanek reduction mod pi/2)
     src/alm_special.c                 (_sinf_cosf_special value semantics for
                                        Inf and NaN)
   The vector kernels reduce with f32 FMA against a three-term pi split, which
   is only accurate while |x| <= COSF_ARG_MAX = 5000000 (bits 0x4A989680).
   Every lane above that bound is handed to the scalar optimized cosf; vrs4
   does it with call_v4_f32(cosf, ...) and vrs8 with an explicit 8-lane loop.
   Each cell carries that scalar fallback as a self-contained port: the same
   reduction, the same polynomials and the same special-value semantics, with
   no scalar libm call (the library links the kernels alone).

   Faithfulness notes for the scalar port:
   * Arithmetic is kept in the source order; _AMD_FMA / _LIBM_POLY_FMA become
     __builtin_fma so the single-rounding steps stay single-rounded.
   * The source's `_cosf_special` maps Inf to INDEFBITPATT_SP32 = 0xffc00000
     (a negative quiet NaN) after raising INVALID, and quiets an sNaN input.
     The C-visible contract is reproduced here with (x - x) / (x - x), which
     yields the target canonical quiet NaN and raises INVALID exactly for the
     inputs where the C standard requires it (Inf: yes, sNaN: yes, qNaN: no).
     The NaN payload/sign is therefore the target's canonical one, not AOCL's
     hard-coded 0xffc00000; NaN payload is not part of the ULP metric.
   * The source returns via a double -> float narrowing; kept as is.

   Constant tables (src/optimized/remainder_piby2_f.h of aocl-libm-ose):
   the Payne-Hanek 2/pi byte stream and the two pi/2 scaling tables.  They are
   defined in exactly one translation unit of pure data,
   ../common/amd_aocl/amd_aocl-cosf-tables.c, and declared here; the four cells
   each inline the scalar port that reads them through these declarations. */

#ifndef AMD_AOCL_H
#define AMD_AOCL_H

#include <stdint.h>

/* ---- src/optimized/remainder_piby2_f.h --------------------------------- */

/* 2/pi byte stream; a few extra trailing bytes keep a single 8-byte window
 * read valid for every float exponent. */
extern const uint8_t amd_aocl_cosf_two_by_pi_tail_P2F[40];

/* pi/2 * 2^(i-54), indexed by (xexp & 7); scales the leading fraction. */
extern const double amd_aocl_cosf_sph_P2F[8];

/* pi/2 * 2^(i-118), indexed by (xexp & 7); scales the leftover fraction word. */
extern const double amd_aocl_cosf_slp_P2F[8];

#endif /* AMD_AOCL_H */
