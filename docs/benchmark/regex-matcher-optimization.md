# oascpp Regex Matcher Optimization Report (P0-1)

- **Baseline commit:** `654a665` (adds the previous performance report on top of `09fb10b`)
- **Change scope:** `src/regex/matcher.cpp` only
- **Date:** 2026-12-26
- **Build:** Release, C++17, CMake/Ninja, Apple Clang 17.0.0
- **Platform:** Apple M2, 8 cores (4 performance + 4 efficiency), macOS 27.3
- **Tool:** Google Benchmark; 3 repetitions per case, median reported
- **Sample duration:** 0.3 s minimum per case for the main suite, 0.2 s for the regex suite
- **Status:** changes applied to the working tree, not yet committed

> **Measurement notes**
> - The "before" column is taken from the previous report on `09fb10b` (same machine, same flags). "After" values are from a fresh run on the current working tree.
> - Google Benchmark cannot read `hw.cpufrequency` or set thread affinity on this machine, so its reported clock metadata is approximate; wall-time measurements use the steady clock.
> - Absolute numbers vary by roughly 5–10% between runs depending on system load. Small differences below that range should be treated as noise.

## 1. What changed

The sampling profile of the previous round put almost all regex matching time in
`Expander::add()` (epsilon-closure expansion), with additional cost in
`scratch.seen.assign()` and the separate consuming/carried pass. The matcher was
restructured as follows:

1. **Persistent visit stamp.** `seen` is no longer zeroed with `assign()` on every
   search. A monotonic 32-bit stamp in `thread_local` scratch is reused across calls;
   the array is only grown (new entries zero-initialised) or cleared on a 32-bit
   wraparound. This removes the per-search `O(instructions)` memset.
2. **Inline closure stack.** The epsilon-closure work stack uses a 64-entry inline
   buffer with the existing vector as overflow, avoiding heap-vector operations for
   typical patterns. No per-call allocation is introduced: the overflow vector and
   other scratch buffers are pre-reserved once inside `regex_search_impl`.
3. **Tail-chained jumps and direct consuming checks.** `jump` instructions are
   followed in place without a push/pop, `split` pushes only branch `b` while
   continuing on `a`, and consuming instructions are tested against the next code
   point during closure expansion, writing accepted successor states directly into
   `next_carried`. This removes the intermediate `consuming` list and a second pass
   over all consuming states per input position.
4. **Match early exit.** Once the closure reaches `match`, expansion stops and the
   remaining work for that position is skipped.
5. **Single-pass ASCII decode.** ASCII bytes are pushed as code points directly;
   only non-ASCII bytes take the UTF-8 decoder. (A two-pass `resize`-and-fill
   variant was tried first and regressed short-input cases, so it was replaced by the
   single-pass loop.)
6. **Pre-sized scratch buffers.** `carried` and `next_carried` are reserved to the
   program size so matching stays allocation-free after the first call.

No public API, schema semantics, error status, or compiled-program format changed.
All optimizations stay inside the existing Thompson NFA simulation, so the
linear-time `O(code points * instructions)` guarantee is preserved.

## 2. Regex engine results

| Benchmark | Before (median) | After (median) | Change | Allocs / Bytes (after) |
|---|---:|---:|---:|---:|
| `Ecma262TableMatch` (4 patterns) | 174 ns | **163 ns** | ~1.07× faster | — |
| `Ecma262ByteClassMatch` | 95.7 ns | **94.7 ns** (CPU 88.3 ns) | ~1.01–1.08× | — |
| `Ecma262UnicodePropertyMatch` | 269 ns | **235 ns** | ~1.14× faster | — |
| `Ecma262UnicodePropertyReject` | 96.7 ns | **75.7 ns** | ~1.28× faster | — |
| `Ecma262CatastrophicHarsh/1024` | 172 µs | **112 µs** | ~1.54× faster | — |
| `Ecma262CatastrophicHarsh/8192` | 1.37 ms | **0.895 ms** | ~1.53× faster | — |
| `Ecma262CatastrophicHarsh/65536` | 11.09 ms | **7.22 ms** | ~1.54× faster | — |
| `Ecma262CatastrophicBacktracking/65536` | 8.81 ms | **5.64 ms** | ~1.56× faster | — |
| `Ecma262UnanchoredFailure/4096` | 97.5 µs | **75.2 µs** | ~1.30× faster | — |
| `Ecma262UnanchoredFailure/16384` | 391 µs | **298 µs** | ~1.31× faster | — |
| `Ecma262UnanchoredFailure/65536` | 1.56 ms | **1.23 ms** | ~1.27× faster | — |
| `ValidateEcma262Uncompiled` | 1,063 ns | **825–855 ns** | ~1.25–1.29× faster | 0 / 0 |
| `ValidateEcma262Precompiled` | 1,156 ns | **927–951 ns** | ~1.22–1.25× faster | 0 / 0 |
| `ValidateEcma262UnicodePrecompiled` | 516 ns | **464 ns** | ~1.11× faster | 0 / 0 |
| `Ecma262CompileTable` | 3,476 ns | **3,467 ns** | unchanged | 105 / 6.98 KB |
| `Ecma262PerCallCompileAndMatch` | 793 ns | **790 ns** | unchanged | 22 / 1.32 KB |

### Pattern-validation hot paths (main suite)

| Benchmark | Before | After | Change |
|---|---:|---:|---:|
| `ValidatePatternUncompiled/threads:1` | 899 ns | **696 ns** | ~1.29× faster |
| `ValidatePatternPrecompiled/threads:1` | 936 ns | **728 ns** | ~1.29× faster |
| `ValidatePatternUncompiled/threads:4` | 1,120 ns | **768 ns** | ~1.46× faster |
| `ValidatePatternPrecompiled/threads:4` | 1,193 ns | **795 ns** | ~1.50× faster |
| `ValidateBuiltinPatternFields/32` | 3,268 ns | **3,081 ns** | ~1.06× faster |

### Linear scaling on adversarial inputs

| Case | Input size | Before normalized | After normalized |
|---|---:|---:|---:|
| `Ecma262CatastrophicHarsh` | 1,024 / 8,192 / 65,536 | 168–169 ns/char | **109–110 ns/char** |
| `Ecma262CatastrophicBacktracking` | 65,536 | 134 ns/char | **86 ns/char** |
| `Ecma262UnanchoredFailure` | 4,096 / 16,384 / 65,536 | 23.8–23.9 ns/char | **18.3–18.8 ns/char** |

The adversarial cases remain linear: 8× input still costs ~8× time, with a 1.5×
lower constant factor. Very short matches are now limited by per-call overhead
rather than closure work, so the byte-class case is roughly flat while
property-class and schema-validation cases improve clearly.

## 3. Other suites (regression check)

Hot paths outside regex matching are unchanged within noise and remain
zero-allocation:

| Benchmark | Previous report | After |
|---|---:|---:|
| `ValidateSmallObject` | 157 ns | 157 ns |
| `Validate32PropsObject` | 1,099 ns | 1,112 ns |
| `DecodeStaticBindings` | 116 ns | 116 ns |
| `DecodeDynamicBindings` | 124 ns | 123 ns |
| `OpenApiDecodeRequestStatic` | 369 ns | 372 ns |
| `OpenApiDecodeRequestDynamic` | 377 ns | 384 ns |

Concurrency scaling (median wall time per operation, 3 repetitions):

| Benchmark | 1 thread | 2 threads | 4 threads | 8 threads |
|---|---:|---:|---:|---:|
| `ConcurrentPatternMatch` (before) | 82.3 ns | 90.0 ns | 131 ns | 294 ns |
| `ConcurrentPatternMatch` (after) | **75.3 ns** | **76.9 ns** | **88.2 ns** | **166 ns** |
| `ConcurrentValidateValid` | 1,120 ns | 1,138 ns | 1,195 ns | 1,903 ns |
| `ConcurrentDecodeStatic` | 625 ns | 812 ns | 676 ns | 1,026 ns |
| `ConcurrentOpenApiDecode` | 1,393 ns | 1,556 ns | 1,432 ns | 2,079 ns |

The per-thread scratch layout is unchanged (all state remains `thread_local`), so
shared `CompiledSchema` / `CompiledTable` objects stay read-only and thread-safe.

## 4. Verification

- `ctest`: **26/26 test targets passed** (including regex, ECMA-262 regex schema,
  OpenAPI, fuzz-derived edge-case and audit targets).
- JSON Schema 2020-12 conformance suite: **1,984 tests passed, 0 failed**
  (2,310 total, remainder skipped as before).
- `git diff --check`: clean.

## 5. Remaining opportunities after P0-1

1. **Closure expansion is still the dominant cost** (sampling after the change
   still puts ~85% of `CatastrophicHarsh` time in `Expander::add`). A further
   step would be a bitset-based NFA step or precomputed epsilon closures for
   assertion-free programs; both are larger changes with more semantic risk.
2. **Regex compilation allocations** (105 allocs / 6.98 KB per table) are untouched
   and remain the next P1 candidate.
3. **Validation fixed overhead (P0-2)** is next on the plan: skip cycle-detection
   bookkeeping for non-recursive schemas, reduce per-member push/pop work, and trim
   `check` / `check_node` call overhead.

## 6. Reproduction

```sh
cmake -S . -B build-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DOASCPP_BUILD_BENCHMARKS=ON \
  -DOASCPP_BUILD_TESTS=OFF \
  -DOASCPP_BUILD_EXAMPLES=OFF
cmake --build build-release -j

./build-release/benchmarks/oascpp_benchmarks \
  --benchmark_filter='-StdCatastrophic' \
  --benchmark_min_time=0.3s \
  --benchmark_repetitions=3 \
  --benchmark_report_aggregates_only=true

./build-release/benchmarks/oascpp_regex_benchmarks \
  --benchmark_filter='-StdCatastrophic' \
  --benchmark_min_time=0.2s \
  --benchmark_repetitions=3 \
  --benchmark_report_aggregates_only=true
```
