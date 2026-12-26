# oascpp Overall Performance Comparison vs v1.0.0 (343950c)

- **Baseline:** `343950c` (release v1.0.0)
- **Current:** working tree on `3c317b1` (includes `09fb10b` schema-validation work, `3c317b1` regex matcher work, and uncommitted P0-2 validation hot-path work)
- **Date:** 2026-12-26
- **Build:** Release, C++17, CMake/Ninja, Apple Clang 17.0.0
- **Platform:** Apple M2, 8 cores (4 performance + 4 efficiency), macOS 27.3
- **Tool:** Google Benchmark; 3 repetitions per case, median reported
- **Run settings:** main suite `--benchmark_min_time=0.3s`, regex suite `--benchmark_min_time=0.2s`, filter `-StdCatastrophic`
- **Scope:** 84 benchmark cases present in both revisions (50 main, 34 regex); the benchmark sources are identical between the two revisions.

## Overall Result

**Geometric-mean speedup across all 84 cases: 1.44× (about 44% faster overall).**

| Suite | Cases | Geometric-mean speedup |
|---|---:|---:|
| Main suite | 50 | **1.56×** |
| Regex suite | 34 | **1.29×** |
| **All cases** | **84** | **1.44×** |

Out of 84 cases:
- **65** improved by at least 5%
- **19** were unchanged within run-to-run noise (0.95×–1.05×)
- **0** regressed below 0.95×

## Category Summary

| Category | Cases | Geometric-mean speedup |
|---|---:|---:|
| Schema validation (single-thread) | 9 | **1.90×** |
| Decode & OpenAPI (single-thread) | 4 | **1.60×** |
| Concurrent validation/decode/regex | 24 | **1.41×** |
| Regex runtime (main suite) | 5 | **1.37×** |
| Regex runtime (regex suite) | 13 | **1.36×** |
| `std::regex` baseline benchmarks | 12 | **1.02×** |

The `std::regex` benchmarks stay essentially flat because they exercise the C++
standard library implementation rather than oascpp's own matcher; the one
compilation-path case with more noise (`BM_StdUnanchoredFailure`) is also
unchanged.

## Largest Improvements

| Benchmark | 343950c | Current | Speedup | Allocations |
|---|---:|---:|---:|---:|
| `ValidatePatternUncompiled/threads:4` | 7,072 ns | **721 ns** | **9.81×** | 82 → 0 |
| `ValidateEcma262Uncompiled` (main) | 6,447 ns | **791 ns** | **8.15×** | 158 → 0 |
| `ValidateEcma262Uncompiled` (regex suite) | 6,464 ns | **798 ns** | **8.10×** | 158 → 0 |
| `ValidatePatternUncompiled/threads:1` | 3,634 ns | **652 ns** | **5.57×** | 82 → 0 |
| `Validate32PropsObject` | 3,752 ns | **918 ns** | **4.09×** | 0 → 0 |
| `OpenApiDecodeRequestStatic` | 640 ns | **297 ns** | **2.15×** | 0 → 0 |
| `ConcurrentValidateValid/1/threads:1` | 1,964 ns | **950 ns** | **2.07×** | — |
| `OpenApiDecodeRequestDynamic` | 649 ns | **314 ns** | **2.07×** | 0 → 0 |
| `ConcurrentValidateValid/2/threads:2` | 1,895 ns | **967 ns** | **1.96×** | — |
| `ConcurrentValidateValid/4/threads:4` | 1,926 ns | **1,014 ns** | **1.90×** | — |
| `ValidateSmallObject` | 259 ns | **139 ns** | **1.86×** | 0 → 0 |
| `ValidateEcma262Precompiled` | 1,286 ns | **888 ns** | **1.45×** | 0 → 0 |
| `ValidatePatternPrecompiled/threads:1` | 1,005 ns | **695 ns** | **1.45×** | 0 → 0 |
| `DecodeStaticBindings` | 115 ns | **90 ns** | **1.28×** | 0 → 0 |
| `DecodeDynamicBindings` | 124 ns | **108 ns** | **1.15×** | 0 → 0 |

### Regex matcher highlights

| Benchmark | 343950c | Current | Speedup |
|---|---:|---:|---:|
| `Ecma262CatastrophicHarsh/65536` | 11.25 ms | **6.97 ms** | **1.62×** |
| `Ecma262CatastrophicBacktracking/65536` | 8.80 ms | **5.55 ms** | **1.58×** |
| `Ecma262CatastrophicFair/16` | 1,820 ns | **1,240 ns** | **1.47×** |
| `Ecma262UnanchoredFailure/65536` | 1.57 ms | **1.17 ms** | **1.33×** |
| `Ecma262TableMatch` | 173 ns | **160–165 ns** | **1.05–1.08×** |

### Allocation reduction

The main allocation win is in pattern validation and uncompiled ECMA-262
regex paths:

- `ValidatePatternUncompiled`: **82 → 0 allocations/op**
- `ValidateEcma262Uncompiled`: **158 → 0 allocations/op**

Compiled-pattern validation and the decode/OpenAPI paths were already
zero-allocation and remain so.

## Verification Notes

- Both revisions were built in separate directories from clean checkouts with
  identical CMake options and benchmark sources.
- All runs used the same machine under the same command line; absolute
  timings can vary by roughly 5–10% with system load, so small differences
  (especially around 1.00–1.05×) should be treated as noise.
- Correctness for the current working tree: 26/26 test targets passed and the
  JSON Schema 2020-12 conformance suite reported 1,984 passed / 0 failed.
