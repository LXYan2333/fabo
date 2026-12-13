# Highway SIMD API

The CPU backend reuses the CUDA evaluator's exact paired table words, additive grid, order-dependent degrees, next-up corrections, and materialized large-argument model. It does not create another numerical selection or table layout. Use C++17 and Highway 1.4 or newer with binary64 support.

## Compile-time output ranges

```cpp
// Include this before hwy/foreach_target.h when using Highway dispatch.
#include "fast_boys/simd_config.h"
#include "fast_boys/selected_simd.h"
// Include payloads only in the translation unit that owns storage.
#include "fast_boys/models/data_0_4.h"

using Model = fast_boys::selected::Model<4>;
static constexpr fast_boys::BoysTable<Model> table{};

// Inside a HWY_BEFORE_NAMESPACE / HWY_AFTER_NAMESPACE target namespace:
namespace fb = fast_boys::simd::HWY_NAMESPACE;
namespace hn = hwy::HWY_NAMESPACE;
auto boys = fb::make_evaluator(table.view());
const fb::D d;
fb::V f1, f2, f3;
const auto x = hn::LoadU(d, inputs);
boys.evaluate<1, 3>(d, x, f1, f2, f3);
```

`fb::D` is the full-width binary64 tag (`hn::ScalableTag<double>`), and `fb::V` is its vector type. The example returns orders 1–3 for each of `hn::Lanes(d)` inputs. Use other tag is possible, e.g. to process up to four inputs instead, use `hn::CappedTag<double, 4>` for the tag and `hn::VFromD<decltype(d)>` for the outputs. The evaluator and table stay the same.

Each output is a separate `HWY_RESTRICT` vector reference, in increasing order, and must not alias another output or table storage. The input is passed by value. No containers of SIMD vectors are used, allowing sizeless SVE/RVV vector types. Subsets share the original table and omit unrelated main-path coefficients and Horner calculations. There is no runtime-order CPU overload.

`selected_simd.h` is a convenience catalog, not payload storage. A minimal caller can instead include `simd.h` and its combined `models/<id>/simd-inl.h` companion. These are target-toggle headers compatible with `hwy/foreach_target.h`; place application functions in the corresponding target namespace. The owning `BoysTable` belongs outside target namespaces and can be shared across targets or translation units through `TableView`. Keep its lifetime longer than every evaluator. No runtime table initialization is required for constexpr storage. Mixed main/tail vectors select logical row indices before gathering, so each coefficient or correction word requires only one gather from the combined allocation.

## Gather policy

On Intel processors affected by [Gather Data Sampling (GDS)](https://www.intel.com/content/www/us/en/developer/articles/technical/software-security-guidance/technical-documentation/gather-data-sampling.html), enabling the mitigation increases hardware gather latency and can substantially slow loops that rely on gathers. FABO therefore defaults to software gather on Highway's AVX2, AVX3, and AVX3_DL targets and to native gather elsewhere. This conservative default is based on the compilation target; it does not detect whether the running CPU is affected or the mitigation is enabled.

Most callers can omit the template argument. To override the default, use `make_evaluator<true>` for software gather or `make_evaluator<false>` for Highway's native/fallback gather. The specialized software loader requires x86-64; on other architectures, including 32-bit x86, the software choice delegates to Highway's gather implementation.

On GCC x86 AVX2/AVX-512 targets, native word gathers use the zero-merge, opaque-all-active-mask workaround from [Highway PR #3519](https://github.com/google/highway/pull/3519), preventing GCC PR #127946's false destination dependency. The empty register-only asm hides the mask, not table values or arithmetic, and has no memory clobber. AVX2 uses the double-mask representation required by Highway's 64-bit masked-gather helper. This also supports Highway releases predating the PR; defining `HWY_DISABLE_GCC_GATHER_WORKAROUND` disables it consistently with the PR. Clang and other targets retain ordinary Highway gathers. No numerical table or loading policy changes are involved.

The x86-64 software path narrows physical word indices only when the maximum index fits, extracts packed indices, and loads exactly eight bytes per lane using `_mm_load_sd` for the low half and `_mm_loadh_pd` for the high half before combining vectors. These direct loads deliberately rely on compiler-intrinsic handling of uint64_t storage through double pointers, rather than a portable C++ aliasing guarantee. The checked Clang/GCC builds emit paired memory loads without stack staging or a separate unpack. It never reads an unused neighboring table entry. Main and correction words are gathered at eight-byte-aligned addresses; no unaligned-gather optimization or extra guard padding is used. Row multiplication uses identity, constant shift, or bounded 32-by-32 multiplication when applicable, otherwise ordinary Highway multiplication.

On native x86 SIMD targets, correction-byte extraction uses `ShiftRightBytes` followed by a per-u64 `And(255)` to favor shuffle resources over lane-shift resources. Although the shift spans each 128-bit block, the retained low byte belongs to the original u64 lane for byte offsets 0–7. Offset zero needs only the mask. GCC/Clang use an empty register operand to preserve the entire shifted vector before masking; otherwise Clang can replace the shuffle with lane shifts. This emits no instruction or memory fence. Other compilers may still rewrite the operation. Other architectures and scalar/emulated targets retain ordinary lane shifts; this policy is not a measured speedup claim for every x86 microarchitecture.

## Numerical contract and portability

On native-FMA targets, FABO checks the input vector once against a conservative threshold based on the highest requested order (`Last`), not the model's maximum order. If every lane passes, all requested results remain normal and FABO scales them by adjusting the exponent bits directly. For `evaluate<0, 0>` this holds for every supported input, so no runtime check is needed. All bundled models meet the compile-time requirements for this bound: at least 9 retained tail fraction bits, highest reference order at most 31, and Taylor degrees at most 7.

If any lane misses the threshold, FABO checks each requested order separately. It still adjusts exponent bits when all lanes for that order remain normal; otherwise Highway's `MulByPow2` scales the whole vector for that order, including results that round to subnormals or zero. Fast-math builds are diagnostic configurations; compiler flags alone do not establish the runtime FTZ/DAZ state.

Use round-to-nearest, ties-to-even and gradual underflow (FTZ/DAZ off). Users should not enable floating-point traps. The evaluator neither changes nor checks those settings. Main and tail gathers use sanitized, valid indices even in mixed vectors. The combined evaluator requires finite nonnegative inputs, including negative zero; infinity, negative arguments and NaNs are outside its contract. Floating-point status flags are not part of the API contract.

FABO respects Highway's target selection, including application exclusions. On binary64 targets with native FMA, FABO uses vector arithmetic and the selected gather policy. Each such target needs a compiler builtin or register-only assembly constraint that preserves separate rounding of nonfused operations. If FABO has no `ArithmeticFence` implementation for a compiler/target pair, including the SIMD header triggers `#error`. This applies to every native-FMA target compiled by `hwy/foreach_target.h`, even if runtime dispatch would not select it. Exclude unsupported targets from the build or use the scalar API.

Binary64 targets without native FMA (including SSE2/SSSE3/SSE4, EMU128, and Highway scalar) do not require a vector fence. Each input lane is evaluated in full with the plain scalar evaluator, then the results are packed into output vectors. There is no vector gather on this path. Fused rounding comes from explicit scalar `std::fma`, not Highway's emulated multiply-add. Applications that already have scalar inputs can include `fast_boys/scalar.h` and call `fast_boys::scalar::evaluate<First, Last>(table.view(), x)` to obtain a `std::array<double, Last - First + 1>` without Highway.

For a portable binary, put the vector loop in an application batch function in each Highway target namespace, include it through `hwy/foreach_target.h`, export it with `HWY_EXPORT(EvaluateBatch)`, and invoke `HWY_DYNAMIC_DISPATCH(EvaluateBatch)(...)` once per batch. Compile the dispatcher and surrounding application for the oldest supported CPU (usually, simply do not specify `-march` flags is enough). This allows older machines to use the scalar arithmetic through their selected target and newer ones to run the native-FMA vector kernel. A direct call into a static target does not perform runtime dispatch.

Strict bitwise conformance tests and separate fast-math diagnostics complement the archived sampled qualification; they do not prove a continuous-domain error bound.

## Generation and checks

```sh
python -m workflow.additive.simd_headers --include include
python -m workflow.scripts.format_public_headers --include include --clang-format clang-format-22
FABO_HIGHWAY_ROOT=/path/to/highway python -m pytest workflow/additive/tests/test_simd*.py -q
```

The separate generator reads `include/manifest.json`. It writes only SIMD companions, the SIMD catalog, and `simd-manifest.json`, whose hashes associate the implementation with the unchanged numerical manifest. It does not rewrite CUDA headers, payloads, or search results. The combined SIMD evaluator prepares main and tail coordinates and selects between them before shared reference reconstruction, displacement, coefficient gathers, and Horner arithmetic. Equal grid resolutions also share one key calculation; unequal resolutions retain compile-time shifts and select the resulting key and reference bits. Compiler/ISA tests skip unavailable dependencies; cross-compilation alone does not validate runtime behavior on another architecture.
