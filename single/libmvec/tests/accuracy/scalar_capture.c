/* Scalar-strict rounding capture for the frozen accuracy corpus.
 *
 * This deliberately calls the same scalar libm symbol as the throughput
 * scalar_strict baseline, under each of the five RISC-V rounding modes.  It
 * emits raw observations only; the independent MPFR analyzer owns truth and
 * ULP statistics.  Keep the collector small: no vector probes, no oracle
 * comparison, and no floating-point work outside the measured call. */
#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include <errno.h>
#include DATA_HEADER

#define STR1(x) #x
#define STR(x) STR1(x)

#ifndef SAMPLE_COUNT
#define SAMPLE_COUNT DATA_COUNT
#endif
#ifndef FRM_COUNT
#define FRM_COUNT 5
#endif

extern int printf_(const char *, ...);

#if SINGLE
typedef float real_t;
typedef uint32_t bits_t;
#else
typedef double real_t;
typedef uint64_t bits_t;
#endif

static inline bits_t
bits_of (real_t x)
{
  bits_t b;
  __builtin_memcpy (&b, &x, sizeof b);
  return b;
}

static inline real_t
from_bits (bits_t b)
{
  real_t x;
  __builtin_memcpy (&x, &b, sizeof x);
  return x;
}

static inline unsigned
read_flags (void)
{
  unsigned value;
  __asm__ volatile ("frflags %0" : "=r" (value));
  return value;
}

static inline void
clear_flags (void)
{
  __asm__ volatile ("csrw fflags, zero" ::: "memory");
}

static inline void
set_rounding (unsigned mode)
{
  __asm__ volatile ("fsrm %0" : : "r" (mode) : "memory");
}

int
main (void)
{
  for (size_t i = 0; i < SAMPLE_COUNT; ++i)
    {
      for (unsigned frm = 0; frm < FRM_COUNT; ++frm)
	{
	  unsigned flags;
	  int error;

	  set_rounding (frm);
	  clear_flags ();
	  errno = 0;
	  real_t y = FUNC (from_bits (input_bits[i]));
	  flags = read_flags ();
	  error = errno;
	  set_rounding (0);
	  printf_ ("S,%zu,%u,0x%llx,0x%llx,%u,%d\n", i, frm,
		   (unsigned long long) input_bits[i],
		   (unsigned long long) bits_of (y), flags, error);
	}
    }
  printf_ ("S_END,%zu,%u\n", (size_t) SAMPLE_COUNT, (unsigned) FRM_COUNT);
  return 0;
}
