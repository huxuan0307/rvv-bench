/* Paired exact-input probes for binary32 (SEW=32) unary libmvec families.
 *
 * Included once per float function translation unit (paired_<fn>.c).  The
 * binary64 template (paired_probe_impl.inc) and this file share the protocol
 * (paired_protocol.h) and the dependency-reset bridge (paired_bridge.h) but
 * differ in element width, mask grouping and the ABI grid: the frozen float
 * ABI registers m1/m2/m4 (and m8 latency), fixed/VLA, unmasked/masked, with
 * the predicate passed first and no vl (VT f (MASKVT, VT)).
 *
 * Required macros from the including TU:
 *   PAIRED_FN, PAIRED_FN_STR, PAIRED_DATA_HEADER, PAIRED_GROUP,
 *   PAIRED_TABLE, PAIRED_SEED_INIT, PAIRED_SEED0, PAIRED_SEED1,
 *   PAIRED_SEED_COUNT, PAIRED_SEED_FNV, PAIRED_PAIR_FNV
 *
 * Case indices follow PAIRED_CASE_DIMS in script/latency/build_latency.py:
 *   0..7  m1/m2 fixed|scalable x unmasked|masked
 *   8     m1_auto        (binary64 only; not emitted here)
 *   9..12 m4 fixed|scalable x unmasked|masked
 *   13..16 m8 fixed|scalable x unmasked|masked (latency only: the 4-stream
 *         throughput probe needs eight live m8 groups and spills; see
 *         latency/INTEGRATION.zh.md)
 */
#include <stdint.h>
#include "av_runtime.h"
#include <riscv_vector.h>

#include "paired_protocol.h"
#include "paired_bridge.h"
#include PAIRED_DATA_HEADER

#ifndef LAT_RVV_CC
#define LAT_RVV_CC __attribute__ ((riscv_vector_cc))
#endif

#if PAIRED_TRACE
#error "paired binary32 trace builds are not supported; use a timed build"
#endif

/* Fixed lane counts assume VLEN=128 (SEW=32); scalable cases derive theirs
 * from PAIRED_F32_SCAL_* which paired_main.c receives from the build script. */
#ifndef PAIRED_F32_SCAL_M1_LANES
#define PAIRED_F32_SCAL_M1_LANES 4
#endif
#ifndef PAIRED_F32_SCAL_M2_LANES
#define PAIRED_F32_SCAL_M2_LANES 8
#endif
#ifndef PAIRED_F32_SCAL_M4_LANES
#define PAIRED_F32_SCAL_M4_LANES 16
#endif
#ifndef PAIRED_F32_SCAL_M8_LANES
#define PAIRED_F32_SCAL_M8_LANES 32
#endif
#define PAIR_F32_FIX_M1 4u
#define PAIR_F32_FIX_M2 8u
#define PAIR_F32_FIX_M4 16u
#define PAIR_F32_FIX_M8 32u
#define PAIR_F32_MAX_LANES 32

/* ---- symbol mangling --------------------------------------------------- */
#ifndef PAIR_CAT
#define PAIR_CAT(a, b) a##b
#endif
#ifndef PAIR_CAT2
#define PAIR_CAT2(a, b) PAIR_CAT (a, b)
#endif
#define PAIR_F32_PROBE(tag)                                                   \
  PAIR_CAT2 (PAIR_CAT2 (probe_, PAIRED_FN), PAIR_CAT2 (_, tag))
#define PAIR_F32_SYM_1(tail) PAIR_CAT2 (_ZGV1, PAIR_CAT2 (tail, PAIRED_FN))
#define PAIR_F32_SYM_2(tail) PAIR_CAT2 (_ZGV2, PAIR_CAT2 (tail, PAIRED_FN))
#define PAIR_F32_SYM_4(tail) PAIR_CAT2 (_ZGV4, PAIR_CAT2 (tail, PAIRED_FN))
#define PAIR_F32_SYM_8(tail) PAIR_CAT2 (_ZGV8, PAIR_CAT2 (tail, PAIRED_FN))

/* The masked entries take the all-active predicate first and no vl. */
extern vfloat32m1_t PAIR_F32_SYM_1 (N4v_) (vfloat32m1_t) LAT_RVV_CC;
extern vfloat32m1_t PAIR_F32_SYM_1 (Nxv_) (vfloat32m1_t) LAT_RVV_CC;
extern vfloat32m1_t PAIR_F32_SYM_1 (M4v_) (vbool32_t, vfloat32m1_t) LAT_RVV_CC;
extern vfloat32m1_t PAIR_F32_SYM_1 (Mxv_) (vbool32_t, vfloat32m1_t) LAT_RVV_CC;
extern vfloat32m2_t PAIR_F32_SYM_2 (N8v_) (vfloat32m2_t) LAT_RVV_CC;
extern vfloat32m2_t PAIR_F32_SYM_2 (Nxv_) (vfloat32m2_t) LAT_RVV_CC;
extern vfloat32m2_t PAIR_F32_SYM_2 (M8v_) (vbool16_t, vfloat32m2_t) LAT_RVV_CC;
extern vfloat32m2_t PAIR_F32_SYM_2 (Mxv_) (vbool16_t, vfloat32m2_t) LAT_RVV_CC;
extern vfloat32m4_t PAIR_F32_SYM_4 (N16v_) (vfloat32m4_t) LAT_RVV_CC;
extern vfloat32m4_t PAIR_F32_SYM_4 (Nxv_) (vfloat32m4_t) LAT_RVV_CC;
extern vfloat32m4_t PAIR_F32_SYM_4 (M16v_) (vbool8_t, vfloat32m4_t) LAT_RVV_CC;
extern vfloat32m4_t PAIR_F32_SYM_4 (Mxv_) (vbool8_t, vfloat32m4_t) LAT_RVV_CC;
extern vfloat32m8_t PAIR_F32_SYM_8 (N32v_) (vfloat32m8_t) LAT_RVV_CC;
extern vfloat32m8_t PAIR_F32_SYM_8 (Nxv_) (vfloat32m8_t) LAT_RVV_CC;
extern vfloat32m8_t PAIR_F32_SYM_8 (M32v_) (vbool4_t, vfloat32m8_t) LAT_RVV_CC;
extern vfloat32m8_t PAIR_F32_SYM_8 (Mxv_) (vbool4_t, vfloat32m8_t) LAT_RVV_CC;

#define PAIR_F32_CALL_U_FIX_M1(x) PAIR_F32_SYM_1 (N4v_) (x)
#define PAIR_F32_CALL_U_SC_M1(x) PAIR_F32_SYM_1 (Nxv_) (x)
#define PAIR_F32_CALL_UM_FIX_M1(x) PAIR_F32_SYM_1 (M4v_) (mask, (x))
#define PAIR_F32_CALL_UM_SC_M1(x) PAIR_F32_SYM_1 (Mxv_) (mask, (x))
#define PAIR_F32_CALL_U_FIX_M2(x) PAIR_F32_SYM_2 (N8v_) (x)
#define PAIR_F32_CALL_U_SC_M2(x) PAIR_F32_SYM_2 (Nxv_) (x)
#define PAIR_F32_CALL_UM_FIX_M2(x) PAIR_F32_SYM_2 (M8v_) (mask, (x))
#define PAIR_F32_CALL_UM_SC_M2(x) PAIR_F32_SYM_2 (Mxv_) (mask, (x))
#define PAIR_F32_CALL_U_FIX_M4(x) PAIR_F32_SYM_4 (N16v_) (x)
#define PAIR_F32_CALL_U_SC_M4(x) PAIR_F32_SYM_4 (Nxv_) (x)
#define PAIR_F32_CALL_UM_FIX_M4(x) PAIR_F32_SYM_4 (M16v_) (mask, (x))
#define PAIR_F32_CALL_UM_SC_M4(x) PAIR_F32_SYM_4 (Mxv_) (mask, (x))
#define PAIR_F32_CALL_U_FIX_M8(x) PAIR_F32_SYM_8 (N32v_) (x)
#define PAIR_F32_CALL_U_SC_M8(x) PAIR_F32_SYM_8 (Nxv_) (x)
#define PAIR_F32_CALL_UM_FIX_M8(x) PAIR_F32_SYM_8 (M32v_) (mask, (x))
#define PAIR_F32_CALL_UM_SC_M8(x) PAIR_F32_SYM_8 (Mxv_) (mask, (x))

/* Scrub adapters: the latency macros pass SCRUB(r) so the predicate and vl
 * stay out of the per-case argument list (mirrors PAIR_SCRUB_M1/M2 of the
 * binary64 template). */
#define PAIR_F32_SCRUB_M1(r) lat_pair_san_f32m1 ((r), mask, vl)
#define PAIR_F32_SCRUB_M2(r) lat_pair_san_f32m2 ((r), mask, vl)
#define PAIR_F32_SCRUB_M4(r) lat_pair_san_f32m4 ((r), mask, vl)
#define PAIR_F32_SCRUB_M8(r) lat_pair_san_f32m8 ((r), mask, vl)

/* ---- frozen seed storage ---------------------------------------------- */
static float pair_fn_seedf[PAIRED_MAX_N] __attribute__ ((aligned (64)));
static unsigned pair_fn_seednf;

void
PAIRED_SEED_INIT (unsigned n)
{
  if (n > DATA_COUNT)
    n = DATA_COUNT;
  if (n > PAIRED_MAX_N)
    n = PAIRED_MAX_N;
  for (unsigned i = 0; i < n; ++i)
    __builtin_memcpy (&pair_fn_seedf[i], &input_bits[i], sizeof (float));
  pair_fn_seednf = n;
}

const float *
PAIRED_SEED0 (void)
{
  return pair_fn_seedf;
}

const float *
PAIRED_SEED1 (void)
{
  return pair_fn_seedf;
}

unsigned
PAIRED_SEED_COUNT (void)
{
  return pair_fn_seednf;
}

uint64_t
PAIRED_SEED_FNV (unsigned n)
{
  uint64_t h = PAIR_FNV_INIT;
  for (unsigned i = 0; i < n; ++i)
    h = pair_fnv (h, (uint64_t) input_bits[i]);
  return h;
}

uint64_t
PAIRED_PAIR_FNV (unsigned n)
{
  return PAIRED_SEED_FNV (n);
}

/* ---- oracle ------------------------------------------------------------ */
static float pair_f32_tbuf[PAIR_F32_MAX_LANES] __attribute__ ((aligned (64)));
static const float pair_f32_zero[PAIR_F32_MAX_LANES]
    __attribute__ ((aligned (64))) = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                       0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                       0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                       0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                       0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                       0.0f, 0.0f };

static inline uint32_t
pair_bits32 (const float *p)
{
  uint32_t b;
  __builtin_memcpy (&b, p, sizeof b);
  return b;
}

static inline int
pair_f32_isfinite (uint32_t b)
{
  return ((b >> 23) & 0xff) != 0xff;
}

static inline uint32_t
pair_f32_ordered (uint32_t b)
{
  const uint32_t sign = 1u << 31;
  return (b & sign) ? ~b : (b | sign);
}

static uint64_t
pair_f32_fnv_buf (uint64_t h, const float *p, unsigned n)
{
  for (unsigned i = 0; i < n; ++i)
    h = pair_fnv (h, (uint64_t) pair_bits32 (p + i));
  return h;
}

static void
pair_f32_oracle_check (const float *out, unsigned lanes, const uint32_t *ref,
                       const char *entry)
{
  for (unsigned i = 0; i < lanes; ++i)
    {
      ++pair_checks;
      uint32_t got = pair_bits32 (out + i);
      uint32_t a = pair_f32_ordered (got), b = pair_f32_ordered (ref[i]);
      uint32_t d = a > b ? a - b : b - a;
      if (!pair_f32_isfinite (got) || d > ORACLE_LIMIT)
        {
          if (pair_failed++ < 8)
            printf ("PAIR_ERROR,entry=%s,index=%u,got=%x,want=%x,ulp=%u\n",
                    entry, i, got, ref[i], d);
        }
    }
}

#define PAIR_F32_SEED_AT(i) (pair_seed0f + (size_t) (i) * lanes)

/* ---- latency probes: next argument = bridge(r, frozen seed) ------------ */
#define PAIR_F32_LAT_UNMASKED(TAG, LANES, VT, LOAD, STORE, CALL, ZERO, ADD)   \
  static void PAIR_F32_PROBE (TAG) (unsigned round, pair_window *w)           \
  {                                                                           \
    const size_t vl = (LANES);                                                \
    const unsigned lanes = (LANES);                                           \
    const unsigned ncall = pair_n / lanes;                                    \
    const unsigned repeat = pair_repeat ? pair_repeat : 1;                    \
    const unsigned steps = ncall * pair_batch * pair_k * repeat;              \
    VT r, x;                                                                  \
    unsigned ni = 1;                                                          \
    (void) round;                                                             \
    if (ni == ncall)                                                          \
      ni = 0;                                                                 \
    x = LOAD (PAIR_F32_SEED_AT (0), vl);                                      \
    w->steps = steps;                                                         \
    w->calls = steps;                                                         \
    w->repeat = repeat;                                                       \
    w->begin = PAIR_WIN_BEGIN ();                                             \
    for (unsigned i = 0; i < steps; ++i)                                      \
      {                                                                       \
        r = CALL (x);                                                         \
        x = ADD (LOAD (PAIR_F32_SEED_AT (ni), vl), ZERO (r));                 \
        if (++ni == ncall)                                                    \
          ni = 0;                                                             \
      }                                                                       \
    w->cycles = PAIR_WIN_END () - w->begin;                                   \
    STORE (pair_f32_tbuf, x, vl);                                             \
    w->checksum = pair_f32_fnv_buf (PAIR_FNV_INIT, pair_f32_tbuf, lanes);     \
    {                                                                         \
      VT seed = LOAD (PAIR_F32_SEED_AT (0), vl);                              \
      STORE (pair_f32_tbuf, CALL (seed), vl);                                 \
    }                                                                         \
    pair_f32_oracle_check (pair_f32_tbuf, lanes, reference_bits, #TAG);       \
  }

#define PAIR_F32_LAT_MASKED(TAG, LANES, VT, MASKVT, MSET, LOAD, STORE, CALL,  \
                            ZERO, ADD, SCRUB)                                 \
  static void PAIR_F32_PROBE (TAG) (unsigned round, pair_window *w)           \
  {                                                                           \
    const size_t vl = (LANES);                                                \
    const unsigned lanes = (LANES);                                           \
    const unsigned ncall = pair_n / lanes;                                    \
    const unsigned repeat = pair_repeat ? pair_repeat : 1;                    \
    const unsigned steps = ncall * pair_batch * pair_k * repeat;              \
    MASKVT mask = MSET ((int32_t) (LANES));                                   \
    VT r, x;                                                                  \
    unsigned ni = 1;                                                          \
    (void) round;                                                             \
    if (ni == ncall)                                                          \
      ni = 0;                                                                 \
    x = LOAD (PAIR_F32_SEED_AT (0), vl);                                      \
    w->steps = steps;                                                         \
    w->calls = steps;                                                         \
    w->repeat = repeat;                                                       \
    w->begin = PAIR_WIN_BEGIN ();                                             \
    for (unsigned i = 0; i < steps; ++i)                                      \
      {                                                                       \
        r = CALL (x);                                                         \
        x = ADD (LOAD (PAIR_F32_SEED_AT (ni), vl), ZERO (SCRUB (r)));         \
        if (++ni == ncall)                                                    \
          ni = 0;                                                             \
      }                                                                       \
    w->cycles = PAIR_WIN_END () - w->begin;                                   \
    STORE (pair_f32_tbuf, x, vl);                                             \
    w->checksum = pair_f32_fnv_buf (PAIR_FNV_INIT, pair_f32_tbuf, lanes);     \
    {                                                                         \
      VT seed = LOAD (PAIR_F32_SEED_AT (0), vl);                              \
      STORE (pair_f32_tbuf, CALL (seed), vl);                                 \
    }                                                                         \
    pair_f32_oracle_check (pair_f32_tbuf, lanes, reference_bits, #TAG);       \
  }

/* ---- throughput probes: same frozen args, independent calls ------------ */
#define PAIR_F32_TPUT_UNMASKED(TAG, LANES, VT, LOAD, STORE, CALL)             \
  static void PAIR_F32_PROBE (TAG) (unsigned round, pair_window *w)           \
  {                                                                           \
    const size_t vl = (LANES);                                                \
    const unsigned lanes = (LANES);                                           \
    const unsigned ncall = pair_n / lanes;                                    \
    const unsigned repeat = pair_repeat ? pair_repeat : 1;                    \
    const unsigned passes = pair_batch * pair_k * repeat;                     \
    VT a0, a1, a2, a3, y;                                                     \
    (void) round;                                                             \
    a0 = a1 = a2 = a3 = LOAD (pair_f32_zero, vl);                             \
    w->steps = passes * ncall;                                                \
    w->calls = passes * ncall;                                                \
    w->repeat = repeat;                                                       \
    w->begin = PAIR_WIN_BEGIN ();                                             \
    if (pair_streams == 1)                                                    \
      {                                                                       \
        for (unsigned p = 0; p < passes; ++p)                                 \
          for (unsigned i = 0; i < ncall; ++i)                                \
            {                                                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i), vl));                     \
              a0 = __riscv_vfadd (a0, y, vl);                                 \
            }                                                                 \
      }                                                                       \
    else if (pair_streams == 2)                                               \
      {                                                                       \
        for (unsigned p = 0; p < passes; ++p)                                 \
          for (unsigned i = 0; i < ncall; i += 2)                             \
            {                                                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i), vl));                     \
              a0 = __riscv_vfadd (a0, y, vl);                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i + 1), vl));                 \
              a1 = __riscv_vfadd (a1, y, vl);                                 \
            }                                                                 \
      }                                                                       \
    else                                                                      \
      {                                                                       \
        for (unsigned p = 0; p < passes; ++p)                                 \
          for (unsigned i = 0; i < ncall; i += 4)                             \
            {                                                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i), vl));                     \
              a0 = __riscv_vfadd (a0, y, vl);                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i + 1), vl));                 \
              a1 = __riscv_vfadd (a1, y, vl);                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i + 2), vl));                 \
              a2 = __riscv_vfadd (a2, y, vl);                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i + 3), vl));                 \
              a3 = __riscv_vfadd (a3, y, vl);                                 \
            }                                                                 \
      }                                                                       \
    w->cycles = PAIR_WIN_END () - w->begin;                                   \
    a0 = __riscv_vfadd (__riscv_vfadd (a0, a1, vl),                           \
                        __riscv_vfadd (a2, a3, vl), vl);                      \
    STORE (pair_f32_tbuf, a0, vl);                                            \
    w->checksum = pair_f32_fnv_buf (PAIR_FNV_INIT, pair_f32_tbuf, lanes);     \
    {                                                                         \
      VT seed = LOAD (PAIR_F32_SEED_AT (0), vl);                              \
      STORE (pair_f32_tbuf, CALL (seed), vl);                                 \
    }                                                                         \
    pair_f32_oracle_check (pair_f32_tbuf, lanes, reference_bits, #TAG);       \
  }

#define PAIR_F32_TPUT_MASKED(TAG, LANES, VT, MASKVT, MSET, LOAD, STORE, CALL) \
  static void PAIR_F32_PROBE (TAG) (unsigned round, pair_window *w)           \
  {                                                                           \
    const size_t vl = (LANES);                                                \
    const unsigned lanes = (LANES);                                           \
    const unsigned ncall = pair_n / lanes;                                    \
    const unsigned repeat = pair_repeat ? pair_repeat : 1;                    \
    const unsigned passes = pair_batch * pair_k * repeat;                     \
    MASKVT mask = MSET ((int32_t) (LANES));                                   \
    VT a0, a1, a2, a3, y;                                                     \
    (void) round;                                                             \
    a0 = a1 = a2 = a3 = LOAD (pair_f32_zero, vl);                             \
    w->steps = passes * ncall;                                                \
    w->calls = passes * ncall;                                                \
    w->repeat = repeat;                                                       \
    w->begin = PAIR_WIN_BEGIN ();                                             \
    if (pair_streams == 1)                                                    \
      {                                                                       \
        for (unsigned p = 0; p < passes; ++p)                                 \
          for (unsigned i = 0; i < ncall; ++i)                                \
            {                                                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i), vl));                     \
              a0 = __riscv_vfadd (a0, y, vl);                                 \
            }                                                                 \
      }                                                                       \
    else if (pair_streams == 2)                                               \
      {                                                                       \
        for (unsigned p = 0; p < passes; ++p)                                 \
          for (unsigned i = 0; i < ncall; i += 2)                             \
            {                                                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i), vl));                     \
              a0 = __riscv_vfadd (a0, y, vl);                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i + 1), vl));                 \
              a1 = __riscv_vfadd (a1, y, vl);                                 \
            }                                                                 \
      }                                                                       \
    else                                                                      \
      {                                                                       \
        for (unsigned p = 0; p < passes; ++p)                                 \
          for (unsigned i = 0; i < ncall; i += 4)                             \
            {                                                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i), vl));                     \
              a0 = __riscv_vfadd (a0, y, vl);                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i + 1), vl));                 \
              a1 = __riscv_vfadd (a1, y, vl);                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i + 2), vl));                 \
              a2 = __riscv_vfadd (a2, y, vl);                                 \
              y = CALL (LOAD (PAIR_F32_SEED_AT (i + 3), vl));                 \
              a3 = __riscv_vfadd (a3, y, vl);                                 \
            }                                                                 \
      }                                                                       \
    w->cycles = PAIR_WIN_END () - w->begin;                                   \
    a0 = __riscv_vfadd (__riscv_vfadd (a0, a1, vl),                           \
                        __riscv_vfadd (a2, a3, vl), vl);                      \
    STORE (pair_f32_tbuf, a0, vl);                                            \
    w->checksum = pair_f32_fnv_buf (PAIR_FNV_INIT, pair_f32_tbuf, lanes);     \
    {                                                                         \
      VT seed = LOAD (PAIR_F32_SEED_AT (0), vl);                              \
      STORE (pair_f32_tbuf, CALL (seed), vl);                                 \
    }                                                                         \
    pair_f32_oracle_check (pair_f32_tbuf, lanes, reference_bits, #TAG);       \
  }

/* ---- case instantiation ------------------------------------------------ */
#ifndef PAIRED_PROBE_MASK
#define PAIRED_PROBE_MASK 0x1ff
#endif
#define PAIR_F32_ENABLED(i) ((PAIRED_PROBE_MASK) & (1 << (i)))

/* ---- m1 ---------------------------------------------------------------- */
#if PAIR_F32_ENABLED (0)
PAIR_F32_LAT_UNMASKED (m1_fixed_unmasked, PAIR_F32_FIX_M1, vfloat32m1_t,
                       __riscv_vle32_v_f32m1, __riscv_vse32_v_f32m1,
                       PAIR_F32_CALL_U_FIX_M1, lat_pair_zero_f32m1,
                       lat_pair_add_f32m1)
PAIR_F32_TPUT_UNMASKED (m1_fixed_unmasked_tput, PAIR_F32_FIX_M1, vfloat32m1_t,
                        __riscv_vle32_v_f32m1, __riscv_vse32_v_f32m1,
                        PAIR_F32_CALL_U_FIX_M1)
#endif
#if PAIR_F32_ENABLED (1)
PAIR_F32_LAT_UNMASKED (m1_scalable_unmasked, PAIRED_F32_SCAL_M1_LANES,
                       vfloat32m1_t, __riscv_vle32_v_f32m1,
                       __riscv_vse32_v_f32m1, PAIR_F32_CALL_U_SC_M1,
                       lat_pair_zero_f32m1, lat_pair_add_f32m1)
PAIR_F32_TPUT_UNMASKED (m1_scalable_unmasked_tput, PAIRED_F32_SCAL_M1_LANES,
                        vfloat32m1_t, __riscv_vle32_v_f32m1,
                        __riscv_vse32_v_f32m1, PAIR_F32_CALL_U_SC_M1)
#endif
#if PAIR_F32_ENABLED (2)
PAIR_F32_LAT_MASKED (m1_fixed_masked, PAIR_F32_FIX_M1, vfloat32m1_t,
                     vbool32_t, __riscv_vmset_m_b32,
                     __riscv_vle32_v_f32m1, __riscv_vse32_v_f32m1,
                     PAIR_F32_CALL_UM_FIX_M1, lat_pair_zero_f32m1,
                     lat_pair_add_f32m1, PAIR_F32_SCRUB_M1)
PAIR_F32_TPUT_MASKED (m1_fixed_masked_tput, PAIR_F32_FIX_M1, vfloat32m1_t,
                      vbool32_t, __riscv_vmset_m_b32,
                      __riscv_vle32_v_f32m1, __riscv_vse32_v_f32m1,
                      PAIR_F32_CALL_UM_FIX_M1)
#endif
#if PAIR_F32_ENABLED (3)
PAIR_F32_LAT_MASKED (m1_scalable_masked, PAIRED_F32_SCAL_M1_LANES,
                     vfloat32m1_t, vbool32_t, __riscv_vmset_m_b32,
                     __riscv_vle32_v_f32m1, __riscv_vse32_v_f32m1,
                     PAIR_F32_CALL_UM_SC_M1, lat_pair_zero_f32m1,
                     lat_pair_add_f32m1, PAIR_F32_SCRUB_M1)
PAIR_F32_TPUT_MASKED (m1_scalable_masked_tput, PAIRED_F32_SCAL_M1_LANES,
                      vfloat32m1_t, vbool32_t, __riscv_vmset_m_b32,
                      __riscv_vle32_v_f32m1, __riscv_vse32_v_f32m1,
                      PAIR_F32_CALL_UM_SC_M1)
#endif

/* ---- m2 ---------------------------------------------------------------- */
#if PAIR_F32_ENABLED (4)
PAIR_F32_LAT_UNMASKED (m2_fixed_unmasked, PAIR_F32_FIX_M2, vfloat32m2_t,
                       __riscv_vle32_v_f32m2, __riscv_vse32_v_f32m2,
                       PAIR_F32_CALL_U_FIX_M2, lat_pair_zero_f32m2,
                       lat_pair_add_f32m2)
PAIR_F32_TPUT_UNMASKED (m2_fixed_unmasked_tput, PAIR_F32_FIX_M2, vfloat32m2_t,
                        __riscv_vle32_v_f32m2, __riscv_vse32_v_f32m2,
                        PAIR_F32_CALL_U_FIX_M2)
#endif
#if PAIR_F32_ENABLED (5)
PAIR_F32_LAT_UNMASKED (m2_scalable_unmasked, PAIRED_F32_SCAL_M2_LANES,
                       vfloat32m2_t, __riscv_vle32_v_f32m2,
                       __riscv_vse32_v_f32m2, PAIR_F32_CALL_U_SC_M2,
                       lat_pair_zero_f32m2, lat_pair_add_f32m2)
PAIR_F32_TPUT_UNMASKED (m2_scalable_unmasked_tput, PAIRED_F32_SCAL_M2_LANES,
                        vfloat32m2_t, __riscv_vle32_v_f32m2,
                        __riscv_vse32_v_f32m2, PAIR_F32_CALL_U_SC_M2)
#endif
#if PAIR_F32_ENABLED (6)
PAIR_F32_LAT_MASKED (m2_fixed_masked, PAIR_F32_FIX_M2, vfloat32m2_t,
                     vbool16_t, __riscv_vmset_m_b16,
                     __riscv_vle32_v_f32m2, __riscv_vse32_v_f32m2,
                     PAIR_F32_CALL_UM_FIX_M2, lat_pair_zero_f32m2,
                     lat_pair_add_f32m2, PAIR_F32_SCRUB_M2)
PAIR_F32_TPUT_MASKED (m2_fixed_masked_tput, PAIR_F32_FIX_M2, vfloat32m2_t,
                      vbool16_t, __riscv_vmset_m_b16,
                      __riscv_vle32_v_f32m2, __riscv_vse32_v_f32m2,
                      PAIR_F32_CALL_UM_FIX_M2)
#endif
#if PAIR_F32_ENABLED (7)
PAIR_F32_LAT_MASKED (m2_scalable_masked, PAIRED_F32_SCAL_M2_LANES,
                     vfloat32m2_t, vbool16_t, __riscv_vmset_m_b16,
                     __riscv_vle32_v_f32m2, __riscv_vse32_v_f32m2,
                     PAIR_F32_CALL_UM_SC_M2, lat_pair_zero_f32m2,
                     lat_pair_add_f32m2, PAIR_F32_SCRUB_M2)
PAIR_F32_TPUT_MASKED (m2_scalable_masked_tput, PAIRED_F32_SCAL_M2_LANES,
                      vfloat32m2_t, vbool16_t, __riscv_vmset_m_b16,
                      __riscv_vle32_v_f32m2, __riscv_vse32_v_f32m2,
                      PAIR_F32_CALL_UM_SC_M2)
#endif

/* ---- m4 ---------------------------------------------------------------- */
#if PAIR_F32_ENABLED (9)
PAIR_F32_LAT_UNMASKED (m4_fixed_unmasked, PAIR_F32_FIX_M4, vfloat32m4_t,
                       __riscv_vle32_v_f32m4, __riscv_vse32_v_f32m4,
                       PAIR_F32_CALL_U_FIX_M4, lat_pair_zero_f32m4,
                       lat_pair_add_f32m4)
PAIR_F32_TPUT_UNMASKED (m4_fixed_unmasked_tput, PAIR_F32_FIX_M4, vfloat32m4_t,
                        __riscv_vle32_v_f32m4, __riscv_vse32_v_f32m4,
                        PAIR_F32_CALL_U_FIX_M4)
#endif
#if PAIR_F32_ENABLED (10)
PAIR_F32_LAT_UNMASKED (m4_scalable_unmasked, PAIRED_F32_SCAL_M4_LANES,
                       vfloat32m4_t, __riscv_vle32_v_f32m4,
                       __riscv_vse32_v_f32m4, PAIR_F32_CALL_U_SC_M4,
                       lat_pair_zero_f32m4, lat_pair_add_f32m4)
PAIR_F32_TPUT_UNMASKED (m4_scalable_unmasked_tput, PAIRED_F32_SCAL_M4_LANES,
                        vfloat32m4_t, __riscv_vle32_v_f32m4,
                        __riscv_vse32_v_f32m4, PAIR_F32_CALL_U_SC_M4)
#endif
#if PAIR_F32_ENABLED (11)
PAIR_F32_LAT_MASKED (m4_fixed_masked, PAIR_F32_FIX_M4, vfloat32m4_t,
                     vbool8_t, __riscv_vmset_m_b8, __riscv_vle32_v_f32m4,
                     __riscv_vse32_v_f32m4, PAIR_F32_CALL_UM_FIX_M4,
                     lat_pair_zero_f32m4, lat_pair_add_f32m4,
                     PAIR_F32_SCRUB_M4)
PAIR_F32_TPUT_MASKED (m4_fixed_masked_tput, PAIR_F32_FIX_M4, vfloat32m4_t,
                      vbool8_t, __riscv_vmset_m_b8, __riscv_vle32_v_f32m4,
                      __riscv_vse32_v_f32m4, PAIR_F32_CALL_UM_FIX_M4)
#endif
#if PAIR_F32_ENABLED (12)
PAIR_F32_LAT_MASKED (m4_scalable_masked, PAIRED_F32_SCAL_M4_LANES,
                     vfloat32m4_t, vbool8_t, __riscv_vmset_m_b8,
                     __riscv_vle32_v_f32m4, __riscv_vse32_v_f32m4,
                     PAIR_F32_CALL_UM_SC_M4, lat_pair_zero_f32m4,
                     lat_pair_add_f32m4, PAIR_F32_SCRUB_M4)
PAIR_F32_TPUT_MASKED (m4_scalable_masked_tput, PAIRED_F32_SCAL_M4_LANES,
                      vfloat32m4_t, vbool8_t, __riscv_vmset_m_b8,
                      __riscv_vle32_v_f32m4, __riscv_vse32_v_f32m4,
                      PAIR_F32_CALL_UM_SC_M4)
#endif

/* ---- m8: latency only (see the file comment) --------------------------- */
#if PAIR_F32_ENABLED (13)
PAIR_F32_LAT_UNMASKED (m8_fixed_unmasked, PAIR_F32_FIX_M8, vfloat32m8_t,
                       __riscv_vle32_v_f32m8, __riscv_vse32_v_f32m8,
                       PAIR_F32_CALL_U_FIX_M8, lat_pair_zero_f32m8,
                       lat_pair_add_f32m8)
#endif
#if PAIR_F32_ENABLED (14)
PAIR_F32_LAT_UNMASKED (m8_scalable_unmasked, PAIRED_F32_SCAL_M8_LANES,
                       vfloat32m8_t, __riscv_vle32_v_f32m8,
                       __riscv_vse32_v_f32m8, PAIR_F32_CALL_U_SC_M8,
                       lat_pair_zero_f32m8, lat_pair_add_f32m8)
#endif
#if PAIR_F32_ENABLED (15)
PAIR_F32_LAT_MASKED (m8_fixed_masked, PAIR_F32_FIX_M8, vfloat32m8_t,
                     vbool4_t, __riscv_vmset_m_b4, __riscv_vle32_v_f32m8,
                     __riscv_vse32_v_f32m8, PAIR_F32_CALL_UM_FIX_M8,
                     lat_pair_zero_f32m8, lat_pair_add_f32m8,
                     PAIR_F32_SCRUB_M8)
#endif
#if PAIR_F32_ENABLED (16)
PAIR_F32_LAT_MASKED (m8_scalable_masked, PAIRED_F32_SCAL_M8_LANES,
                     vfloat32m8_t, vbool4_t, __riscv_vmset_m_b4,
                     __riscv_vle32_v_f32m8, __riscv_vse32_v_f32m8,
                     PAIR_F32_CALL_UM_SC_M8, lat_pair_zero_f32m8,
                     lat_pair_add_f32m8, PAIR_F32_SCRUB_M8)
#endif

/* ---- case table -------------------------------------------------------- */
static const pair_probe PAIRED_TABLE[] = {
#if PAIR_F32_ENABLED (0)
  { "m1_fixed_unmasked", PAIRED_FN_STR "|m1|fixed|unmasked", PAIRED_FN_STR,
    "m1", "fixed", "unmasked", PAIR_F32_FIX_M1, 0,
    PAIR_F32_PROBE (m1_fixed_unmasked),
    PAIR_F32_PROBE (m1_fixed_unmasked_tput) },
#endif
#if PAIR_F32_ENABLED (1)
  { "m1_scalable_unmasked", PAIRED_FN_STR "|m1|scalable|unmasked",
    PAIRED_FN_STR, "m1", "scalable", "unmasked", PAIRED_F32_SCAL_M1_LANES, 0,
    PAIR_F32_PROBE (m1_scalable_unmasked),
    PAIR_F32_PROBE (m1_scalable_unmasked_tput) },
#endif
#if PAIR_F32_ENABLED (2)
  { "m1_fixed_masked", PAIRED_FN_STR "|m1|fixed|masked", PAIRED_FN_STR, "m1",
    "fixed", "masked", PAIR_F32_FIX_M1, 0,
    PAIR_F32_PROBE (m1_fixed_masked), PAIR_F32_PROBE (m1_fixed_masked_tput) },
#endif
#if PAIR_F32_ENABLED (3)
  { "m1_scalable_masked", PAIRED_FN_STR "|m1|scalable|masked", PAIRED_FN_STR,
    "m1", "scalable", "masked", PAIRED_F32_SCAL_M1_LANES, 0,
    PAIR_F32_PROBE (m1_scalable_masked),
    PAIR_F32_PROBE (m1_scalable_masked_tput) },
#endif
#if PAIR_F32_ENABLED (4)
  { "m2_fixed_unmasked", PAIRED_FN_STR "|m2|fixed|unmasked", PAIRED_FN_STR,
    "m2", "fixed", "unmasked", PAIR_F32_FIX_M2, 0,
    PAIR_F32_PROBE (m2_fixed_unmasked),
    PAIR_F32_PROBE (m2_fixed_unmasked_tput) },
#endif
#if PAIR_F32_ENABLED (5)
  { "m2_scalable_unmasked", PAIRED_FN_STR "|m2|scalable|unmasked",
    PAIRED_FN_STR, "m2", "scalable", "unmasked", PAIRED_F32_SCAL_M2_LANES, 0,
    PAIR_F32_PROBE (m2_scalable_unmasked),
    PAIR_F32_PROBE (m2_scalable_unmasked_tput) },
#endif
#if PAIR_F32_ENABLED (6)
  { "m2_fixed_masked", PAIRED_FN_STR "|m2|fixed|masked", PAIRED_FN_STR, "m2",
    "fixed", "masked", PAIR_F32_FIX_M2, 0,
    PAIR_F32_PROBE (m2_fixed_masked), PAIR_F32_PROBE (m2_fixed_masked_tput) },
#endif
#if PAIR_F32_ENABLED (7)
  { "m2_scalable_masked", PAIRED_FN_STR "|m2|scalable|masked", PAIRED_FN_STR,
    "m2", "scalable", "masked", PAIRED_F32_SCAL_M2_LANES, 0,
    PAIR_F32_PROBE (m2_scalable_masked),
    PAIR_F32_PROBE (m2_scalable_masked_tput) },
#endif
#if PAIR_F32_ENABLED (9)
  { "m4_fixed_unmasked", PAIRED_FN_STR "|m4|fixed|unmasked", PAIRED_FN_STR,
    "m4", "fixed", "unmasked", PAIR_F32_FIX_M4, 0,
    PAIR_F32_PROBE (m4_fixed_unmasked),
    PAIR_F32_PROBE (m4_fixed_unmasked_tput) },
#endif
#if PAIR_F32_ENABLED (10)
  { "m4_scalable_unmasked", PAIRED_FN_STR "|m4|scalable|unmasked",
    PAIRED_FN_STR, "m4", "scalable", "unmasked", PAIRED_F32_SCAL_M4_LANES, 0,
    PAIR_F32_PROBE (m4_scalable_unmasked),
    PAIR_F32_PROBE (m4_scalable_unmasked_tput) },
#endif
#if PAIR_F32_ENABLED (11)
  { "m4_fixed_masked", PAIRED_FN_STR "|m4|fixed|masked", PAIRED_FN_STR, "m4",
    "fixed", "masked", PAIR_F32_FIX_M4, 0,
    PAIR_F32_PROBE (m4_fixed_masked), PAIR_F32_PROBE (m4_fixed_masked_tput) },
#endif
#if PAIR_F32_ENABLED (12)
  { "m4_scalable_masked", PAIRED_FN_STR "|m4|scalable|masked", PAIRED_FN_STR,
    "m4", "scalable", "masked", PAIRED_F32_SCAL_M4_LANES, 0,
    PAIR_F32_PROBE (m4_scalable_masked),
    PAIR_F32_PROBE (m4_scalable_masked_tput) },
#endif
#if PAIR_F32_ENABLED (13)
  { "m8_fixed_unmasked", PAIRED_FN_STR "|m8|fixed|unmasked", PAIRED_FN_STR,
    "m8", "fixed", "unmasked", PAIR_F32_FIX_M8, 0,
    PAIR_F32_PROBE (m8_fixed_unmasked), 0 },
#endif
#if PAIR_F32_ENABLED (14)
  { "m8_scalable_unmasked", PAIRED_FN_STR "|m8|scalable|unmasked",
    PAIRED_FN_STR, "m8", "scalable", "unmasked", PAIRED_F32_SCAL_M8_LANES, 0,
    PAIR_F32_PROBE (m8_scalable_unmasked), 0 },
#endif
#if PAIR_F32_ENABLED (15)
  { "m8_fixed_masked", PAIRED_FN_STR "|m8|fixed|masked", PAIRED_FN_STR, "m8",
    "fixed", "masked", PAIR_F32_FIX_M8, 0,
    PAIR_F32_PROBE (m8_fixed_masked), 0 },
#endif
#if PAIR_F32_ENABLED (16)
  { "m8_scalable_masked", PAIRED_FN_STR "|m8|scalable|masked", PAIRED_FN_STR,
    "m8", "scalable", "masked", PAIRED_F32_SCAL_M8_LANES, 0,
    PAIR_F32_PROBE (m8_scalable_masked), 0 },
#endif
};

const pair_probe_group PAIRED_GROUP
    = { PAIRED_FN_STR, PAIRED_TABLE, PAIR_PROBE_COUNT (PAIRED_TABLE) };
