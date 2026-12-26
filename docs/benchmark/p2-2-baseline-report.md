# P2-2 Benchmark Suite Baseline Report

- **Branch:** `perf/benchmark-suite-p2-2` (based on `main` at `9d6afd5`)
- **Date:** 2026-12-26
- **Build:** Release, C++17, CMake/Ninja, Apple Clang 21.0.0
- **Platform:** Apple M2, 8 cores (4 performance + 4 efficiency), arm64, macOS 27.3
- **Tool:** Google Benchmark; 3 repetitions / median for the main and regex suites, 5 repetitions / median for the concurrency group
- **Sample duration:** 0.3 s minimum per case (main suite), 0.2 s (regex suite), 0.5 s (concurrency group)

## Measurement notes

- Google Benchmark could not query `hw.cpufrequency` or set thread affinity on this machine. Wall-clock measurements use the steady clock and are unaffected; frequency metadata is approximate.
- System load was about 2.0 at the end of the main run. Treat 5–10% differences between runs as noise.
- Threaded rows call `UseRealTime()` so Google Benchmark reports wall-clock time instead of accumulated CPU time. On this heterogeneous CPU the 8-thread rows are noisier than 1/2/4-thread rows because threads are not pinned; concurrency rows were therefore measured separately with 5 repetitions and a 0.5 s window.
- **Allocation scope:** `allocs/op` and `bytes/op` come from the shared benchmark allocation counter, which overrides every C++ `operator new/delete` variant (scalar, array, nothrow, aligned). It does not count direct `malloc/realloc/posix_memalign` calls or allocator activity inside third-party C libraries. No direct `malloc/calloc/realloc/posix_memalign` calls were found in the library sources. Multi-threaded rows skip allocation counters.
- `BM_OpenApiCompile` passes the `ParsedDocument` by value, so the timed region includes one document copy. `BM_OpenApiDocumentCopy` measures that copy separately (4 allocs / 36.6 KB at 32 paths); the net compile cost is the compile row minus the copy row.
- Regex suite filter excludes `BM_StdCatastrophicFair` (matching the historical `-StdCatastrophic` exclusion). The main suite excludes `BM_StdCatastrophicBacktracking`, which terminates the process with an uncaught `std::regex_error`, and excludes the `Concurrent` group, which is run separately.
- Every benchmark keeps setup assertions that verify fixtures compile, validate or parse as intended before timing starts.

## Reproducing

```sh
cmake -S . -B build-release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DOASCPP_BUILD_BENCHMARKS=ON \
  -DOASCPP_BUILD_TESTS=OFF \
  -DOASCPP_BUILD_EXAMPLES=OFF \
  -DOASCPP_BUILD_FUZZERS=OFF \
  -DOASCPP_REQUIRE_OPTIONAL_DEPS=ON
cmake --build build-release -j8

# Main suite (167 cases)
./build-release/benchmarks/oascpp_benchmarks \
  --benchmark_filter='^BM_(CompileSchema|Decode|Ecma262|Evaluate|Load|OpenApi|Parse|Validate|Validation)' \
  --benchmark_min_time=0.3s \
  --benchmark_repetitions=3 \
  --benchmark_report_aggregates_only=true

# Concurrency group (24 cases)
./build-release/benchmarks/oascpp_benchmarks \
  --benchmark_filter='Concurrent' \
  --benchmark_min_time=0.5s \
  --benchmark_repetitions=5 \
  --benchmark_report_aggregates_only=true

# Regex suite (34 cases)
./build-release/benchmarks/oascpp_regex_benchmarks \
  --benchmark_filter='^BM_(Ecma262|Std(CompileTable|PerCallCompileAndMatch|TableMatch|ByteClassMatch|UnanchoredFailure)|Validate)' \
  --benchmark_min_time=0.2s \
  --benchmark_repetitions=3 \
  --benchmark_report_aggregates_only=true
```

The baseline also built JSON/YAML adapter benchmarks by pointing FetchContent at the existing local dependency sources (`FETCHCONTENT_SOURCE_DIR_BENCHMARK`, `..._YAML-CPP`; nlohmann/json is header-only and resolved by the optional-dependency helper).

## 1. Hot paths and decoding

| Benchmark | Median | allocs/op | bytes/op |
|---|---:|---:|---:|
| `BM_ValidateSmallObject` | 139 ns | 0 | 0 |
| `BM_Validate32PropsObject` | 916 ns | 0 | 0 |
| `BM_ValidatePatternUncompiled` (1T / 4T) | 652 ns / 728 ns | 0 | 0 |
| `BM_ValidatePatternPrecompiled` (1T / 4T) | 727 ns / 766 ns | 0 | 0 |
| `BM_DecodeDynamicBindings` | 107 ns | 0 | 0 |
| `BM_DecodeStaticBindings` | 87.5 ns | 0 | 0 |
| `BM_OpenApiDecodeRequestDynamic` | 310 ns | 0 | 0 |
| `BM_OpenApiDecodeRequestStatic` | 296 ns | 0 | 0 |
| `BM_ValidateBuiltinPattern` | 821 ns | 0 | 0 |
| `BM_ValidateBuiltinPatternFields/1` | 116 ns | 0 | 0 |
| `BM_ValidateBuiltinPatternFields/32` | 2.91 µs | 0 | 0 |
| `BM_ValidateFormatFields` | 335 ns | 0 | 0 |
| `BM_ValidateOneOfBranches/4` / `16` | 422 ns / 1.63 µs | 0 | 0 |
| `BM_ValidateEnumLookup/8` / `32` / `128` | 302 ns / 975 ns / 3.58 µs | 0 | 0 |
| `BM_ValidateRecursiveTree/3` / `5` / `7` | 1.31 µs / 6.48 µs / 28.8 µs | 0 | 0 |
| `BM_ValidateUnevaluatedProperties/8` / `32` | 953 ns / 2.61 µs | 10 / 14 | 800 / 2,144 |

The core validation, binding decode, OpenAPI request decode and straightforward pattern-validation paths remain zero-allocation. `unevaluatedProperties` still allocates bookkeeping vectors per call.

## 2. Arrays and strings

### Array items

| Benchmark | Median | ns/item | allocs/op |
|---|---:|---:|---:|
| `BM_ValidateArrayItems/16` | 380 ns | 23.8 | 0 |
| `BM_ValidateArrayItems/64` | 1.30 µs | 20.4 | 0 |
| `BM_ValidateArrayItems/256` | 5.00 µs | 19.5 | 0 |
| `BM_ValidateArrayItems/1024` | 19.8 µs | 19.3 | 0 |
| `BM_ValidateArrayItems/4096` | 78.9 µs | 19.3 | 0 |
| `BM_ValidateArrayItems/16384` | 315 µs | 19.2 | 0 |
| `BM_ValidateArrayItems/65536` | 1.26 ms | 19.2 | 0 |
| `BM_ValidateArrayItemsInvalid/64` / `1024` / `16384` | 1.43 µs / 19.0 µs / 301 µs | 22.4 / 18.6 / 18.3 | 5 / 5 /5 |

Array-items validation scales linearly at about 19 ns/item and stays allocation-free on the valid path. The invalid path pays a constant 5 allocations / 368 bytes for the single diagnostic regardless of array size.

### Array uniqueItems

| Benchmark | 16 | 64 | 256 | 1024 | 4096 |
|---|---:|---:|---:|---:|---:|
| `BM_ValidateArrayUniqueItems` | 371 ns (0 alloc) | 1.46 µs | 5.74 µs | 23.8 µs | 105 µs |
| `BM_ValidateArrayUniqueItemsLateDuplicate` | 518 ns | 1.61 µs | 5.89 µs | 23.9 µs | — |
| `BM_ValidateArrayUniqueItemsObjects` | 1.58 µs | 6.18 µs | 24.9 µs | 101 µs | — |
| `BM_ValidateArrayUniqueItemsStrings` | 369 ns | 1.36 µs | 5.10 µs | 22.5 µs | — |

- Inline table keeps up to 16 elements allocation-free; from 17 elements upward each validation performs one heap allocation for the open-addressing table (2,048 bytes at 17–32, 4,096 at 64, 65,536 at 1024, 262,144 at 4096 — about 64 bytes per element at capacity).
- All element kinds scale linearly. Object elements cost about 4.4× more than integers because structural hashing walks each object.
- A late duplicate adds the diagnostic cost (4 allocs vs 3 at size 16) but does not change the linear scaling.

### Strings

| Benchmark | 64 | 1,024 | 8,192 | 65,536 | 1,048,576 |
|---|---:|---:|---:|---:|---:|
| `BM_ValidateStringLength` (UTF-8) | 59.7 ns | 337 ns | 2.35 µs | 18.6 µs | 301 µs |
| `BM_ValidateStringAsciiLength` | 50.8 ns | 188 ns | 1.20 µs | 9.28 µs | 148 µs |
| `BM_ValidateStringLengthExceeded` | 449 ns (1024) | — | — | 18.7 µs (65536) | — |

UTF-8 length validation scales linearly at ~0.29 ns/byte; ASCII is ~0.14 ns/byte, roughly 2× faster because it avoids multi-byte decoding. Exceeded-length errors cost 2 allocations / 200 bytes and still scan the whole string.

### Large decode

| Benchmark | Median | allocs/op | bytes/op |
|---|---:|---:|---:|
| `BM_DecodeLargeArray/16` / `64` / `256` | 161 ns / 481 ns / 1.76 µs | 1 / 1 / 1 | 64 / 256 / 1,024 |

One output-buffer allocation per decode, linear in element count.

## 3. Error paths, output formats and diagnostics

| Benchmark | Median | allocs/op | bytes/op |
|---|---:|---:|---:|
| `BM_ValidateErrorCollection/4` / `32` | 1.31 µs / 9.60 µs | 23 / 166 | 2,720 / 22,880 |
| `BM_ValidateErrorMaxErrors/1024/0` | 33.7 µs | 0 | 0 |
| `BM_ValidateErrorMaxErrors/1024/1` | 33.7 µs | 4 | 320 |
| `BM_ValidateErrorMaxErrors/1024/8` | 34.8 µs | 28 | 3,680 |
| `BM_ValidateErrorMaxErrors/1024/100` | 49.5 µs | 308 | 56,800 |
| `BM_ValidateErrorMaxErrors/1024/1000000` | 192 µs | 3,083 | 491,360 |
| `BM_ValidateInvalidOutputFormat/32/flag` | 6.05 µs | 102 | 15,200 |
| `BM_ValidateInvalidOutputFormat/32/basic` | 6.09 µs | 103 | 15,328 |
| `BM_ValidateInvalidOutputFormat/32/detailed` | 8.29 µs | 109 | 27,424 |
| `BM_ValidationErrorCopy` | 51.0 ns | 2 | 240 |
| `BM_ValidationResultCopy/1` / `32` / `256` | 65.3 ns / 1.56 µs / 12.9 µs | 3 / 65 / 513 | 280 / 8,960 / 71,680 |

- Error collection costs about 3 allocations / 300 bytes per diagnostic; capping at 0 errors avoids all of it, and validation work remains ~34 µs even when diagnostics are suppressed.
- `evaluate()` with `flag` output format still allocates ~102 times for 32 invalid items — nearly as much as `basic` — suggesting error message/path storage is built even when the output format should only need a flag. This is a candidate for follow-up.
- `ValidationResult` copy allocates roughly 2 objects per diagnostic (vector + each error's strings) and scales linearly.

### Per-format valid / invalid validation and direct evaluator

| Format | Validate valid | Validate invalid (allocs) | Evaluate valid | Evaluate invalid |
|---|---:|---:|---:|---:|
| date-time | 50.5 ns | 160 ns (3) | 11.1 ns | 7.13 ns |
| email | 64.6 ns | 173 ns (3) | 27.3 ns | 10.1 ns |
| hostname | 60.9 ns | 163 ns (3) | 23.5 ns | 9.95 ns |
| ipv4 | 55.7 ns | 162 ns (3) | 15.0 ns | 9.29 ns |
| ipv6 | 68.6 ns | 166 ns (3) | 33.1 ns | 13.1 ns |
| uuid | 71.6 ns | 184 ns (3) | 33.0 ns | 35.2 ns |
| uri | 129 ns | 171 ns (3) | 90.8 ns | 19.6 ns |
| uri-reference | 105 ns | 188 ns (3) | 66.6 ns | 35.7 ns |
| duration | 58.3 ns | 157 ns (3) | 20.7 ns | 6.80 ns |

Direct `evaluate_string_format` calls are zero-allocation for every format; the 3 allocations on invalid validation rows are error diagnostics, identical across formats.

## 4. Schema compilation

| Benchmark | Median | allocs/op | bytes/op |
|---|---:|---:|---:|
| `BM_CompileSchemaProperties/4` / `32` / `128` | 4.83 µs / 26.2 µs / 119 µs | 68 / 170 / 470 | 10.6 KB / 75.7 KB / 299 KB |
| `BM_CompileSchemaRefs/8` / `32` / `128` | 19.3 µs / 73.4 µs / 292 µs | 160 / 462 / 1,628 | 38.8 KB / 150 KB / 599 KB |
| `BM_CompileSchemaPatterns/8` / `32` / `128` | 12.7 µs / 47.8 µs / 202 µs | 241 / 785 / 2,939 | 31.3 KB / 122 KB / 500 KB |
| `BM_CompileSchemaComposition/4` / `16` / `64` | 7.85 µs / 25.5 µs / 94.1 µs | 100 / 234 / 728 | 20.6 KB / 78.2 KB / 309 KB |
| `BM_CompileSchemaRecursive` | 4.88 µs | 69 | 11.0 KB |
| `BM_CompileSchemaInvalid` | 955 ns | 28 | 2,372 |
| `BM_CompileSchemaUnresolvedRef` | 1.06 µs | 28 | 2,396 |

All shapes scale linearly. Patterns cost ~23 allocs per pattern (regex program tables), refs ~12 per ref, properties ~3.6 per property. Early failure (invalid schema or unresolved ref) stops at 28 allocations / ~2.4 KB.

## 5. OpenAPI, JSON and YAML loading

| Benchmark | Median | allocs/op | bytes/op |
|---|---:|---:|---:|
| `BM_OpenApiCompile/1` / `8` / `32` | 6.25 µs / 38.1 µs / 148 µs | 94 / 416 / 1,445 | 10.4 KB / 72.2 KB / 285 KB |
| `BM_OpenApiDocumentCopy/1` / `8` / `32` | 87.5 ns / 182 ns / 694 ns | 3 / 3 / 4 | 1.53 KB / 9.37 KB / 36.6 KB |
| `BM_ParseOpenApiJson/1` / `8` / `32` | 4.76 µs / 27.3 µs / 108 µs | 79 / 379 / 1,392 | 5.31 KB / 48.0 KB / 185 KB |
| `BM_LoadOpenApiJson/1` / `8` / `32` | 11.3 µs / 66.4 µs / 259 µs | 170 / 792 / 2,833 | 14.2 KB / 111 KB / 434 KB |
| `BM_LoadSchemaJson/4` / `32` / `128` | 8.19 µs / 43.5 µs / 175 µs | 128 / 406 / 1,286 | 16.4 KB / 109 KB / 429 KB |
| `BM_ParseOpenApiYaml/1` / `8` / `32` | 67.6 µs / 407 µs / 1.56 ms | 562 / 3,242 / 12,381 | 58.7 KB / 221 KB / 784 KB |
| `BM_LoadOpenApiYaml/1` / `8` / `32` | 73.3 µs / 450 µs / 1.72 ms | 653 / 3,655 / 13,822 | 67.7 KB / 284 KB / 1.03 MB |

- OpenAPI compile is the dominant compile-stage cost: 148 µs / 1,445 allocs for 32 paths and schemas. The document copy is only 694 ns (0.5%), so nearly all of the cost is conversion and validation work inside `Document::compile`.
- `load_openapi` on JSON costs about 2.4× parse alone (259 µs vs 108 µs at 32 paths) and roughly equals parse + compile + adapters. YAML parse is ~14× slower than JSON parse with ~9× the allocations (yaml-cpp event/DOM construction), and YAML load adds about 10% over parse.
- `LoadSchemaJson/128` is 175 µs with 1,286 allocations, matching the pattern-compilation tail of schema compilation.

## 6. Regex suite

| Benchmark | Median | allocs/op | bytes/op |
|---|---:|---:|---:|
| `BM_Ecma262CompileTable` | 3.46 µs | 105 | 6,980 |
| `BM_StdCompileTable` | 2.04 µs | 66 | 3,440 |
| `BM_Ecma262PerCallCompileAndMatch` | 783 ns | 22 | 1,320 |
| `BM_StdPerCallCompileAndMatch` | 676 ns | 19 | 904 |
| `BM_Ecma262TableMatch` | 171 ns | — | — |
| `BM_StdTableMatch` | 2.29 µs | — | — |
| `BM_Ecma262UnicodePropertyMatch` | 231 ns | — | — |
| `BM_Ecma262UnicodePropertyReject` | 74.7 ns | — | — |
| `BM_Ecma262ByteClassMatch` | 85.7 ns | — | — |
| `BM_StdByteClassMatch` | 2.35 µs | — | — |
| `BM_ValidateEcma262Uncompiled` | 798 ns | 0 | 0 |
| `BM_ValidateEcma262Precompiled` | 902 ns | 0 | 0 |
| `BM_ValidateEcma262UnicodePrecompiled` | 418 ns | 0 | 0 |
| `BM_ValidateStdUncompiled` | 6.57 µs | 179 | 12.5 KB |
| `BM_ValidateStdPrecompiled` | 3.81 µs | 80 | 8.18 KB |

| Scaling case | Inputs | Median |
|---|---|---:|
| `BM_Ecma262CatastrophicFair` | 8 / 12 / 16 | 0.635 / 0.920 / 1.21 µs |
| `BM_Ecma262CatastrophicHarsh` | 1024 / 8192 / 65536 | 109 / 871 / 6,943 µs |
| `BM_Ecma262UnanchoredFailure` | 4096 / 16384 / 65536 | 73.1 / 293 / 1,170 µs |
| `BM_StdUnanchoredFailure` | 2048 / 4096 | 92.0 ms / 368 ms |
| `BM_ValidateStdPrecompiledThreads` | 1T / 2T / 4T / 8T | 3.62 / 7.00 / 4.89 / 6.59 µs |
| `BM_ValidateEcma262PrecompiledThreads` | 1T / 2T / 4T / 8T | 896 ns / 923 ns / 986 ns / 1.56 µs |

- oascpp regex matching remains linear at ~106–134 ns/char on harsh catastrophic inputs and ~17.8 ns/char on unanchored failure; `std::regex` takes 368 ms at 4,096 chars (~3,750× slower).
- Regex table compilation reports 105 allocations / 6.98 KB per table, with per-call compile+match at 22 allocations / 1.32 KB.
- oascpp validation rows are zero-allocation when compiled; std::regex rows pay 80–179 allocations inside `std::regex`.

## 7. Concurrency group

Median wall-clock per operation, 5 repetitions, shared immutable fixtures:

| Benchmark | 1T | 2T | 4T | 8T | 4T throughput | 8T throughput |
|---|---:|---:|---:|---:|---:|---:|
| `ConcurrentValidateValid` | 948 ns | 990 ns | 1.05 µs | 1.71 µs | 3.63× | 4.43× |
| `ConcurrentValidateInvalid` | 1.19 µs | 1.48 µs | 1.43 µs | 2.18 µs | 3.33× | 4.37× |
| `ConcurrentDecodeStatic` | 540 ns | 725 ns | 582 ns | 957 ns | 3.71× | 4.52× |
| `ConcurrentDecodeRuntime` | 611 ns | 769 ns | 656 ns | 1.05 µs | 3.72× | 4.67× |
| `ConcurrentOpenApiDecode` | 1.12 µs | 1.34 µs | 1.21 µs | 1.78 µs | 3.73× | 5.04× |
| `ConcurrentPatternMatch` | 75.9 ns | 77.9 ns | 89.3 ns | 162 ns | 3.40× | 3.74× |

Up to 4 threads per-operation latency stays close to single-thread; aggregate throughput scales 3.3–3.7×. At 8 threads wall time rises because work lands on all 8 cores including efficiency cores; aggregate throughput still reaches 4.4–5.0× for the heavier workloads. Pattern matching at ~76 ns is scheduler-noise dominated beyond 4 threads.

## 8. Baseline conclusions and follow-up candidates

**Healthy baseline**

- Core hot paths (simple/wide object validation, binding decode, OpenAPI request decode, pattern validation, format evaluation) are zero-allocation and sub-microsecond to low-microsecond.
- Array items, uniqueItems, string length, large-array decode, schema compilation and OpenAPI parse/load all scale linearly across the tested ranges.
- Allocation totals trace cleanly to specific features: uniqueItems hash tables (1 alloc), diagnostics (~3 allocs per error), result copies, schema/OpenAPI conversion, and external adapter parsing.

**Follow-up candidates to investigate in separate commits**

1. **Flag output format still builds full error payloads.** `BM_ValidateInvalidOutputFormat/32/flag` reports 102 allocs / 15.2 KB, almost identical to `basic` (103 allocs). A flag-only result should not need per-error message/cause strings; trimming diagnostic construction for `OutputFormat::flag` is the clearest optimization target.
2. **`unevaluatedProperties` allocates per validation.** 10–14 allocations for 8–32 properties comes from per-call name-tracking vectors; reusing inline storage or avoiding vector growth when no allocations are needed could bring this hot path to zero (or near-zero) allocations.
3. **OpenAPI compile allocation pressure.** 1,445 allocs / 285 KB at 32 paths is the largest compile-stage footprint measured. Document copy is negligible (0.5%), so reducing temporary strings/vectors inside conversion would matter more than API ownership.
4. **Regex table compilation.** 105 allocations / 6.98 KB per table and 22 allocations per compile+match remain, matching the historical candidate to pre-size compiler containers or reuse compile buffers.
5. **`uniqueItems` table footprint.** One allocation is acceptable, but 64 bytes per element at capacity is large for large arrays; a smaller slot representation or adaptive load factor could cut peak memory and allocator work at 1024–4096 elements while preserving the 16-element inline fast path.
6. **Object validation scratch vectors.** `check_object` constructs three `std::vector<std::string_view>` per call even when annotation collection is off; they stay empty (zero alloc) in the simple cases but can be skipped/lazily created to reduce fixed overhead on 32-property validation.

No correctness or superlinear scaling defects were found in the baseline. Items 1–2 are the lowest-risk user-visible wins; items 3–6 are larger or more invasive and should each be validated against the full benchmark suite and test/conformance runs.
