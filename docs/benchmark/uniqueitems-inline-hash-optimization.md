# uniqueItems Inline Open-Addressed Hash Optimization

- **Branch:** `perf/validation-regex-optimization`
- **Date:** 2026-12-26
- **Platform:** Apple M2, 8 cores, macOS 27.3, Apple Clang 17
- **Build:** Release, Google Benchmark, median of 3 repetitions
- **Prior analysis:** `docs/benchmark/uniqueitems-threshold-analysis.md`

## 1. Change

`ValidationRun::check_array` in
`src/schema/detail/validator_number_string_array.cpp` previously split
`uniqueItems` on element count:

- `size <= 16`: pairwise `deep_equal` (O(n^2), zero allocations)
- `size > 16`: `std::unordered_set` with `reserve(size)` (O(n) expected,
  `n + 1` heap allocations per validation)

Both branches are replaced by `has_duplicate_array_items`:

- `count == 2` continues to use one direct `deep_equal` call, which is still
  cheaper than hashing at that size.
- Otherwise a single open-addressed table with 32 inline slots (power of two,
  50% load factor) handles up to 16 items with **zero heap allocations**.
- Arrays larger than 16 items grow to one power-of-two `std::vector` table
  (`>= 2 * count`), so the `n + 1` allocations become **one allocation**.
- Each slot stores the 64-bit structural hash and probes linearly; `deep_equal`
  runs only when the stored hash matches. Number hashing retains the existing
  canonicalization (`1 == 1.0`, `-0.0 == 0`), so cross-type JSON equality and
  collision handling are unchanged.
- The table is local to each `check_array` call, so nested arrays with
  `uniqueItems` remain reentrant.

The obsolete `UniqueItemHash` helper and `<unordered_set>` include were removed.

## 2. Benchmark coverage

`benchmarks/bench_scenarios.cpp`:

- `BM_ValidateArrayUniqueItems` now covers `2, 4, 8, 16, 17, 32, 64, 256`
  distinct integers (previously `16, 64, 256`).
- New `BM_ValidateArrayUniqueItemsLateDuplicate` covers `16, 64, 256` items
  where the last element duplicates the first, measuring the early-exit error
  path across both table sizes.

## 3. Results

Scenario benchmark before (pairwise / unordered_set) vs after (inline table):

| Benchmark | Before | After | Speedup |
|---|---:|---:|---:|
| `BM_ValidateArrayUniqueItems/16` | 6,716 ns | 385 ns | 17.4× |
| `BM_ValidateArrayUniqueItems/64` | 2,912 ns | 1,454 ns | 2.0× |
| `BM_ValidateArrayUniqueItems/256` | 11,768 ns | 5,773 ns | 2.0× |

New coverage (after):

| Benchmark | Median |
|---|---:|
| `BM_ValidateArrayUniqueItems/2` | 95.4 ns |
| `BM_ValidateArrayUniqueItems/4` | 125 ns |
| `BM_ValidateArrayUniqueItems/8` | 211 ns |
| `BM_ValidateArrayUniqueItems/16` | 380 ns |
| `BM_ValidateArrayUniqueItems/17` | 463 ns |
| `BM_ValidateArrayUniqueItems/32` | 764 ns |
| `BM_ValidateArrayUniqueItems/64` | 1,454 ns |
| `BM_ValidateArrayUniqueItems/256` | 5,772 ns |
| `BM_ValidateArrayUniqueItemsLateDuplicate/16` | 520 ns |
| `BM_ValidateArrayUniqueItemsLateDuplicate/64` | 1,621 ns |
| `BM_ValidateArrayUniqueItemsLateDuplicate/256` | 6,018 ns |

The previous `16 -> 17` performance cliff is gone: validation time now grows
smoothly with element count, and the 17-element case is only ~20% above the
16-element case (heap table allocation) rather than much faster than it due to
the old threshold.

Allocations measured in the analysis harness remain: 0 per validation for
`n <= 16`, 1 for `n > 16` (down from `n + 1`).

## 4. Verification

- Release build: no new warnings.
- `ctest`: 26/26 tests passed.
- `oascpp_conformance_tests`: 1984 passed / 0 failed (2310 registered, 326
  skipped as before).
- `BM_ValidateArrayUniqueItems` and the late-duplicate benchmark run with
  setup checks passing.
