/* Single source of truth for paired exact-input function registration.
 *
 * The rvv-bench baseline registers cosf only.  The API header includes this
 * file for declarations and paired_main.c expands PAIRED_FUNCTION_TABLE() for
 * the runtime table, so adding a migrated function edits one header instead of
 * keeping separate copies in the API and the table.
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

#define PAIRED_FUNCTION_TABLE(X)                                              \
  X ("cosf", &pair_group_cosf, pair_cosf_seed_init, 0, 0,                    \
     pair_cosf_seed_count, pair_cosf_seed_fnv, pair_cosf_pair_fnv,            \
     pair_cosf_seed0_ptr, pair_cosf_seed1_ptr)

#endif /* PAIRED_REGISTRY_H */
