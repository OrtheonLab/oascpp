# P2-2 Benchmark Suite Final Report

- **Branch:** `perf/benchmark-suite-p2-2` (based on `main` at `9d6afd5`)
- **Measured at:** `34af848` (after the benchmark-suite baseline commit `37b367e` and seven optimization commits)
- **Date:** 2026-12-26
- **Build:** Release, C++17, CMake/Ninja, Apple Clang 21.0.0
- **Platform:** Apple M2, 8 cores (4 performance + 4 efficiency), arm64, macOS 27.3
- **Tool:** Google Benchmark; 3 repetitions / median for the main and regex suites, 5 repetitions / median for the concurrency group
- **Sample duration:** 0.3 s minimum per case (main suite), 0.2 s (regex suite), 0.5 s (concurrency group)

## Measurement notes

- The final run used the same filters, sample durations and repetition counts as the baseline. All three runs exited 0 with identical benchmark names: 167 main-suite cases, 24 concurrency cases and 34 regex-suite cases.
- Measurements use the steady clock; Google Benchmark cannot query `hw.cpufrequency` or set thread affinity on this machine. Unchanged hot paths show roughly 5–10% run-to-run noise, so timing-only differences in that range are not attributed to the optimizations.
- **Allocation scope:** `allocs/op` and `bytes/op` come from the shared benchmark allocation counter, covering every C++ `operator new/delete` variant. Direct `malloc/realloc/posix_memalign` calls and allocations inside third-party C libraries are not counted. Multi-threaded rows skip allocation counters.
- `BM_OpenApiCompile` still includes one `ParsedDocument` copy by value in its timed region. `BM_OpenApiDocumentCopy/32` measured 0.91 µs in the final run (0.69 µs in baseline; a sub-microsecond row with the same 4 allocations / 36.6 KB). Even using the final value, the copy is under 1% of compile time.
- Regex filters exclude the same catastrophic rows as baseline. Setup assertions remain enabled for every benchmark.
- Leak/ownership and benchmark semantics are unchanged: every optimization preserves the public API and validation behavior.

## Optimization commits

Incremental measurements recorded when each commit was authored; the combined final results are in the sections below.

| Commit | Change | Measured effect at commit time |
|---|---|---|
| `170f0d1` | Reserve schema property and dependent entry vectors | `CompileSchemaProperties/128` 470→463 allocs; `Refs/128` 1,628→1,621; `Patterns/128` 2,939→2,932 |
| `f945aa4` | Pre-size annotation name lists; maintain unevaluated bookkeeping only when needed | `ValidateUnevaluatedProperties/8` 953 ns/10 allocs→821 ns/5; `/32` 2.61 µs/14→2.41 µs/5 |
| `bcfb867` | Store element indexes in 16-byte uniqueItems hash slots | `ValidateArrayUniqueItems/4096` 262,144→131,072 bytes/op; allocations unchanged at 1 |
| `498a1c9` | Pool regex AST children and inline fragment patch lists | `Ecma262CompileTable` 3.46 µs/105 allocs/6.98 KB→2.34 µs/46/5.17 KB; `Ecma262PerCallCompileAndMatch` 769 ns/22→580 ns/11 |
| `8890b3d` | Keep unevaluated tracking lists and short annotation logs inline | `ValidateUnevaluatedProperties/8`→752 ns/2 allocs; `/32`→2.34 µs/2 allocs |
| `350adf8` | Reserve OpenAPI document vectors from source map sizes | `OpenApiCompile/32` 1,413→1,403 allocs; 284.8→273.6 KB |
| `34af848` | Build schema source paths with stack tokens instead of per-node vectors | `CompileSchemaProperties/128` 463→206 allocs; `Refs/128` 1,621→725; `Patterns/128` 1,496→1,240; `Composition/64` 728→408; `OpenApiCompile/32` 1,403→913 allocs, 233.4 KB |

## 1. Hot validation paths

| Benchmark | Baseline | Final | Change |
|---|---:|---:|---:|
| `BM_ValidateSmallObject` | 138.8 ns / 0 allocs | 138.8 ns / 0 allocs | unchanged |
| `BM_Validate32PropsObject` | 916 ns / 0 allocs | 888 ns / 0 allocs | noise |
| `BM_ValidateUnevaluatedProperties/8` | 953 ns / 10 allocs / 800 B | 768 ns / 2 allocs / 256 B | −19.4% time, −80% allocs |
| `BM_ValidateUnevaluatedProperties/32` | 2.61 µs / 14 allocs / 2,144 B | 2.36 µs / 2 allocs / 1,024 B | −9.5% time, −86% allocs |

Core validation, binding decode, OpenAPI request decode, format evaluation and straightforward pattern validation remain zero-allocation. Simple object validation remains unchanged. The remaining two allocations in `unevaluatedProperties` come from the two per-branch `properties` annotation name vectors stored in `AnnotationValue`.

## 2. Array uniqueItems

| Size | Baseline time | Final time | Baseline bytes/op | Final bytes/op | allocs/op |
|---:|---:|---:|---:|---:|---:|
| 16 | 370.6 ns | 363.6 ns | 0 | 0 | 0 |
| 17 | 421.2 ns | 420.3 ns | 2,048 | 1,024 | 1 |
| 32 | 714.6 ns | 711.0 ns | 2,048 | 1,024 | 1 |
| 64 | 1.46 µs | 1.47 µs | 4,096 | 2,048 | 1 |
| 256 | 5.74 µs | 5.70 µs | 16,384 | 8,192 | 1 |
| 1,024 | 23.8 µs | 23.1 µs | 65,536 | 32,768 | 1 |
| 4,096 | 104.6 µs | 103.1 µs | 262,144 | 131,072 | 1 |

Slot memory is halved for every size above the 16-element inline fast path, while allocation count and linear scaling are unchanged. The late-duplicate, object-element and string-element rows show the same byte reduction.

## 3. Error paths, output formats and the flag conclusion

| Output format (32 invalid items) | Baseline | Final | allocs/op | bytes/op |
|---|---:|---:|---:|---:|
| `flag` (arg 0) | 6.05 µs | 5.90 µs | 102 | 15,200 |
| `basic` (arg 1) | 6.09 µs | 5.92 µs | 102 | 15,200 |
| `detailed` (arg 2) | 8.29 µs | 8.09 µs | 108 | 27,296 |

**Correction to the baseline report.** The baseline follow-up "flag output format still builds full error payloads" does **not** describe a defect. `ValidationOptions::output_format` controls annotation and Standard Output Format output; it does not disable diagnostic collection. `validate()` defaults to `flag` and must return a complete `ValidationResult` with all errors (up to `max_errors`), and `evaluate()` on invalid input must also collect those errors. The `flag` and `basic` rows are therefore expected to have nearly identical allocation counts: the difference is annotation-location output, not error storage. Removing error payload construction for `flag` would violate the public contract. No flag-trimming change was made.

The small annotation-log inline storage removed one allocation from the `basic` and `detailed` rows; the flag row's 102 allocations / 15.2 KB are the stored diagnostics (about 3.2 allocations per error). `BM_ValidateErrorCollection` remains 23 / 166 allocations and 2.72 KB / 22.88 KB at 4 / 32 errors, matching the contract.

## 4. Schema compilation

| Benchmark | Baseline | Final (time / allocs / bytes) | Change |
|---|---:|---:|---:|
| `CompileSchemaProperties/4` | 4.83 µs (68 / 10.6 KB) | 4.60 µs (57 / 10.2 KB) | −4.8% time, −16% allocs |
| `CompileSchemaProperties/32` | 26.2 µs (170 / 75.7 KB) | 24.8 µs (100 / 72.8 KB) | −5.6% time, −41% allocs |
| `CompileSchemaProperties/128` | 119 µs (470 / 299 KB) | 114 µs (206 / 288 KB) | −3.9% time, −56% allocs |
| `CompileSchemaRefs/8` | 19.3 µs (160 / 38.8 KB) | 18.0 µs (101 / 36.0 KB) | −6.5% time, −37% allocs |
| `CompileSchemaRefs/32` | 73.4 µs (462 / 150 KB) | 67.6 µs (233 / 139 KB) | −7.9% time, −50% allocs |
| `CompileSchemaRefs/128` | 292 µs (1,628 / 599 KB) | 271 µs (725 / 554 KB) | −7.2% time, −55% allocs |
| `CompileSchemaPatterns/8` | 12.7 µs (241 / 31.3 KB) | 10.6 µs (134 / 26.4 KB) | −16.4% time, −44% allocs |
| `CompileSchemaPatterns/32` | 47.8 µs (785 / 122 KB) | 39.7 µs (364 / 103 KB) | −16.9% time, −54% allocs |
| `CompileSchemaPatterns/128` | 202 µs (2,939 / 500 KB) | 171 µs (1,240 / 409 KB) | −15.2% time, −58% allocs |
| `CompileSchemaComposition/4` | 7.85 µs (100 / 20.6 KB) | 7.43 µs (80 / 19.5 KB) | −5.3% time, −20% allocs |
| `CompileSchemaComposition/16` | 25.5 µs (234 / 78.2 KB) | 23.7 µs (154 / 74.1 KB) | −6.8% time, −34% allocs |
| `CompileSchemaComposition/64` | 94.1 µs (728 / 309 KB) | 87.2 µs (408 / 292 KB) | −7.4% time, −44% allocs |
| `CompileSchemaRecursive` | 4.87 µs (69 / 11.0 KB) | 4.60 µs (56 / 10.2 KB) | −5.7% time, −19% allocs |
| `CompileSchemaInvalid` | 955 ns (28 / 2,372 B) | 979 ns (28 / 2,372 B) | unchanged, noise |
| `CompileSchemaUnresolvedRef` | 1.06 µs (28 / 2,396 B) | 1.07 µs (28 / 2,396 B) | unchanged, noise |

The largest structural change is `SchemaCompiler::source_path()`: it now keeps path tokens in an inline 16-entry stack buffer and reserves the output string once, eliminating per-node vector allocations. Regex-heavy pattern compilation additionally benefits from the regex compiler pooling commit. All shapes still scale linearly, and early invalid/unresolved failures retain their 28-allocation floor.

## 5. Regex compilation and matching

| Benchmark | Baseline | Final | Change |
|---|---:|---:|---:|
| `BM_Ecma262CompileTable` | 3.46 µs / 105 allocs / 6.98 KB | 2.39 µs / 46 allocs / 5.17 KB | −31.0% time, −56% allocs, −26% bytes |
| `BM_StdCompileTable` | 2.04 µs / 66 allocs / 3.44 KB | 2.07 µs / 66 allocs / 3.44 KB | unchanged |
| `BM_Ecma262PerCallCompileAndMatch` | 782 ns / 22 allocs / 1.32 KB | 586 ns / 11 allocs / 1.19 KB | −25.1% time, −50% allocs |
| `BM_StdPerCallCompileAndMatch` | 675 ns / 19 allocs / 904 B | 676 ns / 19 allocs / 904 B | unchanged |
| `BM_Ecma262PerCallMatch` | 3.44 µs | 2.32 µs | −32.5% time |

Regex matching-only rows are stable: `Ecma262TableMatch` 171→168 ns, `UnicodePropertyMatch` 231→232 ns, `UnicodePropertyReject` 74.7→75.5 ns, `ByteClassMatch` 85.7→85.8 ns, `StdByteClassMatch` 2.35→2.30 µs. Catastrophic and unanchored scaling rows remain in the same range with no scaling regression; oascpp validation rows remain zero-allocation. Remaining table-compilation allocations are pattern text copies and compiled program storage.

## 6. OpenAPI, JSON and YAML loading

| Benchmark | Baseline | Final | Change |
|---|---:|---:|---:|
| `OpenApiCompile/1` | 6.25 µs / 94 allocs / 10.4 KB | 5.83 µs / 77 allocs / 9.08 KB | −6.7% time, −18% allocs |
| `OpenApiCompile/8` | 38.1 µs / 416 allocs / 72.2 KB | 34.6 µs / 274 allocs / 58.7 KB | −9.2% time, −34% allocs |
| `OpenApiCompile/32` | 148 µs / 1,445 allocs / 285 KB | 135 µs / 913 allocs / 233 KB | −8.9% time, −37% allocs, −18% bytes |
| `OpenApiDocumentCopy/32` | 694 ns / 4 allocs / 36.6 KB | 906 ns / 4 allocs / 36.6 KB | sub-µs noise, same bytes |
| `LoadOpenApiJson/1` | 11.3 µs / 170 allocs / 14.2 KB | 10.7 µs / 153 allocs / 12.9 KB | −5.3% time, −10% allocs |
| `LoadOpenApiJson/8` | 66.4 µs / 792 allocs / 111 KB | 62.1 µs / 650 allocs / 97.4 KB | −6.4% time, −18% allocs |
| `LoadOpenApiJson/32` | 259 µs / 2,833 allocs / 434 KB | 242 µs / 2,301 allocs / 382 KB | −6.4% time, −19% allocs |
| `LoadOpenApiYaml/1` | 73.3 µs / 653 allocs / 67.7 KB | 72.2 µs / 636 allocs / 66.3 KB | −1.4% time, −3% allocs |
| `LoadOpenApiYaml/8` | 450 µs / 3,655 allocs / 284 KB | 435 µs / 3,513 allocs / 271 KB | −3.2% time, −4% allocs |
| `LoadOpenApiYaml/32` | 1.72 ms / 13,822 allocs / 1.03 MB | 1.67 ms / 13,290 allocs / 981 KB | −2.9% time, −4% allocs |
| `LoadSchemaJson/4` | 8.19 µs / 128 allocs / 16.4 KB | 7.95 µs / 117 allocs / 16.0 KB | −2.9% time, −9% allocs |
| `LoadSchemaJson/32` | 43.5 µs / 406 allocs / 109 KB | 41.5 µs / 336 allocs / 106 KB | −4.5% time, −17% allocs |
| `LoadSchemaJson/128` | 175 µs / 1,286 allocs / 429 KB | 167 µs / 1,022 allocs / 417 KB | −4.5% time, −21% allocs |

`OpenApiCompile` gains come from reserving document vectors by source map size and from removing schema source-path vector allocations. The remaining 913 allocations at 32 paths are mostly schema compilation and object conversion. `ParseOpenApiJson` and `ParseOpenApiYaml` are unchanged (same allocation and byte counts; JSON parse time 108→107 µs, YAML 1.56→1.55 ms at 32 paths), so YAML parsing and its external yaml-cpp allocation profile still dominate load time.

## 7. Concurrency group

Median wall-clock per operation, 5 repetitions (baseline → final):

| Benchmark | 1T | 4T | 8T |
|---|---:|---:|---:|
| `ConcurrentValidateValid` | 948 → 949 ns | 1.05 → 1.04 µs | 1.71 → 1.73 µs |
| `ConcurrentValidateInvalid` | 1.19 → 1.18 µs | 1.43 → 1.44 µs | 2.18 → 2.18 µs |
| `ConcurrentDecodeStatic` | 540 → 531 ns | 582 → 574 ns | 957 → 917 ns |
| `ConcurrentDecodeRuntime` | 611 → 611 ns | 656 → 658 ns | 1.05 → 1.04 µs |
| `ConcurrentOpenApiDecode` | 1.12 → 1.11 µs | 1.21 → 1.19 µs | 1.78 → 1.77 µs |
| `ConcurrentPatternMatch` | 75.9 → 75.6 ns | 89.3 → 90.1 ns | 162 → 175 ns |

All 24 concurrency rows are within scheduler/heterogeneous-core noise (largest delta +7.8% on the 8-thread pattern row). No concurrent benchmark path changed; shared immutable fixture safety remains intact.

## 8. Remaining hotspots and follow-ups

1. **`unevaluatedProperties` inline name lists.** The last 2 allocations per call (256 B at 8 properties, 1,024 B at 32) are the per-branch `std::vector<std::string_view>` name lists stored in annotations. Inline storage or a flat pooled name list inside `AnnotationValue` is the next low-risk step toward zero-allocation validation for this keyword.
2. **Pattern/ref schema compile allocations.** Even after `source_path` and regex pooling, `CompileSchemaPatterns/128` still uses 1,240 allocations / 409 KB and `Refs/128` uses 725 / 554 KB. Remaining costs trace to regex table/program storage and graph text/storage vectors.
3. **OpenAPI compile.** 913 allocations / 233 KB for 32 paths remain, dominated by schema compilation rather than document copying or the OpenAPI wrapper.
4. **Regex table compilation.** 46 allocations per table and 11 per compile+match remain in pattern text, AST/program and fragment storage. Matching-only performance is already stable and zero-allocation.
5. **JSON/YAML parse adapters.** Parse allocations are unchanged (1,392 for 32-path OpenAPI JSON, 12,381 for YAML); large load gains here would require reducing external adapter allocations or changing the parser boundary, not validator changes.
6. **Object scratch vectors.** `check_object` still constructs three empty scratch vectors per call, but they allocate zero bytes when annotation collection is off and could not be shown to affect measured time; no speculative change was made.

## 9. Verification

- Final Release benchmark runs: main 167/167 cases, concurrency 24/24 cases, regex 34/34 cases, all exit 0.
- Final Release test build (`OASCPP_BUILD_TESTS=ON`, `OASCPP_BUILD_CONFORMANCE_TESTS=ON`, benchmarks/examples/fuzzers off): `ctest` 29/29 passed.
- Full Debug build including examples: `ctest` 38/38 passed.
- `oascpp_conformance_tests`: 2,310 tests ran; 1,984 passed, 0 failed (remaining cases skipped as unsupported/optional cases).
- Targeted schema, schema-2020-12, schema-extensions, schema-resources, schema-inspect, error, regex, and OpenAPI document tests passed alongside the full runs.
- All optimization commits remain local on `perf/benchmark-suite-p2-2`; nothing has been pushed or merged.
