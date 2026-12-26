/**
 * @file matcher.cpp
 * @brief Thompson NFA simulation over code points for a compiled RegexProgram.
 *
 * The simulation keeps one set of instructions per input position and expands the
 * epsilon closure of that set once, so the work per position is bounded by the number
 * of instructions and the whole search is O(code points * instructions). A start
 * position that has already been tried never needs to be tried again, which is why an
 * unanchored search feeds every start into the same scan instead of restarting it.
 */

#include <cstddef>
#include <cstdint>
#include <oascpp/regex/detail/matcher.hpp>
#include <string_view>
#include <vector>

namespace oascpp::regex::detail {
namespace {

/** @brief True for the ASCII word set ECMA-262 uses for word boundaries. */
bool is_word_code_point(std::uint32_t code_point) noexcept {
  return (code_point >= '0' && code_point <= '9') || (code_point >= 'A' && code_point <= 'Z') ||
         (code_point >= 'a' && code_point <= 'z') || code_point == '_';
}

/** @brief True for the line terminators dot does not match. */
bool is_line_terminator(std::uint32_t code_point) noexcept {
  return code_point == 0x0Au || code_point == 0x0Du || code_point == 0x2028u || code_point == 0x2029u;
}

/** @brief Decodes one code point; invalid and truncated input becomes U+FFFD. */
std::uint32_t decode_utf8(std::string_view text, std::size_t& position) noexcept {
  const auto lead = static_cast<unsigned char>(text[position]);
  if (lead < 0x80) {
    ++position;
    return lead;
  }
  std::size_t trailing = 0;
  std::uint32_t code_point = 0;
  std::uint32_t minimum = 0;
  if ((lead & 0xE0) == 0xC0) {
    trailing = 1;
    minimum = 0x80u;
    code_point = lead & 0x1Fu;
  } else if ((lead & 0xF0) == 0xE0) {
    trailing = 2;
    minimum = 0x800u;
    code_point = lead & 0x0Fu;
  } else if ((lead & 0xF8) == 0xF0) {
    trailing = 3;
    minimum = 0x10000u;
    code_point = lead & 0x07u;
  } else {
    ++position;
    return 0xFFFDu;
  }
  if (position + trailing >= text.size()) {
    ++position;
    return 0xFFFDu;
  }
  for (std::size_t i = 1; i <= trailing; ++i) {
    const auto byte = static_cast<unsigned char>(text[position + i]);
    if ((byte & 0xC0) != 0x80) {
      ++position;
      return 0xFFFDu;
    }
    code_point = (code_point << 6) | (byte & 0x3Fu);
  }
  position += trailing + 1;
  if (code_point < minimum || code_point > max_code_point || (code_point >= 0xD800u && code_point <= 0xDFFFu)) {
    return 0xFFFDu;
  }
  return code_point;
}

/** @brief True when the consuming instruction accepts code_point. */
bool accepts(const RegexProgram& program, const RegexInsn& insn, std::uint32_t code_point) noexcept {
  switch (insn.op) {
    case RegexOp::character:
      return insn.arg == code_point;
    case RegexOp::character_class:
      return insn.arg < program.classes.size() && program.classes[insn.arg].contains(code_point);
    case RegexOp::any:
      return !is_line_terminator(code_point);
    default:
      return false;
  }
}

/** @brief Per-thread scratch space, so matching allocates nothing after the first call. */
struct Scratch {
  std::vector<std::uint32_t> code_points;
  std::vector<std::uint32_t> seen;
  std::vector<std::uint32_t> carried;
  std::vector<std::uint32_t> next_carried;
  std::vector<std::uint32_t> stack;
  // Monotonic visit stamp reused across calls. Only a 32-bit wraparound (or a
  // larger program) ever touches the seen array again.
  std::uint32_t stamp = 0;
};

Scratch& scratch() {
  thread_local Scratch value;
  return value;
}

/**
 * @brief Expands one epsilon closure and advances consuming states in one pass.
 *
 * While walking the closure, each consuming instruction is tested directly against
 * the next code point; accepted states are written to next_carried. This removes
 * the separate consuming list and the second pass over it.
 */
class Expander {
 public:
  static constexpr std::size_t inline_capacity = 64;

  Expander(const RegexProgram& program, Scratch& scratch, std::uint32_t stamp, std::size_t position, bool has_next,
           std::uint32_t next_code_point)
      : program_(program),
        scratch_(scratch),
        stamp_(stamp),
        position_(position),
        next_code_point_(next_code_point),
        has_next_(has_next) {}

  void add(std::uint32_t entry) noexcept {
    push(entry);
    const std::size_t code_size = program_.code.size();
    const RegexInsn* const code = program_.code.data();
    std::uint32_t* const seen = scratch_.seen.data();
    const std::size_t length = scratch_.code_points.size();
    while (!stack_empty()) {
      std::uint32_t index = pop();
      for (;;) {
        if (index >= code_size || seen[index] == stamp_) {
          break;
        }
        seen[index] = stamp_;
        const RegexInsn& insn = code[index];
        switch (insn.op) {
          case RegexOp::match:
            matched_ = true;
            top_ = 0;
            scratch_.stack.clear();
            return;
          case RegexOp::jump:
            // Tail-chain jumps without a push/pop round trip.
            index = insn.a;
            continue;
          case RegexOp::split:
            push(insn.b);
            index = insn.a;
            continue;
          case RegexOp::assert_begin:
            if (position_ == 0) {
              index = index + 1;
              continue;
            }
            break;
          case RegexOp::assert_end:
            if (position_ == length) {
              index = index + 1;
              continue;
            }
            break;
          case RegexOp::assert_word_boundary:
          case RegexOp::assert_not_word_boundary: {
            const bool before = position_ > 0 && is_word_code_point(scratch_.code_points[position_ - 1]);
            const bool after = position_ < length && is_word_code_point(scratch_.code_points[position_]);
            const bool boundary = before != after;
            if (boundary == (insn.op == RegexOp::assert_word_boundary)) {
              index = index + 1;
              continue;
            }
            break;
          }
          case RegexOp::character:
          case RegexOp::character_class:
          case RegexOp::any:
            if (has_next_ && accepts(program_, insn, next_code_point_)) {
              scratch_.next_carried.push_back(index + 1);
            }
            break;
        }
        break;
      }
    }
  }

  [[nodiscard]] bool matched() const noexcept { return matched_; }

 private:
  void push(std::uint32_t index) noexcept {
    if (top_ < inline_capacity) {
      inline_stack_[top_++] = index;
    } else {
      scratch_.stack.push_back(index);
    }
  }

  [[nodiscard]] bool stack_empty() const noexcept { return top_ == 0 && scratch_.stack.empty(); }

  [[nodiscard]] std::uint32_t pop() noexcept {
    if (!scratch_.stack.empty()) {
      const std::uint32_t value = scratch_.stack.back();
      scratch_.stack.pop_back();
      return value;
    }
    return inline_stack_[--top_];
  }

  const RegexProgram& program_;
  Scratch& scratch_;
  std::uint32_t stamp_;
  std::size_t position_;
  std::uint32_t next_code_point_;
  std::uint32_t inline_stack_[inline_capacity];
  std::size_t top_ = 0;
  bool has_next_ = false;
  bool matched_ = false;
};

// Simulation body. Kept separate from regex_search() so the noexcept wrapper
// can catch allocation failures when exceptions are enabled and call the body
// directly in `-fno-exceptions` builds.
bool regex_search_impl(const RegexProgram& program, std::string_view candidate) {
  Scratch& scratch_state = scratch();
  const std::size_t code_size = program.code.size();
  if (scratch_state.seen.size() < code_size) {
    scratch_state.seen.resize(code_size, 0);
  }
  if (scratch_state.stack.capacity() < code_size) {
    scratch_state.stack.reserve(code_size);
  }
  if (scratch_state.carried.capacity() < code_size) {
    scratch_state.carried.reserve(code_size);
  }
  if (scratch_state.next_carried.capacity() < code_size) {
    scratch_state.next_carried.reserve(code_size);
  }

  // Single pass: ASCII bytes are already their own code points, and only the
  // rare non-ASCII byte takes the full UTF-8 decoder.
  scratch_state.code_points.clear();
  std::size_t position = 0;
  while (position < candidate.size()) {
    const auto byte = static_cast<unsigned char>(candidate[position]);
    if (byte < 0x80u) {
      scratch_state.code_points.push_back(byte);
      ++position;
    } else {
      scratch_state.code_points.push_back(decode_utf8(candidate, position));
    }
  }
  const std::size_t length = scratch_state.code_points.size();
  if (length < program.min_length) {
    return false;
  }
  std::uint32_t stamp = scratch_state.stamp;
  scratch_state.carried.clear();
  for (position = 0; position <= length; ++position) {
    if (stamp == 0xFFFFFFFFu) {
      for (std::size_t index = 0; index < scratch_state.seen.size(); ++index) {
        scratch_state.seen[index] = 0;
      }
      stamp = 0;
    }
    ++stamp;
    scratch_state.stamp = stamp;
    scratch_state.next_carried.clear();
    const bool has_next = position < length;
    const std::uint32_t next_code_point = has_next ? scratch_state.code_points[position] : 0;
    Expander expander(program, scratch_state, stamp, position, has_next, next_code_point);
    for (const std::uint32_t index : scratch_state.carried) {
      expander.add(index);
      if (expander.matched()) {
        return true;
      }
    }
    if (!program.start_anchored || position == 0) {
      expander.add(0);
    }
    if (expander.matched()) {
      return true;
    }
    if (!has_next) {
      break;
    }
    scratch_state.carried.swap(scratch_state.next_carried);
    if (scratch_state.carried.empty() && program.start_anchored) {
      return false;
    }
  }
  return false;
}

}  // namespace

bool RegexClass::contains(std::uint32_t code_point) const noexcept {
  if (code_point < 128u) {
    return ((ascii[code_point >> 6] >> (code_point & 63u)) & std::uint64_t{1}) != 0;
  }
  std::size_t low = 0;
  std::size_t high = ranges.size();
  while (low < high) {
    const std::size_t middle = low + (high - low) / 2;
    if (code_point < ranges[middle].first) {
      high = middle;
    } else if (code_point > ranges[middle].last) {
      low = middle + 1;
    } else {
      return true;
    }
  }
  return false;
}

bool regex_search(const RegexProgram& program, std::string_view candidate) noexcept {
  if (!program.valid || program.code.empty()) {
    return false;
  }
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
  try {
    return regex_search_impl(program, candidate);
  } catch (...) {
    // Matching is noexcept: a scratch allocation failure degrades to "no match".
    return false;
  }
#else
  return regex_search_impl(program, candidate);
#endif
}

}  // namespace oascpp::regex::detail
