# oascpp Validation Hot-Path Optimization Report (P0-2)

- **Baseline:** P0-1 regex matcher optimization on top of `09fb10b` (working tree before this round matches `docs/benchmark/regex-matcher-optimization.md`)
- **Change scope:** validation core, compiler graph analysis, `ValueView` inline predicates, `SmallVector` initialization
- **Date:** 2026-12-26
- **Build:** Release, C++17, CMake/Ninja, Apple Clang 17.0.0
- **Platform:** Apple M2, 8 cores (4 performance + 4 efficiency), macOS 27.3
- **Tool:** Google Benchmark; 3 repetitions per case, median reported
- **Sample duration:** 0.3 s minimum per case for the main suite, 0.2 s for the regex suite
- **Status:** changes applied to the working tree, not yet committed

> **Measurement notes**
> - "Before" values are from the previous report on the same machine and build configuration; "after" values are from a fresh run on the current working tree.
> - Google Benchmark cannot read `hw.cpufrequency` or set thread affinity on this machine, so its reported clock metadata is approximate.
> - Absolute numbers vary by roughly 5–10% between runs depending on system load.

## 1. What changed

Sampling of `ValidateSmallObject`, `Validate32PropsObject` and the OpenAPI
request path showed the remaining cost was per-node/per-member fixed work rather
than property lookup. This round removes the parts that do not depend on the
instance:

1. **Compile-time recursive-node marking.** `SchemaCompiler::mark_recursive_nodes()`
   runs once at `finish()` and computes, with Kahn peeling over the schema graph,
   which nodes can be revisited on one instance path (nodes on or downstream of a
   graph cycle). Those nodes get `schema_flag_may_repeat`; all other nodes skip the
   `active_` push / linear scan / pop in `ValidationRun::check()`. Graphs that use
   dynamic dispatch are conservatively marked fully recursive, and
   `resolve_dynamic_ref()` keeps its original behavior.
2. **Skip dynamic-scope maintenance when unused.** `CompiledSchema` records whether
   any node uses dynamic dispatch; runs without dynamic dispatch no longer read or
   update `dynamic_scope_` on every node.
3. **Run-invariant predicates cached once.** `collect_annotations`,
   `collect_access_annotations` and dynamic-scope tracking are computed in the
   `ValidationRun` constructor instead of re-reading options and graph flags at
   every node and member. `check_node` also skips annotation emission entirely when
   the node has no annotations.
4. **Cheaper access-mode window.** `check_member` no longer reads
   `annotations_.size()` or branches on annotation collection unless access mode is
   actually collecting readOnly/writeOnly markers.
5. **Inline `ValueView` predicates.** `valid()`, `type()`, `node()`,
   `as_boolean()`, `as_string()`, `key()` and `size()` are now defined in
   `include/oascpp/value.hpp`. Profiles showed `ValueView::valid()` / `node()` as
   repeated cross-TU calls inside `type_matches` and every scalar check.
6. **No zero-fill of inline stack storage.** `SmallVector` no longer
   value-initialises its inline array on construction; elements are only read below
   `size_`, and `ValidationRun` constructs four inline stacks per validation call.

No validation result, diagnostic path, annotation behavior, or schema semantics
changed.

## 2. Validation and decode results

| Benchmark | Before | After | Change | Allocs / Bytes (after) |
|---|---:|---:|---:|---:|
| `ValidateSmallObject` | 157 ns | **142 ns** | ~1.11× faster | 0 / 0 |
| `Validate32PropsObject` | 1,112 ns | **942 ns** | ~1.18× faster | 0 / 0 |
| `ValidatePatternUncompiled/threads:1` | 696 ns | **658 ns** | ~1.06× faster | 0 / 0 |
| `ValidatePatternPrecompiled/threads:1` | 728 ns | **700 ns** | ~1.04× faster | 0 / 0 |
| `ValidatePatternUncompiled/threads:4` | 768 ns | **741 ns** | ~1.04× faster | — |
| `ValidatePatternPrecompiled/threads:4` | 795 ns | **765 ns** | ~1.04× faster | — |
| `DecodeStaticBindings` | 116 ns | **90.3 ns** | ~1.28× faster | 0 / 0 |
| `DecodeDynamicBindings` | 123 ns | **109 ns** | ~1.13× faster | 0 / 0 |
| `OpenApiDecodeRequestStatic` | 372 ns | **298 ns** | ~1.25× faster | 0 / 0 |
| `OpenApiDecodeRequestDynamic` | 384 ns | **316 ns** | ~1.22× faster | 0 / 0 |
| `ValidateBuiltinPatternFields/1` | 123 ns | **115 ns** | ~1.07× faster | — |
| `ValidateBuiltinPatternFields/32` | 3,081 ns | **3,013 ns** | ~1.02× faster | — |
| `ValidateEcma262Uncompiled` | 825 ns | **812–823 ns** | flat / slight gain | 0 / 0 |
| `ValidateEcma262Precompiled` | 927 ns | **898 ns** | ~1.03× faster | 0 / 0 |
| `ValidateEcma262UnicodePrecompiled` | 464 ns | **433 ns** | ~1.07× faster | 0 / 0 |

The decode benchmarks benefited mainly from inlining `ValueView` predicates; the
OpenAPI request path now runs in **~300 ns** including schema validation.

## 3. Concurrency scaling

Median wall time per operation, 3 repetitions:

| Benchmark | 1 thread | 2 threads | 4 threads | 8 threads |
|---|---:|---:|---:|---:|
| `ConcurrentValidateValid` (before) | 1,120 ns | 1,138 ns | 1,195 ns | 1,903 ns |
| `ConcurrentValidateValid` (after) | **958 ns** | **975 ns** | **1,044 ns** | **1,672 ns** |
| `ConcurrentValidateInvalid` (before) | 1,360 ns | 1,633 ns | 1,578 ns | 2,562 ns |
| `ConcurrentValidateInvalid` (after) | **1,184 ns** | **1,490 ns** | **1,566 ns** | **2,616 ns** |
| `ConcurrentDecodeStatic` (before) | 625 ns | 812 ns | 676 ns | 1,026 ns |
| `ConcurrentDecodeStatic` (after) | **541 ns** | **736 ns** | **600 ns** | **931 ns** |
| `ConcurrentOpenApiDecode` (before) | 1,393 ns | 1,556 ns | 1,432 ns | 2,079 ns |
| `ConcurrentOpenApiDecode` (after) | **1,179 ns** | **1,355 ns** | **1,199 ns** | **1,861 ns** |

The shared-schema read-only model is unchanged; improvements carry over to
multi-thread runs, with 8-thread patterns still dominated by scheduler and
efficiency-core noise.

## 4. Regex suite regression check

The P0-1 matcher gains are preserved; no regression beyond normal run-to-run
noise (compare `docs/benchmark/regex-matcher-optimization.md`):

| Benchmark | P0-1 report | After P0-2 |
|---|---:|---:|
| `Ecma262TableMatch` | 163 ns | 166–169 ns |
| `Ecma262ByteClassMatch` | 94.7 ns | 86.9 ns |
| `Ecma262UnicodePropertyMatch` | 235 ns | 235 ns |
| `Ecma262CatastrophicHarsh/65536` | 7.22 ms | 7.08 ms |
| `Ecma262UnanchoredFailure/65536` | 1.23 ms | 1.19 ms |
| `Ecma262CompileTable` | 3,467 ns | 3,525 ns (same 105 allocs) |

The compile-time recursive-node pass adds O(V + E) work to schema compilation
only; the regex compile benchmark does not compile schemas and is unchanged.

## 5. Verification

- `ctest`: **26/26 test targets passed**.
- JSON Schema 2020-12 conformance suite: **1,984 tests passed, 0 failed**
  (2,310 total, remainder skipped as before).
- Recursive schemas, `$dynamicRef` dispatch, annotations and access-mode tests are
  included in the existing test suite and all pass.

## 6. Remaining opportunities

1. **`check_object` local vectors** — the three `std::vector<std::string_view>`
   locators are still constructed unconditionally; scoping them to `collecting`
   is a small follow-up (P1-1).
2. **Regex compilation allocations** — still 105 allocs / 6.98 KB per table (P1-2).
3. **Further validation fixed cost** — `schema_stack_` and `instance_tokens_`
   are still pushed/popped per node/member; lazy materialisation would require
   reworking error-path construction and is a larger change.
4. **Benchmark coverage** — schema compilation, long arrays/strings, error paths
   and format validation are still not benchmarked (P2-2).

## 7. Reproduction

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
