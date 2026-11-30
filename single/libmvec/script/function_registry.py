"""Single source of truth for benchmark function registration.

The registered binary32 families are cosf, expf and logf: the paired latency
protocol, the accuracy collectors and the MPFR gate all start from the same
registration instead of carrying their own copies of the function list.
Adding a migrated function means editing this file once; legacy analysis code
remains available but is not registered by default.
"""

# Accuracy collectors (legacy / extra / opt-in f32 cell).
ACCURACY_LEGACY_FUNCTIONS = ()
ACCURACY_EXTRA_FUNCTIONS = ()
ACCURACY_CELL_FUNCTIONS = ("cosf", "expf", "logf")

# Paired exact-input latency protocol.
PAIRED_FUNCTIONS = ("cosf", "expf", "logf")
PAIRED_F32_FUNCTIONS = ("cosf", "expf", "logf")
PAIRED_LATENCY_ONLY_FUNCTIONS = ("cosf", "expf", "logf")
PAIRED_AUTO_FUNCTIONS = ()
