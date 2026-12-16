#ifndef FAST_BOYS_DETAIL_BINARY64_H_
#define FAST_BOYS_DETAIL_BINARY64_H_
#include "fast_boys/boys_types.h"
#include <cfloat>
#include <cmath>
#include <cstring>
#include <limits>
namespace fast_boys::detail {
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559 &&
                  std::numeric_limits<double>::digits == 53,
              "IEEE binary64 required");

// At tail nodes 1 <= u <= 4, A_n(u) >= A_4(4) > 2^-7. With |h| <=
// 2^-9 and A_{j+1}/A_j <= 30.5, successive Taylor terms shrink by at
// least a factor of 16. Even their absolute sum (excluding the constant)
// is <= A_n/15, leaving the rounded, corrected value above 2^-8.
template <class M>
FAST_BOYS_HD constexpr bool SatisfiesNormalBoundAssumptions() {
  if (M::tail_retained_bits < 9 || M::highest_reference_order > 31)
    return false;
  for (int p : M::degrees)
    if (p > 7)
      return false;
  return true;
}

// Scaling by 2^(-(2n+1)k) stays normal down to exponent -1022.
template <int Last>
inline constexpr int kMaxNormalK =
    (-8 - (std::numeric_limits<double>::min_exponent - 1)) / (2 * Last + 1);

#if !defined(__CUDA_ARCH__)
// An optimization barrier cannot undo double rounding in an x87 register.
static_assert(FLT_EVAL_METHOD == 0 || FLT_EVAL_METHOD == 1 ||
                  FLT_EVAL_METHOD == 16,
              "FABO requires binary64 intermediate precision for double; "
              "on x86 use SSE2 arithmetic (-msse2 -mfpmath=sse with GCC)");
#endif

FAST_BOYS_INLINE double ArithmeticFence(double x) {
#if defined(__has_builtin) && !defined(__CUDACC__)
#if __has_builtin(__builtin_assoc_barrier)
  return __builtin_assoc_barrier(x);
#endif
#endif
  // Clang's __arithmetic_fence can disappear with -ffp-contract=fast alone.
  // A read/write operand hides only this value; no volatile or memory clobber.
#if defined(__GNUC__) || defined(__clang__)
#if defined(__SSE2__)
  __asm__("" : "+x"(x));
#elif defined(__aarch64__)
  __asm__("" : "+w"(x));
#elif defined(__riscv_flen) && __riscv_flen >= 64
  __asm__("" : "+f"(x));
#else
  __asm__("" : "+r"(x));
#endif
#endif
  return x;
}
#if defined(_MSC_VER) && !defined(__clang__)
#pragma float_control(precise, on, push)
#pragma fp_contract(off)
#endif
struct Binary64 {
  FAST_BOYS_HD static FAST_BOYS_INLINE std::uint64_t bits(double x) {
#if defined(__CUDA_ARCH__)
    return static_cast<std::uint64_t>(__double_as_longlong(x));
#else
    std::uint64_t r;
    std::memcpy(&r, &x, sizeof(r));
    return r;
#endif
  }
  FAST_BOYS_HD static FAST_BOYS_INLINE double value(std::uint64_t x) {
#if defined(__CUDA_ARCH__)
    return __longlong_as_double(static_cast<long long>(x));
#else
    double r;
    std::memcpy(&r, &x, sizeof(r));
    return r;
#endif
  }
  // Preserve separate binary64 rounding in the scalar evaluator (also the
  // host CUDA conformance path). Only explicit std::fma operations fuse.
  FAST_BOYS_HD static FAST_BOYS_INLINE double add(double a, double b) {
#if defined(__CUDA_ARCH__)
    return __dadd_rn(a, b);
#else
    return ArithmeticFence(a + b);
#endif
  }
  FAST_BOYS_HD static FAST_BOYS_INLINE double sub(double a, double b) {
#if defined(__CUDA_ARCH__)
    return __dsub_rn(a, b);
#else
    return add(a, -b);
#endif
  }
  FAST_BOYS_HD static FAST_BOYS_INLINE double mul(double a, double b) {
#if defined(__CUDA_ARCH__)
    return __dmul_rn(a, b);
#else
    return ArithmeticFence(a * b);
#endif
  }
  FAST_BOYS_HD static FAST_BOYS_INLINE double fma(double a, double b,
                                                  double c) {
#if defined(__CUDA_ARCH__)
    return __fma_rn(a, b, c);
#else
    return std::fma(a, b, c);
#endif
  }
  FAST_BOYS_HD static FAST_BOYS_INLINE double
  correction(std::uint64_t ordinary_hi, unsigned code) {
    return value(((ordinary_hi & 0x7ff0000000000000ULL) - (53ULL << 52)) +
                 (std::uint64_t(code) << 45));
  }
  template <int Byte>
  FAST_BOYS_HD static FAST_BOYS_INLINE double
  correction_from_word(std::uint64_t ordinary_hi, std::uint64_t word) {
    static_assert(0 <= Byte && Byte < 8,
                  "byte index must be inside a u64 word");
    constexpr int shift = 45 - 8 * Byte;
    std::uint64_t positioned;
    if constexpr (shift >= 0)
      positioned = word << shift;
    else
      positioned = word >> -shift;
    positioned &= std::uint64_t(255) << 45;
    // Bit 52 contributes to the exponent: addition, not bitwise OR.
    return value(((ordinary_hi & 0x7ff0000000000000ULL) - (53ULL << 52)) +
                 positioned);
  }
  // Positive normal input; power <= 25039 for finite x and orders through 24.
  // power=0 takes the normal path and preserves the input bits exactly.
  FAST_BOYS_HD static FAST_BOYS_INLINE double scale(double v, unsigned power) {
    const auto u = bits(v);
    const unsigned result_biased_exponent = unsigned(u >> 52);
    if (FAST_BOYS_LIKELY(power < result_biased_exponent))
      return value(u - (std::uint64_t(power) << 52));
    return ::ldexp(v, -static_cast<int>(power));
  }
};
#if defined(_MSC_VER) && !defined(__clang__)
#pragma float_control(pop)
#endif
} // namespace fast_boys::detail
#endif
