/* Paired exact-input probes for binary32 exp (protocol 2).
 *
 * Same protocol as the binary64 translation units, but SEW=32 and restricted
 * to the frozen expf ABI: the four VLA unmasked entries _ZGV{L}Nxv_expf
 * (LMUL m1/m2/m4/m8), which take one vector argument and no vl.  The template
 * keeps seed storage in float and compares against the frozen uint32
 * reference bits of the same header (expf.h).
 *
 * Only the masks the build script enables are compiled: with --only-case the
 * mask leaves the fixed-size and masked cases out, so this TU never references
 * an entry the candidate archive does not define.
 */
#define PAIRED_FN expf
#define PAIRED_FN_STR "expf"
#define PAIRED_DATA_HEADER "expf.h"

#define PAIRED_GROUP pair_group_expf
#define PAIRED_TABLE pair_expf_cases
#define PAIRED_SEED_INIT pair_expf_seed_init
#define PAIRED_SEED0 pair_expf_seed0_ptr
#define PAIRED_SEED1 pair_expf_seed1_ptr
#define PAIRED_SEED_COUNT pair_expf_seed_count
#define PAIRED_SEED_FNV pair_expf_seed_fnv
#define PAIRED_PAIR_FNV pair_expf_pair_fnv

#include "paired_probe_f32.inc"
