#pragma once

#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdint>
#include <optional>

namespace oascpp_bench {

// Counts global C++ allocations made while counting is enabled. Only the C++
// allocation functions are intercepted (all scalar/array/nothrow/aligned
// operator new/delete variants); direct malloc/realloc from third-party or C
// code is not included.
#if defined(__SANITIZE_ADDRESS__) || defined(_SANITIZE_ADDRESS_)
inline constexpr bool allocation_tracking_available = false;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
inline constexpr bool allocation_tracking_available = false;
#else
inline constexpr bool allocation_tracking_available = true;
#endif
#else
inline constexpr bool allocation_tracking_available = true;
#endif

struct AllocationCounts {
  std::uint64_t count = 0;
  std::uint64_t bytes = 0;
};

void begin_allocation_counting() noexcept;
void end_allocation_counting() noexcept;
[[nodiscard]] AllocationCounts allocation_counts() noexcept;
void reset_allocation_counts() noexcept;

// Records allocation count and byte totals for one benchmark row. The counter
// is process-wide; only use it for single-threaded rows (see run_counted).
class AllocScope {
 public:
  explicit AllocScope(benchmark::State& state) noexcept : state_(state) {
    reset_allocation_counts();
    begin_allocation_counting();
  }
  AllocScope(const AllocScope&) = delete;
  AllocScope& operator=(const AllocScope&) = delete;
  ~AllocScope() noexcept {
    end_allocation_counting();
    const AllocationCounts counts = allocation_counts();
    const double iterations = state_.iterations() > 0 ? static_cast<double>(state_.iterations()) : 1.0;
    state_.counters["allocs/op"] = static_cast<double>(counts.count) / iterations;
    state_.counters["bytes/op"] = static_cast<double>(counts.bytes) / iterations;
  }

 private:
  benchmark::State& state_;
};

// Runs body for every iteration. Allocation counters are process-wide, so a
// multithreaded row only reports the top-level benchmark counters and skips
// allocs/op instead of publishing a combined number that means nothing.
template <typename Body>
void run_counted(benchmark::State& state, Body&& body) {
  std::optional<AllocScope> scope;
  if (state.threads() == 1) {
    scope.emplace(state);
  }
  for (auto _ : state) {
    body();
  }
  if (scope.has_value()) {
    scope.reset();
  }
}

}  // namespace oascpp_bench
