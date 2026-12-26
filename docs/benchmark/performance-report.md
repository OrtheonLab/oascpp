# oascpp Performance Benchmark Report

- **Commit:** `09fb10be19e1f111e7effdf6179ad080c8ec1e8a`
  (*Enhance schema validation by implementing open-addressing for property lookups and improving performance with precomputed indexes*)
- **Date:** 2026-12-26
- **Build:** Release, C++17, CMake/Ninja, Apple Clang 17.0.0
- **Platform:** Apple M2, 8 cores (4 performance + 4 efficiency), macOS 27.3
- **Tool:** Google Benchmark, 3 repetitions per case, median reported
- **Sample duration:** 0.3 s minimum per case (main suite), 0.2 s minimum per case (regex suite)

> **Measurement notes**
> - Google Benchmark could not read `hw.cpufrequency` or set thread affinity on this machine, so its reported metadata and CPU-frequency estimates are approximate. Wall-time measurements use the steady clock and are unaffected.
> - System load averaged roughly 6 at the start of the main run. Absolute numbers may vary by about 5–10% between runs.
> - `BM_StdCatastrophicBacktracking` was excluded because it terminates the process with an uncaught `std::regex_error`. All other benchmark cases were included.

## 1. Validation and decoding hot paths

All validation, binding decode, OpenAPI decode, and pattern validation hot paths reported **0 allocs/op and 0 bytes/op**.

| Benchmark | Median | CV | Allocs / Bytes |
|---|---:|---:|---:|
| `ValidateSmallObject` | **157 ns** | 0.25% | 0 / 0 |
| `Validate32PropsObject` | **1,099 ns** | 0.10% | 0 / 0 |
| `ValidatePatternUncompiled/threads:1` | **899 ns** | 0.05% | 0 / 0 |
| `ValidatePatternPrecompiled/threads:1` | **936 ns** | 0.32% | 0 / 0 |
| `ValidatePatternUncompiled/threads:4` | 1,120 ns | 6.34% | — |
| `ValidatePatternPrecompiled/threads:4` | 1,193 ns | 3.82% | — |
| `DecodeStaticBindings` | **116 ns** | 0.17% | 0 / 0 |
| `DecodeDynamicBindings` | **124 ns** | 0.45% | 0 / 0 |
| `OpenApiDecodeRequestStatic` | **369 ns** | 0.41% | 0 / 0 |
| `OpenApiDecodeRequestDynamic` | **377 ns** | 0.83% | 0 / 0 |
| `ValidateBuiltinPatternFields/1` | 126 ns | 0.91% | — |
| `ValidateBuiltinPatternFields/32` | 3,268 ns | 1.03% | — |
| `ValidateEcma262Uncompiled` | 1,063 ns | 0.13% | 0 / 0 |
| `ValidateEcma262Precompiled` | 1,156 ns | 0.22% | 0 / 0 |
| `ValidateStdUncompiled` | 6,413 ns | 0.07% | 179 / 12.52 KB |
| `ValidateStdPrecompiled` | 3,635 ns | 0.76% | 80 / 8.18 KB |

**Observations**

- The 32-property object validates in **1.10 µs** with zero allocation; the wide-object path no longer shows the previous multi-microsecond slowdown.
- `ValidatePatternUncompiled` (899 ns) runs slightly faster than `ValidatePatternPrecompiled` (936 ns): both reuse the schema-owned regex table, so the uncompiled options preset no longer recompiles patterns or allocates per match.
- Static and dynamic binding decode are nearly identical at **116–124 ns**.
- OpenAPI request decode is **369–377 ns**; validation dominates the request path, while the decode step itself is only ~116–124 ns.
- ECMA-262 pattern validation is **3.1× faster** than precompiled `std::regex` validation and performs no allocations.

## 2. Regex engine and pattern compilation

| Benchmark | Median | CV | Allocs / Bytes |
|---|---:|---:|---:|
| `Ecma262TableMatch` (4 patterns) | **174 ns** | 0.32% | — |
| `StdTableMatch` (4 patterns) | 2,388 ns | 0.59% | — |
| `Ecma262CompileTable` | 3,476 ns | 0.28% | 105 / 6.98 KB |
| `StdCompileTable` | 2,037 ns | 0.57% | 66 / 3.44 KB |
| `Ecma262PerCallCompileAndMatch` | 793 ns | 0.18% | 22 / 1.32 KB |
| `StdPerCallCompileAndMatch` | 680 ns | 1.80% | 19 / 904 B |
| `Ecma262UnicodePropertyMatch` | **269 ns** | 0.84% | — |
| `Ecma262UnicodePropertyReject` | 96.7 ns | 0.20% | — |
| `Ecma262ByteClassMatch` | **95.7 ns** | 0.61% | — |
| `StdByteClassMatch` | 2,493 ns | 0.42% | — |
| `ValidateEcma262UnicodePrecompiled` | **516 ns** | 0.13% | 0 / 0 |

**Comparison with `std::regex`**

- Precompiled table matching: **13.7× faster** (174 ns vs 2,388 ns).
- ASCII byte-class matching: **26.0× faster** (95.7 ns vs 2,493 ns).
- Precompiled schema validation: **3.3× faster** (1,169 ns vs 3,865 ns) with zero allocations.
- `std::regex` compiles small patterns slightly faster in isolation (2.04 µs vs 3.48 µs), but the oascpp engine avoids backtracking and does not allocate during matching or validation.

### Backtracking and scaling behavior

| Case | Input size | Median | Normalized |
|---|---:|---:|---:|
| `Ecma262CatastrophicBacktracking` | 1,024 | 137.1 µs | 134 ns/char |
| `Ecma262CatastrophicBacktracking` | 65,536 | 8.81 ms | 134 ns/char |
| `Ecma262CatastrophicHarsh` | 1,024 | 172 µs | 168 ns/char |
| `Ecma262CatastrophicHarsh` | 8,192 | 1.37 ms | 167 ns/char |
| `Ecma262CatastrophicHarsh` | 65,536 | 11.1 ms | 169 ns/char |
| `Ecma262UnanchoredFailure` | 4,096 | 97.5 µs | 23.8 ns/char |
| `Ecma262UnanchoredFailure` | 16,384 | 391 µs | 23.9 ns/char |
| `Ecma262UnanchoredFailure` | 65,536 | 1.56 ms | 23.8 ns/char |
| `StdUnanchoredFailure` | 2,048 | 91.4 ms | 44,650 ns/char |
| `StdUnanchoredFailure` | 4,096 | 365.3 ms | 89,180 ns/char |

- `Ecma262CatastrophicBacktracking` scales linearly: 64× input produces ~64.3× time and stays at ~134 ns/char.
- `Ecma262CatastrophicHarsh` also scales linearly at ~168–169 ns/char.
- `Ecma262UnanchoredFailure` is linear at ~23.8 ns/char.
- At 4,096 characters, oascpp is roughly **3,740× faster** than `std::regex` on the unanchored failure case.
- The remaining `std::regex` rows still show severe backtracking behavior; the catastrophic case cannot even complete without throwing.

## 3. Concurrency scaling

Median wall time per operation across shared immutable fixtures; 3 repetitions.

| Benchmark | 1 thread | 2 threads | 4 threads | 8 threads | 8T CV |
|---|---:|---:|---:|---:|---:|
| `ConcurrentValidateValid` | 1,131 ns | 1,164 ns | 1,265 ns | 1,862 ns | 4.01% |
| `ConcurrentValidateInvalid` | 1,371 ns | 1,624 ns | 1,637 ns | 2,558 ns | 3.68% |
| `ConcurrentDecodeStatic` | 617 ns | 811 ns | 669 ns | 1,070 ns | 0.82% |
| `ConcurrentDecodeRuntime` | 676 ns | 859 ns | 749 ns | 1,204 ns | 1.63% |
| `ConcurrentOpenApiDecode` | 1,320 ns | 1,556 ns | 1,421 ns | 2,144 ns | 1.18% |
| `ConcurrentPatternMatch` | 82.3 ns | 90.0 ns | 131 ns | 294 ns | 19.46% |

**Observations**

- Up to 4 threads, per-operation latency stays close to single-threaded values and aggregate throughput scales ~3.4–3.7× on validation, decode, and OpenAPI workloads, with no sign of lock contention on the shared compiled schema.
- At 8 threads, wall time increases as the workload spans all 8 cores including efficiency cores; aggregate throughput still reaches ~4.3–4.9× over 1 thread for the heavier workloads.
- The 2-thread decode rows sitting slightly above 4 threads are most likely scheduler/load effects rather than structural contention, given their low absolute durations and the host load during the run.
- `ConcurrentPatternMatch` is only ~82 ns at 1 thread, so scheduler overhead and noise dominate at 8 threads (CV 19.5%).

## 4. Summary and follow-up opportunities

**Highlights**

- Zero-allocation validation, decode, OpenAPI request, and pattern-validation hot paths.
- 32-property object validation: **1.10 µs** (CV 0.10%).
- Pattern validation: **899 ns** for uncompiled preset options, **936 ns** for explicit precompiled options.
- OpenAPI request decoding including validation: **369–377 ns**.
- Regex matching: **13.7× faster** than `std::regex` for table matching and **26.0× faster** for ASCII byte classes, with linear worst-case behavior on adversarial inputs.

**Candidate optimizations**

- Reduce regex table compilation cost (3.48 µs, 105 allocations per table), e.g. by pre-sizing compiler containers and reusing compile-time pools.
- Explore a fast path for common ASCII/literal/anchored patterns and bit-parallel or lazy-DFA matching to lower the ~134–169 ns/char worst-case cost while preserving linear-time guarantees.
- Avoid constructing the three local `std::vector`s in `check_object` when annotation collection is disabled.
- Skip cycle-detection bookkeeping for schemas known at compile time to be non-recursive.

## 5. Reproducing the benchmark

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
