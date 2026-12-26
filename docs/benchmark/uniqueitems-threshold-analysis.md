# uniqueItems Threshold Deep-Dive Analysis

- **Branch:** `perf/validation-regex-optimization`
- **Date:** 2026-12-26
- **Platform:** Apple M2, 8 cores, macOS 27.3, Apple Clang 17
- **Scope:** `ValidationRun::check_array`'s `uniqueItems` strategy in
  `src/schema/detail/validator_number_string_array.cpp`, `deep_equal` in
  `src/core/value.cpp`, and the hash helper in the same validator translation unit.
- **Benchmark evidence:** `BM_ValidateArrayUniqueItems/16` (~6.7 µs) was slower
  than `BM_ValidateArrayUniqueItems/64` (~2.9 µs) in the new scenario suite.

## 1. Current implementation

`check_array` splits on element count:

- **`size <= 16`**: pairwise loop calling `deep_equal` for every pair. At `n = 16`
  this is `16 * 15 / 2 = 120` comparisons, O(n²), zero heap allocations.
- **`size > 16`**: `std::unordered_set<ValueView, UniqueItemHash, UniqueItemEqual>`
  with `reserve(size)`. O(n) expected, but `n + 1` heap allocations per validation
  (one bucket array plus one node per element).

The framework header comment explicitly describes this as "pairwise comparison for
small arrays (<= 16 items, zero heap allocations)" versus a structural hash table
for larger arrays. The threshold was chosen to avoid allocations for small arrays,
but it uses a much more expensive comparison cost model than the hash path.

## 2. Why the 16-element small path is slow

`deep_equal` is a generic structural comparator optimized for correctness and
deep-nesting safety:

1. Every call constructs a `SmallVector<std::pair<ValueView, ValueView>, 64>`
   stack, pushes the two values, and enters a loop. Scalar values still pay for
   the stack setup and pop.
2. The stack object is allocation-free (after the P0-2 `SmallVector` change) but
   still costs instructions on every pairwise call.
3. Number comparison calls `as_number()` (out-of-line in `src/core/value.cpp`) and
   `detail::compare_numbers()` (out-of-line in the same TU) from the validator TU.
   For integer pairs that is several cross-TU calls per comparison.
4. At `n = 16`, 120 calls × ~30 ns/pair ≈ 3.6–3.8 µs in the micro-harness; the
   scenario benchmark saw ~6.7 µs depending on machine load. For object elements
   the per-pair cost is ~65 ns, giving ~8 µs at `n = 16`.
5. The pairwise loop is worst-case for arrays whose duplicates are absent or at the
   end. Early duplicates exit quickly; the new benchmark uses distinct integers, so
   it hits the worst case, which is the right shape to measure.

## 3. Why the >16 hash path is still expensive

- Measuring allocations inside one validation shows exact `n + 1` allocations:
  - `n = 17`: 18 allocations
  - `n = 64`: 65 allocations
  - `n = 256`: 257 allocations
- Each validation constructs a fresh `unordered_set`, so every call pays
  `malloc/free` per item and bucket. This is visible in the flat scaling
  (~25–57 ns/item depending on element type) and hurts concurrent validation via
  allocator contention.
- `std::unordered_set` has no small inline storage; using `reserve(n)` avoids
  rehashes but does not avoid per-node allocation.
- The hash function itself is also not free: `hash_value` calls out-of-line
  `v.as_number()` for numbers; object hashing recursively hashes up to 64 children
  and 8 levels of depth. Beyond 64 object members, the object hash includes only
  the member count (no member content), so arrays of large, same-sized objects
  produce identical hashes and degrade to O(n²) `deep_equal` collision resolution
  (correctness is preserved, performance is not).

## 4. Measured crossover

A standalone micro-harness applied each strategy directly to the same prepared
integer and object arrays (distinct elements, worst case). All values are ns per
check, best of repeated runs, with allocations per call in the last columns.

| n | Type | Pairwise `deep_equal` | Current `unordered_set` | Inline flat hash | Allocs unordered | Allocs flat |
|---:|---|---:|---:|---:|---:|---:|
| 2 | int | 34.9 | 82.0 | 51.4 | 3 | 0 |
| 3 | int | 95.5 | 116.9 | 59.4 | 4 | 0 |
| 4 | int | 194.5 | 128.5 | 65.5 | 5 | 0 |
| 8 | int | 902.4 | 304.3 | 94.4 | 9 | 0 |
| 16 | int | 3,846.1 | 527.9 | 222.4 | 17 | 0 |
| 17 | int | 4,350.9 | 624.2 | 199.9 | 18 | 1 |
| 32 | int | 15,793.0 | 1,148.8 | 305.6 | 33 | 1 |
| 64 | int | 61,887.2 | 2,234.4 | 710.6 | 65 | 1 |
| 2 | object | 66.2 | 132.9 | 105.1 | 3 | 0 |
| 3 | object | 206.0 | 193.9 | 132.5 | 4 | 0 |
| 4 | object | 408.0 | 231.4 | 162.9 | 5 | 0 |
| 8 | object | 1,846.7 | 464.6 | 281.1 | 9 | 0 |
| 16 | object | 7,908.2 | 981.8 | 574.7 | 17 | 0 |
| 17 | object | 8,900.5 | 1,103.6 | 592.5 | 18 | 1 |
| 32 | object | 32,323.1 | 1,881.7 | 1,128.1 | 33 | 1 |
| 64 | object | 131,072.6 | 3,883.3 | 2,380.3 | 65 | 1 |

Notes:

- **Pairwise vs current unordered_set crossover:** integer elements cross between
  `n = 3` and `n = 4`; object elements cross around `n = 2–3`.
- **Pairwise vs inline flat hash crossover:** between `n = 2` and `n = 3` for both
  element types.
- Therefore the current threshold of 16 is far above the actual cost crossover.
  At `n = 16`, the pairwise path is **~7.3× slower than unordered_set** for ints
  and **~8.1× slower** for objects, and **~17× / ~14× slower than a flat inline
  table**.
- The cliff at `16 -> 17` is not a property of the data; it is a pure threshold
  artifact.

## 5. Root causes summarized

1. **Wrong decision variable:** the branch uses element count only, without
   accounting for the high per-comparison cost of generic `deep_equal` or the
   allocation cost of `std::unordered_set`.
2. **Scalar paths inside `deep_equal` pay generic deep-stack overhead:** cross-TU
   `as_number`/`compare_numbers` calls and a stack frame per pair dominate small
   arrays.
3. **O(n²) scaling starts far too early:** at 16 items the pairwise path already
   performs 120 structural comparisons; at 32 it would perform 496 (measured
   15.8 µs int / 32.3 µs object).
4. **The "zero allocation" small path trades allocations for quadratic work, while
   the large path trades quadratic work for n+1 allocations:** neither side is the
   right shape for a hot validation path.
5. **Hash edge cases:** object hashes for >64 members intentionally truncate member
   hashing, creating a potential collision-driven quadratic case for large objects
   even in the hash branch.

## 6. Recommended direction

### Preferred: one unified inline open-addressed table

Replace both branches with a single small open-addressing hash set:

- Inline storage of 32 slots (power of two), load factor capped at 50%:
  - supports up to 16 elements with **zero heap allocations** (same guarantee as
    the current small path);
  - `n = 17..` grows to one heap-allocated power-of-two table (2× capacity), so
    "n+1 allocations" becomes **1 allocation**.
- Store the 64-bit hash alongside each `ValueView` slot; linear probe by
  `hash & mask`; call `deep_equal` only when the stored hash matches. This keeps
  numeric canonicalization (`1 == 1.0`, `-0.0 == 0`) intact because
  `hash_number` already canonicalizes; `deep_equal` remains the collision
  tie-breaker.
- Use a local `SmallVector`-like object per `check_array` call rather than a single
  shared scratch buffer on `ValidationRun`, because nested arrays with
  `uniqueItems` can recurse while an outer table is still active.
- Expected gains from the harness:
  - `n = 16` int: 3,846 ns -> **222 ns** (~17×), object: 7,908 ns -> **575 ns**
    (~14×);
  - `n = 64` int: 2,234 ns -> **711 ns** (~3.1×), object: 3,883 ns -> **2,380 ns**
    (~1.6×);
  - `n = 64` allocations: 65 -> **1**; `n = 16`: 17 -> **0**.
- At `n = 2` the flat table is slightly slower than pairwise (51 vs 35 ns for ints,
  105 vs 66 ns for objects); if that 2-element case matters, keep pairwise only for
  `n <= 2` (or `<= 3` with a scalar fast path).

### Minimal-change alternative

If the full flat table is deferred:

1. Lower the pairwise cutoff from 16 to **3** (or 2 if adding a scalar fast path),
   matching the measured crossover against the current `unordered_set`.
2. Add a scalar fast path in `deep_equal` (or a dedicated `uniqueItems` comparison)
   to avoid stack setup and cross-TU number access for integer/real/string/bool
   pairs; this also benefits `enum` and `const`.
3. Still address `unordered_set`'s per-node allocations separately, otherwise
   arrays of 4+ items remain allocation-heavy and concurrent validation will
   contend on the allocator.

### Benchmark follow-up

The scenario benchmark should be extended to make this optimization measurable
end-to-end:

- `BM_ValidateArrayUniqueItems` args: `2, 4, 8, 16, 17, 32, 64, 256`;
- add allocation counters (`allocs/op`, `bytes/op`) for the single-threaded run;
- add string/object elements and a late-duplicate case, since duplicate position
  changes the worst-case work for the pairwise branch.

## 7. Conclusion

The observation from `BM_ValidateArrayUniqueItems` is real and reproducible in
direction, though absolute numbers vary with machine load. The threshold of 16 is
not defensible once measured: pairwise `deep_equal` is already slower than hashing
at 3–4 elements, and the current large-array path allocates one heap object per
element on every validation. The cleanest fix is to replace the two-branch
strategy with one inline open-addressed table, which removes both the 16/17 cliff
and the per-item allocation cost.
