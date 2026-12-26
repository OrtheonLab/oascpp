/**
 * @file graph.hpp
 * @brief Internal structure-of-arrays (SoA) storage types for CompiledSchema.
 *
 * Not part of the public API surface: callers should inspect compiled schemas
 * through oascpp::schema::SchemaView and oascpp::schema::inspect functions.
 */

#pragma once

#include <cstdint>
#include <oascpp/regex/detail/program.hpp>
#include <oascpp/schema/dialect.hpp>
#include <oascpp/value.hpp>
#include <string_view>

namespace oascpp::schema {

/** @brief Handle for one compiled schema node. */
using SchemaId = std::uint32_t;

/** @brief Sentinel for an absent schema handle. */
inline constexpr SchemaId no_schema = static_cast<SchemaId>(-1);

/** @brief Handle for one schema resource. */
using ResourceId = std::uint32_t;

/** @brief Sentinel for an absent resource. */
inline constexpr ResourceId no_resource = static_cast<ResourceId>(-1);

/**
 * @brief Location in a loaded source document.
 * @note A node may live in any document the compiler loaded, so indices carry the document too.
 */
struct DocumentRef {
  std::uint32_t doc_index = 0;
  std::uint32_t node_index = 0;

  friend bool operator==(const DocumentRef& lhs, const DocumentRef& rhs) noexcept {
    return lhs.doc_index == rhs.doc_index && lhs.node_index == rhs.node_index;
  }
  friend bool operator!=(const DocumentRef& lhs, const DocumentRef& rhs) noexcept { return !(lhs == rhs); }
};

namespace detail {

using regex::detail::invalid_regex_id;
using regex::detail::RegexId;

enum class Keyword : std::uint8_t {
  type = 0,
  enum_values,
  const_value,
  multiple_of,
  maximum,
  exclusive_maximum,
  minimum,
  exclusive_minimum,
  max_length,
  min_length,
  pattern,
  format,
  max_items,
  min_items,
  unique_items,
  max_contains,
  min_contains,
  items,
  prefix_items,
  contains,
  unevaluated_items,
  max_properties,
  min_properties,
  required,
  dependent_required,
  dependent_schemas,
  properties,
  pattern_properties,
  additional_properties,
  property_names,
  unevaluated_properties,
  all_of,
  any_of,
  one_of,
  not_schema,
  if_schema,
  then_schema,
  else_schema,
  ref,
  dynamic_ref,
  count,
};

inline constexpr std::uint64_t keyword_bit(Keyword keyword) noexcept {
  return std::uint64_t{1} << static_cast<unsigned>(keyword);
}

[[nodiscard]] constexpr bool has_keyword(std::uint64_t mask, Keyword keyword) noexcept {
  return (mask & keyword_bit(keyword)) != 0;
}

enum SchemaFlags : std::uint8_t {
  schema_flag_none = 0,
  schema_flag_false = 1u << 0,
  schema_flag_dynamic_dispatch = 1u << 1,
  // Set when this node can be revisited on one instance path (it lies on or
  // downstream of a cycle in the schema graph, or the graph uses dynamic
  // dispatch). Nodes without the flag skip active_ bookkeeping entirely.
  schema_flag_may_repeat = 1u << 2,
};

struct SchemaRun {
  std::uint32_t off = 0;
  std::uint32_t count = 0;
};

/** @brief Sentinel for a property that is not also listed in `required`. */
inline constexpr std::uint32_t no_required_index = static_cast<std::uint32_t>(-1);

/** @brief Maps larger than this use the compile-time open-addressing table. */
inline constexpr std::uint32_t property_hash_threshold = 8;

/** @brief 32-bit FNV-1a shared by compile-time indexing and validation-time lookup. */
[[nodiscard]] inline std::uint32_t fnv1a_32(std::string_view text) noexcept {
  std::uint32_t hash = 2166136261u;
  for (const char c : text) {
    hash ^= static_cast<unsigned char>(c);
    hash *= 16777619u;
  }
  return hash;
}

struct MemberEntry {
  std::uint32_t key_off = 0;
  std::uint32_t key_len = 0;
  SchemaId schema = no_schema;
  RegexId regex_id = invalid_regex_id;               // Used by patternProperties entries.
  std::uint32_t required_index = no_required_index;  // Position in `required`, if also required.
};

struct NameEntry {
  std::uint32_t off = 0;
  std::uint32_t len = 0;
};

struct DependentEntry {
  std::uint32_t key_off = 0;
  std::uint32_t key_len = 0;
  SchemaRun run;
};

struct SchemaResource {
  ResourceId id = 0;
  std::uint32_t doc_index = 0;
  std::uint32_t root_node_index = 0;
  std::uint32_t uri_off = 0;
  std::uint32_t uri_len = 0;
  Dialect dialect = Dialect::draft2020_12;
  std::uint16_t vocabularies = 0;
  SchemaRun anchors;
  SchemaRun dynamic_anchors;
};

struct AnnotationEntry {
  std::uint32_t key_off = 0;
  std::uint32_t key_len = 0;
  DocumentRef value;
};

struct SchemaNode {
  std::uint64_t present = 0;
  std::uint8_t types = 0;
  std::uint8_t flags = 0;

  DocumentRef source;
  ResourceId resource_id = 0;
  std::uint32_t schema_path_off = 0;
  std::uint32_t schema_path_len = 0;

  SchemaId ref = no_schema;
  SchemaId dynamic_ref = no_schema;
  SchemaId not_schema = no_schema;
  SchemaId if_schema = no_schema;
  SchemaId then_schema = no_schema;
  SchemaId else_schema = no_schema;
  SchemaId items = no_schema;
  SchemaId contains = no_schema;
  SchemaId additional_properties = no_schema;
  SchemaId property_names = no_schema;
  SchemaId unevaluated_properties = no_schema;
  SchemaId unevaluated_items = no_schema;

  NumberView minimum;
  NumberView maximum;
  NumberView exclusive_minimum;
  NumberView exclusive_maximum;
  NumberView multiple_of;

  SchemaRun all_of;
  SchemaRun any_of;
  SchemaRun one_of;
  SchemaRun prefix_items;
  SchemaRun properties;
  SchemaRun pattern_properties;
  SchemaRun required;
  SchemaRun dependent_required;
  SchemaRun dependent_schemas;
  SchemaRun enum_values;

  DocumentRef const_value;
  std::uint64_t min_length = 0;
  std::uint64_t max_length = 0;
  std::uint64_t min_items = 0;
  std::uint64_t max_items = 0;
  std::uint64_t min_properties = 0;
  std::uint64_t max_properties = 0;
  std::uint64_t min_contains = 0;
  std::uint64_t max_contains = 0;

  RegexId pattern_id = invalid_regex_id;
  std::uint32_t pattern_off = 0;
  std::uint32_t pattern_len = 0;
  std::uint32_t format_off = 0;
  std::uint32_t format_len = 0;
  std::uint32_t dynamic_anchor_off = 0;
  std::uint32_t dynamic_anchor_len = 0;

  SchemaRun annotations;
  std::uint32_t properties_hash_off = 0;
  std::uint32_t properties_hash_mask = 0;
};

class ValidationRun;
struct GraphAccess;

}  // namespace detail
}  // namespace oascpp::schema
