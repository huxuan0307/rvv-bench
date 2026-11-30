/* Single source of truth for paired exact-input function registration.
 *
 * The registered binary32 families are cosf, expf and logf.  The API header
 * includes this file for declarations and paired_main.c expands
 * PAIRED_FUNCTION_TABLE() for the runtime table, so adding a migrated function
 * edits one header instead of keeping separate copies in the API and the
 * table.
 */
#ifndef PAIRED_REGISTRY_H
#define PAIRED_REGISTRY_H

#include "paired_protocol.h"

/* cosf: binary32 VLA-unmasked entries _ZGV{L}Nxv_cosf, one vector argument,
 * no vl.  Seed identity is carried as float bits. */
extern const pair_probe_group pair_group_cosf;
void pair_cosf_seed_init (unsigned n);
const float *pair_cosf_seed0_ptr (void);
const float *pair_cosf_seed1_ptr (void);
unsigned pair_cosf_seed_count (void);
uint64_t pair_cosf_seed_fnv (unsigned n);
uint64_t pair_cosf_pair_fnv (unsigned n);

/* expf: same frozen ABI shape as cosf -- binary32 VLA-unmasked entries
 * _ZGV{L}Nxv_expf, one vector argument, no vl. */
extern const pair_probe_group pair_group_expf;
void pair_expf_seed_init (unsigned n);
const float *pair_expf_seed0_ptr (void);
const float *pair_expf_seed1_ptr (void);
unsigned pair_expf_seed_count (void);
uint64_t pair_expf_seed_fnv (unsigned n);
uint64_t pair_expf_pair_fnv (unsigned n);

/* logf: same frozen ABI shape as expf -- binary32 VLA-unmasked entries
 * _ZGV{L}Nxv_logf, one vector argument, no vl. */
extern const pair_probe_group pair_group_logf;
void pair_logf_seed_init (unsigned n);
const float *pair_logf_seed0_ptr (void);
const float *pair_logf_seed1_ptr (void);
unsigned pair_logf_seed_count (void);
uint64_t pair_logf_seed_fnv (unsigned n);
uint64_t pair_logf_pair_fnv (unsigned n);

/* A build selects a subset of functions: the build script passes
 * -DPAIRED_SKIP_<fn> for every registered function it does not compile, so the
 * table never references a TU that is absent from the link.  A direct build
 * that compiles every paired_<fn>.c can leave all rows enabled. */
#ifdef PAIRED_SKIP_cosf
#define PAIRED_FUNCTION_ROW_cosf(X)
#else
#define PAIRED_FUNCTION_ROW_cosf(X)                                           \
  X ("cosf", &pair_group_cosf, pair_cosf_seed_init, 0, 0,                    \
     pair_cosf_seed_count, pair_cosf_seed_fnv, pair_cosf_pair_fnv,            \
     pair_cosf_seed0_ptr, pair_cosf_seed1_ptr)
#endif
#ifdef PAIRED_SKIP_expf
#define PAIRED_FUNCTION_ROW_expf(X)
#else
#define PAIRED_FUNCTION_ROW_expf(X)                                           \
  X ("expf", &pair_group_expf, pair_expf_seed_init, 0, 0,                    \
     pair_expf_seed_count, pair_expf_seed_fnv, pair_expf_pair_fnv,            \
     pair_expf_seed0_ptr, pair_expf_seed1_ptr)
#endif
#ifdef PAIRED_SKIP_logf
#define PAIRED_FUNCTION_ROW_logf(X)
#else
#define PAIRED_FUNCTION_ROW_logf(X)                                           \
  X ("logf", &pair_group_logf, pair_logf_seed_init, 0, 0,                    \
     pair_logf_seed_count, pair_logf_seed_fnv, pair_logf_pair_fnv,            \
     pair_logf_seed0_ptr, pair_logf_seed1_ptr)
#endif

#define PAIRED_FUNCTION_TABLE(X)                                              \
  PAIRED_FUNCTION_ROW_cosf (X)                                                \
  PAIRED_FUNCTION_ROW_expf (X)                                                \
  PAIRED_FUNCTION_ROW_logf (X)

#endif /* PAIRED_REGISTRY_H */
