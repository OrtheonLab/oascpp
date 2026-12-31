#include "allocation_counter.hpp"

#include <atomic>
#include <cstdlib>
#include <new>

#if defined(_MSC_VER)
#include <malloc.h>
#endif

namespace {

std::atomic<bool> g_counting_allocs{false};
std::atomic<std::uint64_t> g_alloc_count{0};
std::atomic<std::uint64_t> g_alloc_bytes{0};

void record_allocation(std::size_t size) noexcept {
  if (g_counting_allocs.load(std::memory_order_relaxed)) {
    g_alloc_count.fetch_add(1, std::memory_order_relaxed);
    g_alloc_bytes.fetch_add(static_cast<std::uint64_t>(size), std::memory_order_relaxed);
  }
}

#if defined(__SANITIZE_ADDRESS__) || defined(_SANITIZE_ADDRESS__)
#define OASCPP_BENCH_ALLOCATION_TRACKING 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define OASCPP_BENCH_ALLOCATION_TRACKING 0
#else
#define OASCPP_BENCH_ALLOCATION_TRACKING 1
#endif
#else
#define OASCPP_BENCH_ALLOCATION_TRACKING 1
#endif

#if OASCPP_BENCH_ALLOCATION_TRACKING
void* allocate_bytes(std::size_t size) {
  record_allocation(size);
  void* memory = std::malloc(size == 0 ? 1 : size);
  if (memory == nullptr) {
    throw std::bad_alloc();
  }
  return memory;
}

void* allocate_bytes_nothrow(std::size_t size) noexcept {
  record_allocation(size);
  return std::malloc(size == 0 ? 1 : size);
}

void* allocate_aligned_bytes(std::size_t size, std::size_t alignment) {
  record_allocation(size);
  const std::size_t allocation_size = size == 0 ? alignment : size;
#if defined(_MSC_VER)
  void* memory = _aligned_malloc(allocation_size, alignment);
  if (memory == nullptr) {
    throw std::bad_alloc();
  }
  return memory;
#else
  void* memory = nullptr;
  if (posix_memalign(&memory, alignment, allocation_size) != 0) {
    throw std::bad_alloc();
  }
  return memory;
#endif
}

void* allocate_aligned_bytes_nothrow(std::size_t size, std::size_t alignment) noexcept {
  record_allocation(size);
  const std::size_t allocation_size = size == 0 ? alignment : size;
#if defined(_MSC_VER)
  return _aligned_malloc(allocation_size, alignment);
#else
  void* memory = nullptr;
  if (posix_memalign(&memory, alignment, allocation_size) != 0) {
    return nullptr;
  }
  return memory;
#endif
}

void free_bytes(void* memory) noexcept { std::free(memory); }

void free_aligned_bytes(void* memory) noexcept {
#if defined(_MSC_VER)
  _aligned_free(memory);
#else
  std::free(memory);
#endif
}
#endif  // OASCPP_BENCH_ALLOCATION_TRACKING

}  // namespace

namespace oascpp_bench {

void begin_allocation_counting() noexcept { g_counting_allocs.store(true, std::memory_order_relaxed); }
void end_allocation_counting() noexcept { g_counting_allocs.store(false, std::memory_order_relaxed); }

AllocationCounts allocation_counts() noexcept {
  return {g_alloc_count.load(std::memory_order_relaxed), g_alloc_bytes.load(std::memory_order_relaxed)};
}

void reset_allocation_counts() noexcept {
  g_alloc_count.store(0, std::memory_order_relaxed);
  g_alloc_bytes.store(0, std::memory_order_relaxed);
}

}  // namespace oascpp_bench

#if OASCPP_BENCH_ALLOCATION_TRACKING
void* operator new(std::size_t size) { return allocate_bytes(size); }
void* operator new[](std::size_t size) { return allocate_bytes(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return allocate_bytes_nothrow(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return allocate_bytes_nothrow(size); }

void* operator new(std::size_t size, std::align_val_t alignment) {
  return allocate_aligned_bytes(size, static_cast<std::size_t>(alignment));
}
void* operator new[](std::size_t size, std::align_val_t alignment) {
  return allocate_aligned_bytes(size, static_cast<std::size_t>(alignment));
}
void* operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept {
  return allocate_aligned_bytes_nothrow(size, static_cast<std::size_t>(alignment));
}
void* operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept {
  return allocate_aligned_bytes_nothrow(size, static_cast<std::size_t>(alignment));
}

void operator delete(void* memory) noexcept { free_bytes(memory); }
void operator delete[](void* memory) noexcept { free_bytes(memory); }
void operator delete(void* memory, std::size_t) noexcept { free_bytes(memory); }
void operator delete[](void* memory, std::size_t) noexcept { free_bytes(memory); }
void operator delete(void* memory, const std::nothrow_t&) noexcept { free_bytes(memory); }
void operator delete[](void* memory, const std::nothrow_t&) noexcept { free_bytes(memory); }
void operator delete(void* memory, std::align_val_t) noexcept { free_aligned_bytes(memory); }
void operator delete[](void* memory, std::align_val_t) noexcept { free_aligned_bytes(memory); }
void operator delete(void* memory, std::size_t, std::align_val_t) noexcept { free_aligned_bytes(memory); }
void operator delete[](void* memory, std::size_t, std::align_val_t) noexcept { free_aligned_bytes(memory); }
void operator delete(void* memory, std::align_val_t, const std::nothrow_t&) noexcept { free_aligned_bytes(memory); }
void operator delete[](void* memory, std::align_val_t, const std::nothrow_t&) noexcept { free_aligned_bytes(memory); }
#endif

#undef OASCPP_BENCH_ALLOCATION_TRACKING
