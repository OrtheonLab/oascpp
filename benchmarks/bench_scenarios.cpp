// Scenario coverage beyond the original small-object, pattern and decode fixtures:
// schema compilation, array-heavy validation (items/uniqueItems), recursive $ref
// trees, wide enum lookup, format assertion, composition/unevaluated* keywords,
// error-path collection, long UTF-8 string length checks, and decoding a larger
// array payload. Every fixture is built before the timed loop; sizes vary with
// Arg() where the cost is expected to scale with input size.

#include <benchmark/benchmark.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <oascpp/binding.hpp>
#include <oascpp/document_builder.hpp>
#include <oascpp/schema/formats.hpp>
#include <oascpp/schema/presets.hpp>
#include <oascpp/schema/schema.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "allocation_counter.hpp"

namespace {

using oascpp::DocumentBuilder;
using oascpp::schema::Schema;
using oascpp::schema::ValidationOptions;
using oascpp_bench::run_counted;

void require(bool condition, const char* what) {
  if (!condition) {
    std::fprintf(stderr, "Benchmark setup check failed: %s\n", what);
    std::exit(1);
  }
}

DocumentBuilder::NodeId add_type(DocumentBuilder& b, std::string_view type_name) {
  const auto node = b.make_object();
  b.append_member(node, "type", b.make_string(type_name));
  return node;
}

struct BenchValues {
  std::vector<int> values;
};

}  // namespace

OASCPP_STATIC_BIND(BenchValues, oascpp::static_field("values", &BenchValues::values));

namespace {

DocumentBuilder::NodeId build_tree_instance(DocumentBuilder& b, int depth) {
  const auto node = b.make_object();
  b.append_member(node, "value", b.make_integer(depth));
  const auto children = b.make_array();
  if (depth > 0) {
    for (int i = 0; i < 2; ++i) {
      b.append(children, build_tree_instance(b, depth - 1));
    }
  }
  b.append_member(node, "children", children);
  return node;
}

void BM_CompileSchemaProperties(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder b;
  const auto root = b.make_object();
  b.append_member(root, "type", b.make_string("object"));
  const auto props = b.make_object();
  const auto required = b.make_array();
  for (int i = 0; i < count; ++i) {
    const std::string name = "prop_" + std::to_string(i);
    const auto prop = add_type(b, (i % 2) == 0 ? "integer" : "string");
    if ((i % 2) == 0) {
      b.append_member(prop, "minimum", b.make_integer(0));
    } else {
      b.append_member(prop, "minLength", b.make_integer(1));
    }
    b.append_member(props, name, prop);
    b.append(required, b.make_string(name));
  }
  b.append_member(root, "properties", props);
  b.append_member(root, "required", required);
  b.append_member(root, "additionalProperties", b.make_boolean(false));
  auto document = std::make_shared<const oascpp::ParsedDocument>(b.finish());
  const auto root_view = document->root();
  auto check = oascpp::schema::compile_schema(document, root_view);
  require(check.has_value(), "compile scenario schema");
  run_counted(state, [&] {
    auto compiled = oascpp::schema::compile_schema(document, root_view);
    benchmark::DoNotOptimize(compiled);
  });
}

// Compilation shapes beyond flat properties: $ref resolution, regex table
// construction, composition branch expansion, recursive references, and invalid
// schema rejection all exercise different compiler paths.
void BM_CompileSchemaRefs(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder b;
  const auto root = b.make_object();
  b.append_member(root, "type", b.make_string("object"));
  const auto props = b.make_object();
  const auto defs = b.make_object();
  for (int i = 0; i < count; ++i) {
    const auto def = b.make_object();
    b.append_member(def, "type", b.make_string("object"));
    const auto def_props = b.make_object();
    const auto value = add_type(b, "integer");
    b.append_member(value, "minimum", b.make_integer(i));
    b.append_member(def_props, "value", value);
    b.append_member(def, "properties", def_props);
    b.append_member(defs, "def_" + std::to_string(i), def);

    const auto ref = b.make_object();
    b.append_member(ref, "$ref", b.make_string("#/$defs/def_" + std::to_string(i)));
    b.append_member(props, "p_" + std::to_string(i), ref);
  }
  b.append_member(root, "properties", props);
  b.append_member(root, "$defs", defs);
  auto schema_doc = b.finish();
  auto document = std::make_shared<const oascpp::ParsedDocument>(std::move(schema_doc));
  const auto root_view = document->root();
  auto check = oascpp::schema::compile_schema(document, root_view);
  require(check.has_value(), "compile $ref schema");

  run_counted(state, [&] {
    auto compiled = oascpp::schema::compile_schema(document, root_view);
    benchmark::DoNotOptimize(compiled);
  });
}

void BM_CompileSchemaPatterns(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder b;
  const auto root = b.make_object();
  b.append_member(root, "type", b.make_string("object"));
  const auto props = b.make_object();
  for (int i = 0; i < count; ++i) {
    const auto field = add_type(b, "string");
    b.append_member(field, "pattern", b.make_string("^[a-z]+_" + std::to_string(i) + "$"));
    b.append_member(props, "p_" + std::to_string(i), field);
  }
  b.append_member(root, "properties", props);
  auto schema = b.finish();
  auto check = Schema::compile(schema);
  require(check.has_value(), "compile pattern schema");

  run_counted(state, [&] {
    auto compiled = Schema::compile(schema);
    benchmark::DoNotOptimize(compiled);
  });
}

void BM_CompileSchemaComposition(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder b;
  const auto root = b.make_object();
  b.append_member(root, "type", b.make_string("object"));
  const auto branches = b.make_array();
  for (int i = 0; i < count; ++i) {
    const auto branch = b.make_object();
    const auto props = b.make_object();
    const auto kind = add_type(b, "string");
    b.append_member(kind, "const", b.make_string("branch_" + std::to_string(i)));
    b.append_member(props, "kind", kind);
    b.append_member(branch, "properties", props);
    const auto required = b.make_array();
    b.append(required, b.make_string("kind"));
    b.append_member(branch, "required", required);
    b.append(branches, branch);
  }
  b.append_member(root, "oneOf", branches);
  auto schema = b.finish();
  auto check = Schema::compile(schema);
  require(check.has_value(), "compile composition schema");

  run_counted(state, [&] {
    auto compiled = Schema::compile(schema);
    benchmark::DoNotOptimize(compiled);
  });
}

void BM_CompileSchemaRecursive(benchmark::State& state) {
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  const auto defs = sb.make_object();
  const auto node_schema = sb.make_object();
  sb.append_member(node_schema, "type", sb.make_string("object"));
  const auto props = sb.make_object();
  sb.append_member(props, "value", add_type(sb, "integer"));
  const auto children = add_type(sb, "array");
  const auto child_ref = sb.make_object();
  sb.append_member(child_ref, "$ref", sb.make_string("#/$defs/node"));
  sb.append_member(children, "items", child_ref);
  sb.append_member(props, "children", children);
  sb.append_member(node_schema, "properties", props);
  sb.append_member(defs, "node", node_schema);
  sb.append_member(schema_root, "$defs", defs);
  sb.append_member(schema_root, "$ref", sb.make_string("#/$defs/node"));
  auto schema = sb.finish();
  auto check = Schema::compile(schema);
  require(check.has_value(), "compile recursive schema");

  run_counted(state, [&] {
    auto compiled = Schema::compile(schema);
    benchmark::DoNotOptimize(compiled);
  });
}

void BM_CompileSchemaInvalid(benchmark::State& state) {
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("not-a-json-type"));
  auto schema = sb.finish();
  require(!Schema::compile(schema).has_value(), "reject invalid schema type");

  run_counted(state, [&] {
    auto compiled = Schema::compile(schema);
    benchmark::DoNotOptimize(compiled);
  });
}

void BM_CompileSchemaUnresolvedRef(benchmark::State& state) {
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "$ref", sb.make_string("#/$defs/missing"));
  auto schema = sb.finish();
  require(!Schema::compile(schema).has_value(), "reject unresolved schema reference");

  run_counted(state, [&] {
    auto compiled = Schema::compile(schema);
    benchmark::DoNotOptimize(compiled);
  });
}

void BM_ValidateArrayItems(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto root = sb.make_object();
  const auto props = sb.make_object();
  const auto values = add_type(sb, "array");
  const auto item = add_type(sb, "integer");
  sb.append_member(item, "minimum", sb.make_integer(0));
  // Wide enough for the largest Arg (65536 * 3) used by this benchmark.
  sb.append_member(item, "maximum", sb.make_integer(1000000));
  sb.append_member(values, "items", item);
  sb.append_member(props, "values", values);
  sb.append_member(root, "properties", props);
  const auto required = sb.make_array();
  sb.append(required, sb.make_string("values"));
  sb.append_member(root, "required", required);
  sb.append_member(root, "additionalProperties", sb.make_boolean(false));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile array schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_object();
  const auto instance_values = ib.make_array();
  for (int i = 0; i < count; ++i) {
    ib.append(instance_values, ib.make_integer(i * 3));
  }
  ib.append_member(instance_root, "values", instance_values);
  const auto instance = ib.finish();
  require(compiled.value().validate(instance.root()).ok(), "validate array instance");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

// Distinct integers are the worst case for uniqueItems: no duplicate exits
// early, so the full table build is measured. Args span the 16/17 inline-to-heap
// boundary and the old pairwise cutoff.
void BM_ValidateArrayUniqueItems(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("array"));
  sb.append_member(schema_root, "uniqueItems", sb.make_boolean(true));
  const auto item = add_type(sb, "integer");
  sb.append_member(schema_root, "items", item);
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile uniqueItems schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_array();
  for (int i = 0; i < count; ++i) {
    ib.append(instance_root, ib.make_integer(i));
  }
  const auto instance = ib.finish();
  require(compiled.value().validate(instance.root()).ok(), "validate uniqueItems instance");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

// The last element duplicates the first, exercising the detection/error path
// after the table has been built across both inline and heap-backed sizes.
void BM_ValidateArrayUniqueItemsLateDuplicate(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("array"));
  sb.append_member(schema_root, "uniqueItems", sb.make_boolean(true));
  const auto item = add_type(sb, "integer");
  sb.append_member(schema_root, "items", item);
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile uniqueItems schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_array();
  for (int i = 0; i < count - 1; ++i) {
    ib.append(instance_root, ib.make_integer(i));
  }
  ib.append(instance_root, ib.make_integer(0));
  const auto instance = ib.finish();
  require(!compiled.value().validate(instance.root()).ok(), "detect trailing duplicate");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

// Larger arrays exercise linear scaling and cache behavior beyond the small
// inline-table range. The failing variant puts the single bad element last so
// the full scan is measured.
void BM_ValidateArrayItemsInvalid(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("array"));
  const auto item = add_type(sb, "integer");
  sb.append_member(item, "minimum", sb.make_integer(0));
  sb.append_member(schema_root, "items", item);
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile invalid array schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_array();
  for (int i = 0; i < count - 1; ++i) {
    ib.append(instance_root, ib.make_integer(i));
  }
  ib.append(instance_root, ib.make_integer(-1));
  const auto instance = ib.finish();
  require(!compiled.value().validate(instance.root()).ok(), "reject trailing invalid array item");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

// Object and string payloads stress structural hashing and deep_equal during
// collision checks, unlike the integer-only uniqueItems benchmark.
void BM_ValidateArrayUniqueItemsObjects(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("array"));
  sb.append_member(schema_root, "uniqueItems", sb.make_boolean(true));
  const auto item = sb.make_object();
  sb.append_member(item, "type", sb.make_string("object"));
  const auto props = sb.make_object();
  sb.append_member(props, "id", add_type(sb, "integer"));
  sb.append_member(props, "label", add_type(sb, "string"));
  sb.append_member(item, "properties", props);
  const auto required = sb.make_array();
  sb.append(required, sb.make_string("id"));
  sb.append(required, sb.make_string("label"));
  sb.append_member(item, "required", required);
  sb.append_member(item, "additionalProperties", sb.make_boolean(false));
  sb.append_member(schema_root, "items", item);
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile uniqueItems object schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_array();
  for (int i = 0; i < count; ++i) {
    const auto obj = ib.make_object();
    ib.append_member(obj, "id", ib.make_integer(i));
    ib.append_member(obj, "label", ib.make_string("item_" + std::to_string(i)));
    ib.append(instance_root, obj);
  }
  const auto instance = ib.finish();
  require(compiled.value().validate(instance.root()).ok(), "validate unique object array");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

void BM_ValidateArrayUniqueItemsStrings(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("array"));
  sb.append_member(schema_root, "uniqueItems", sb.make_boolean(true));
  sb.append_member(schema_root, "items", add_type(sb, "string"));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile uniqueItems string schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_array();
  for (int i = 0; i < count; ++i) {
    ib.append(instance_root, ib.make_string("value_" + std::to_string(i)));
  }
  const auto instance = ib.finish();
  require(compiled.value().validate(instance.root()).ok(), "validate unique string array");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

void BM_ValidateRecursiveTree(benchmark::State& state) {
  const auto depth = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  const auto defs = sb.make_object();
  const auto node_schema = sb.make_object();
  sb.append_member(node_schema, "type", sb.make_string("object"));
  const auto props = sb.make_object();
  sb.append_member(props, "value", add_type(sb, "integer"));
  const auto children = add_type(sb, "array");
  const auto child_ref = sb.make_object();
  sb.append_member(child_ref, "$ref", sb.make_string("#/$defs/node"));
  sb.append_member(children, "items", child_ref);
  sb.append_member(props, "children", children);
  sb.append_member(node_schema, "properties", props);
  const auto required = sb.make_array();
  sb.append(required, sb.make_string("value"));
  sb.append(required, sb.make_string("children"));
  sb.append_member(node_schema, "required", required);
  sb.append_member(node_schema, "additionalProperties", sb.make_boolean(false));
  sb.append_member(defs, "node", node_schema);
  sb.append_member(schema_root, "$defs", defs);
  sb.append_member(schema_root, "$ref", sb.make_string("#/$defs/node"));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile recursive schema");

  DocumentBuilder ib;
  build_tree_instance(ib, depth);
  const auto instance = ib.finish();
  require(compiled.value().validate(instance.root()).ok(), "validate recursive tree");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

void BM_ValidateEnumLookup(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("object"));
  const auto props = sb.make_object();
  const auto kind = add_type(sb, "string");
  const auto values = sb.make_array();
  for (int i = 0; i < count; ++i) {
    sb.append(values, sb.make_string("kind_" + std::to_string(i)));
  }
  sb.append_member(kind, "enum", values);
  sb.append_member(props, "kind", kind);
  sb.append_member(schema_root, "properties", props);
  const auto required = sb.make_array();
  sb.append(required, sb.make_string("kind"));
  sb.append_member(schema_root, "required", required);
  sb.append_member(schema_root, "additionalProperties", sb.make_boolean(false));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile enum schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_object();
  ib.append_member(instance_root, "kind", ib.make_string("kind_" + std::to_string(count - 1)));
  const auto instance = ib.finish();
  require(compiled.value().validate(instance.root()).ok(), "validate enum instance");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

void BM_ValidateFormatFields(benchmark::State& state) {
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("object"));
  const auto props = sb.make_object();
  const char* const names[] = {"email", "timestamp", "id", "ip", "site"};
  const char* const formats[] = {"email", "date-time", "uuid", "ipv4", "uri"};
  for (std::size_t i = 0; i < 5; ++i) {
    const auto field = add_type(sb, "string");
    sb.append_member(field, "format", sb.make_string(formats[i]));
    sb.append_member(props, names[i], field);
  }
  sb.append_member(schema_root, "properties", props);
  const auto required = sb.make_array();
  for (std::size_t i = 0; i < 5; ++i) {
    sb.append(required, sb.make_string(names[i]));
  }
  sb.append_member(schema_root, "required", required);
  sb.append_member(schema_root, "additionalProperties", sb.make_boolean(false));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile format schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_object();
  ib.append_member(instance_root, "email", ib.make_string("user@example.com"));
  ib.append_member(instance_root, "timestamp", ib.make_string("2026-12-26T10:30:00Z"));
  ib.append_member(instance_root, "id", ib.make_string("123e4567-e89b-12d3-a456-426614174000"));
  ib.append_member(instance_root, "ip", ib.make_string("192.168.1.1"));
  ib.append_member(instance_root, "site", ib.make_string("https://example.com/path"));
  const auto instance = ib.finish();

  const ValidationOptions options = oascpp::schema::make_format_validation_options();
  require(compiled.value().validate(instance.root(), options).ok(), "validate format instance");
  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view, options)); });
}

struct FormatCase {
  const char* name;
  const char* valid_value;
  const char* invalid_value;
};

// One representative valid and invalid input per standard string format. The
// existing BM_ValidateFormatFields measures a mixed 5-field object; these rows
// isolate a single format through the full validator and through
// evaluate_string_format() directly so std::function/traversal overhead can be
// separated from the format implementation.
const FormatCase kFormatCases[] = {
    {"date-time", "2026-12-26T10:30:00Z", "2026-13-40T25:61:00Z"},
    {"email", "user@example.com", "user@@example..com"},
    {"hostname", "www.example.com", "-bad-.example"},
    {"ipv4", "192.168.1.1", "999.1.1.1"},
    {"ipv6", "2001:db8::1", "2001:db8:::1"},
    {"uuid", "123e4567-e89b-12d3-a456-426614174000", "123e4567-e89b-12d3-a456-42661417400z"},
    {"uri", "https://example.com/path?q=1", "https://exa mple.com"},
    {"uri-reference", "/relative/path?q=1", "http://[::1"},
    {"duration", "P3Y6M4DT12H30M5S", "P-3Y"},
};

void run_validate_format(benchmark::State& state, const FormatCase& test_case, bool valid) {
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("string"));
  sb.append_member(schema_root, "format", sb.make_string(test_case.name));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile single-format schema");

  DocumentBuilder ib;
  static_cast<void>(ib.make_string(valid ? test_case.valid_value : test_case.invalid_value));
  const auto instance = ib.finish();
  const ValidationOptions options = oascpp::schema::make_format_validation_options();
  const auto root_view = instance.root();
  const auto check = compiled.value().validate(root_view, options);
  require(valid ? check.ok() : !check.ok(), valid ? "accept valid format value" : "reject invalid format value");

  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view, options)); });
}

void run_evaluate_format(benchmark::State& state, const FormatCase& test_case, bool valid) {
  const std::string_view value = valid ? test_case.valid_value : test_case.invalid_value;
  const oascpp::schema::RegexValidator no_regex_validator;
  const auto expected =
      valid ? oascpp::schema::FormatResult::valid : oascpp::schema::FormatResult::invalid;
  require(oascpp::schema::detail::evaluate_string_format(test_case.name, value, no_regex_validator) == expected,
          "direct format evaluator result");

  run_counted(state, [&] {
    benchmark::DoNotOptimize(oascpp::schema::detail::evaluate_string_format(test_case.name, value, no_regex_validator));
  });
}

struct FormatBenchmarkRegistrar {
  FormatBenchmarkRegistrar() {
    for (const FormatCase& test_case : kFormatCases) {
      const std::string name = test_case.name;
      benchmark::RegisterBenchmark("BM_ValidateFormat/" + name + "/valid",
                                   [&test_case](benchmark::State& state) { run_validate_format(state, test_case, true); });
      benchmark::RegisterBenchmark("BM_ValidateFormat/" + name + "/invalid",
                                   [&test_case](benchmark::State& state) { run_validate_format(state, test_case, false); });
      benchmark::RegisterBenchmark("BM_EvaluateFormat/" + name + "/valid",
                                   [&test_case](benchmark::State& state) { run_evaluate_format(state, test_case, true); });
      benchmark::RegisterBenchmark("BM_EvaluateFormat/" + name + "/invalid",
                                   [&test_case](benchmark::State& state) { run_evaluate_format(state, test_case, false); });
    }
  }
};

const FormatBenchmarkRegistrar g_format_benchmark_registrar;

void BM_ValidateOneOfBranches(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("object"));
  const auto branches = sb.make_array();
  for (int i = 0; i < count; ++i) {
    const auto branch = sb.make_object();
    sb.append_member(branch, "type", sb.make_string("object"));
    const auto props = sb.make_object();
    const auto kind = add_type(sb, "string");
    sb.append_member(kind, "const", sb.make_string("branch_" + std::to_string(i)));
    sb.append_member(props, "kind", kind);
    const auto value = add_type(sb, "integer");
    sb.append_member(value, "minimum", sb.make_integer(0));
    sb.append_member(props, "value", value);
    sb.append_member(branch, "properties", props);
    const auto required = sb.make_array();
    sb.append(required, sb.make_string("kind"));
    sb.append(required, sb.make_string("value"));
    sb.append_member(branch, "required", required);
    sb.append_member(branch, "additionalProperties", sb.make_boolean(false));
    sb.append(branches, branch);
  }
  sb.append_member(schema_root, "oneOf", branches);
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile oneOf schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_object();
  ib.append_member(instance_root, "kind", ib.make_string("branch_" + std::to_string(count - 1)));
  ib.append_member(instance_root, "value", ib.make_integer(7));
  const auto instance = ib.finish();
  require(compiled.value().validate(instance.root()).ok(), "validate oneOf instance");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

void BM_ValidateUnevaluatedProperties(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("object"));
  const auto all_of = sb.make_array();
  const auto first = sb.make_object();
  const auto first_props = sb.make_object();
  for (int i = 0; i < count / 2; ++i) {
    const auto field = add_type(sb, "integer");
    sb.append_member(first_props, "p_" + std::to_string(i), field);
  }
  sb.append_member(first, "properties", first_props);
  sb.append(all_of, first);
  const auto second = sb.make_object();
  const auto second_props = sb.make_object();
  for (int i = count / 2; i < count; ++i) {
    const auto field = add_type(sb, "integer");
    sb.append_member(second_props, "p_" + std::to_string(i), field);
  }
  sb.append_member(second, "properties", second_props);
  sb.append(all_of, second);
  sb.append_member(schema_root, "allOf", all_of);
  sb.append_member(schema_root, "unevaluatedProperties", sb.make_boolean(false));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile unevaluatedProperties schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_object();
  for (int i = 0; i < count; ++i) {
    ib.append_member(instance_root, "p_" + std::to_string(i), ib.make_integer(i));
  }
  const auto instance = ib.finish();
  require(compiled.value().validate(instance.root()).ok(), "validate unevaluatedProperties instance");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

void BM_ValidateErrorCollection(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("object"));
  const auto props = sb.make_object();
  const auto values = add_type(sb, "array");
  sb.append_member(values, "items", add_type(sb, "integer"));
  sb.append_member(props, "values", values);
  sb.append_member(schema_root, "properties", props);
  const auto required = sb.make_array();
  sb.append(required, sb.make_string("values"));
  sb.append_member(schema_root, "required", required);
  sb.append_member(schema_root, "additionalProperties", sb.make_boolean(false));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile error-path schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_object();
  const auto instance_values = ib.make_array();
  for (int i = 0; i < count; ++i) {
    ib.append(instance_values, ib.make_string("not-an-int"));
  }
  ib.append_member(instance_root, "values", instance_values);
  const auto instance = ib.finish();

  ValidationOptions options;
  options.max_errors = static_cast<std::size_t>(count);
  const auto root_view = instance.root();
  require(!compiled.value().validate(root_view, options).ok(), "reject invalid array");
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view, options)); });
}

// Truncation must stop stored diagnostics at max_errors without turning the
// verdict into a pass. A fixed pool of 1024 failing elements varies only the cap.
void BM_ValidateErrorMaxErrors(benchmark::State& state) {
  constexpr int kInvalidItems = 1024;
  const auto cap = static_cast<std::size_t>(state.range(1));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("array"));
  sb.append_member(schema_root, "items", add_type(sb, "integer"));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile max_errors schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_array();
  for (int i = 0; i < kInvalidItems; ++i) {
    ib.append(instance_root, ib.make_string("bad"));
  }
  const auto instance = ib.finish();
  ValidationOptions options;
  options.max_errors = cap;
  const auto root_view = instance.root();
  const auto expected_errors = std::min<std::size_t>(cap, static_cast<std::size_t>(kInvalidItems));
  require(!compiled.value().validate(root_view, options).ok(), "reject invalid array with max_errors");
  require(compiled.value().validate(root_view, options).error_count() == expected_errors,
          "max_errors caps stored diagnostics");

  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view, options)); });
}

// evaluate() builds annotations/outputs instead of producing only ValidationResult.
// Args select flag (0), basic (1), detailed (2) output formats.
void BM_ValidateInvalidOutputFormat(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  const auto output = static_cast<int>(state.range(1));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("array"));
  sb.append_member(schema_root, "items", add_type(sb, "integer"));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile output-format schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_array();
  for (int i = 0; i < count; ++i) {
    ib.append(instance_root, ib.make_string("bad"));
  }
  const auto instance = ib.finish();
  ValidationOptions options;
  options.max_errors = static_cast<std::size_t>(count);
  options.output_format = static_cast<oascpp::schema::OutputFormat>(output);
  const auto root_view = instance.root();
  const auto check = compiled.value().evaluate(root_view, options);
  require(!check.ok(), "reject invalid array with evaluate()");
  require(check.error_count() == static_cast<std::size_t>(count), "collect every error in evaluate()");

  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().evaluate(root_view, options)); });
}

// Isolates diagnostic string/path copy cost from validation itself.
void BM_ValidationErrorCopy(benchmark::State& state) {
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("object"));
  const auto props = sb.make_object();
  const auto values = add_type(sb, "array");
  sb.append_member(values, "items", add_type(sb, "integer"));
  sb.append_member(props, "values", values);
  sb.append_member(schema_root, "properties", props);
  const auto required = sb.make_array();
  sb.append(required, sb.make_string("values"));
  sb.append_member(schema_root, "required", required);
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile error-copy schema");

  DocumentBuilder ib;
  const auto root = ib.make_object();
  const auto instance_values = ib.make_array();
  ib.append(instance_values, ib.make_string("not-an-int"));
  ib.append_member(root, "values", instance_values);
  const auto instance = ib.finish();
  const auto result = compiled.value().validate(instance.root());
  require(result.error_count() == 1, "produce one diagnostic to copy");
  const oascpp::ValidationError sample = result.errors()[0];

  run_counted(state, [&] {
    oascpp::ValidationError copy = sample;
    benchmark::DoNotOptimize(copy);
  });
}

void BM_ValidationResultCopy(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("array"));
  sb.append_member(schema_root, "items", add_type(sb, "integer"));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile result-copy schema");

  DocumentBuilder ib;
  const auto instance_root = ib.make_array();
  for (int i = 0; i < count; ++i) {
    ib.append(instance_root, ib.make_string("bad"));
  }
  const auto instance = ib.finish();
  ValidationOptions options;
  options.max_errors = static_cast<std::size_t>(count);
  const auto result = compiled.value().validate(instance.root(), options);
  require(result.error_count() == static_cast<std::size_t>(count), "produce diagnostics to copy");

  run_counted(state, [&] {
    oascpp::ValidationResult copy = result;
    benchmark::DoNotOptimize(copy);
  });
}

void BM_ValidateStringLength(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("string"));
  sb.append_member(schema_root, "minLength", sb.make_integer(1));
  sb.append_member(schema_root, "maxLength", sb.make_integer(count));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile string-length schema");

  std::string text;
  text.reserve(static_cast<std::size_t>(count) * 2);
  for (int i = 0; i < count; ++i) {
    text.append("\xCE\xB1");
  }
  DocumentBuilder ib;
  static_cast<void>(ib.make_string(text));
  const auto instance = ib.finish();
  require(compiled.value().validate(instance.root()).ok(), "validate long UTF-8 string");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

// ASCII strings isolate byte scanning from the two-byte UTF-8 code-point
// counting done by BM_ValidateStringLength. The exceeded variant rejects at the
// length check after scanning the whole string.
void BM_ValidateStringAsciiLength(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("string"));
  sb.append_member(schema_root, "minLength", sb.make_integer(1));
  sb.append_member(schema_root, "maxLength", sb.make_integer(count));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile ASCII string-length schema");

  DocumentBuilder ib;
  static_cast<void>(ib.make_string(std::string(static_cast<std::size_t>(count), 'a')));
  const auto instance = ib.finish();
  require(compiled.value().validate(instance.root()).ok(), "validate long ASCII string");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

void BM_ValidateStringLengthExceeded(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto schema_root = sb.make_object();
  sb.append_member(schema_root, "type", sb.make_string("string"));
  sb.append_member(schema_root, "maxLength", sb.make_integer(count));
  auto compiled = Schema::compile(sb.finish());
  require(compiled.has_value(), "compile exceeded string-length schema");

  std::string text;
  text.reserve(static_cast<std::size_t>(count + 1) * 2);
  for (int i = 0; i <= count; ++i) {
    text.append("\xCE\xB1");
  }
  DocumentBuilder ib;
  static_cast<void>(ib.make_string(text));
  const auto instance = ib.finish();
  require(!compiled.value().validate(instance.root()).ok(), "reject overlong UTF-8 string");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(compiled.value().validate(root_view)); });
}

void BM_DecodeLargeArray(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder ib;
  const auto instance_root = ib.make_object();
  const auto values = ib.make_array();
  for (int i = 0; i < count; ++i) {
    ib.append(values, ib.make_integer(i));
  }
  ib.append_member(instance_root, "values", values);
  const auto instance = ib.finish();
  require(oascpp::decode<BenchValues>(instance.root()).has_value(), "decode large array");

  const auto root_view = instance.root();
  run_counted(state, [&] { benchmark::DoNotOptimize(oascpp::decode<BenchValues>(root_view)); });
}

BENCHMARK(BM_CompileSchemaProperties)->Arg(4)->Arg(32)->Arg(128);
BENCHMARK(BM_CompileSchemaRefs)->Arg(8)->Arg(32)->Arg(128);
BENCHMARK(BM_CompileSchemaPatterns)->Arg(8)->Arg(32)->Arg(128);
BENCHMARK(BM_CompileSchemaComposition)->Arg(4)->Arg(16)->Arg(64);
BENCHMARK(BM_CompileSchemaRecursive);
BENCHMARK(BM_CompileSchemaInvalid);
BENCHMARK(BM_CompileSchemaUnresolvedRef);
BENCHMARK(BM_ValidateArrayItems)->Arg(16)->Arg(64)->Arg(256)->Arg(1024)->Arg(4096)->Arg(16384)->Arg(65536);
BENCHMARK(BM_ValidateArrayItemsInvalid)->Arg(64)->Arg(1024)->Arg(16384);
BENCHMARK(BM_ValidateArrayUniqueItems)
    ->Arg(2)
    ->Arg(4)
    ->Arg(8)
    ->Arg(16)
    ->Arg(17)
    ->Arg(32)
    ->Arg(64)
    ->Arg(256)
    ->Arg(1024)
    ->Arg(4096);
BENCHMARK(BM_ValidateArrayUniqueItemsLateDuplicate)->Arg(16)->Arg(64)->Arg(256)->Arg(1024);
BENCHMARK(BM_ValidateArrayUniqueItemsObjects)->Arg(16)->Arg(64)->Arg(256)->Arg(1024);
BENCHMARK(BM_ValidateArrayUniqueItemsStrings)->Arg(16)->Arg(64)->Arg(256)->Arg(1024);
BENCHMARK(BM_ValidateRecursiveTree)->Arg(3)->Arg(5)->Arg(7);
BENCHMARK(BM_ValidateEnumLookup)->Arg(8)->Arg(32)->Arg(128);
BENCHMARK(BM_ValidateFormatFields);
BENCHMARK(BM_ValidateOneOfBranches)->Arg(4)->Arg(16);
BENCHMARK(BM_ValidateUnevaluatedProperties)->Arg(8)->Arg(32);
BENCHMARK(BM_ValidateErrorCollection)->Arg(4)->Arg(32);
BENCHMARK(BM_ValidateErrorMaxErrors)
    ->Args({1024, 0})
    ->Args({1024, 1})
    ->Args({1024, 8})
    ->Args({1024, 100})
    ->Args({1024, 1000000});
BENCHMARK(BM_ValidateInvalidOutputFormat)->Args({32, 0})->Args({32, 1})->Args({32, 2});
BENCHMARK(BM_ValidationErrorCopy);
BENCHMARK(BM_ValidationResultCopy)->Arg(1)->Arg(32)->Arg(256);
BENCHMARK(BM_ValidateStringLength)->Arg(64)->Arg(1024)->Arg(8192)->Arg(65536)->Arg(1048576);
BENCHMARK(BM_ValidateStringAsciiLength)->Arg(64)->Arg(1024)->Arg(8192)->Arg(65536)->Arg(1048576);
BENCHMARK(BM_ValidateStringLengthExceeded)->Arg(1024)->Arg(65536);
BENCHMARK(BM_DecodeLargeArray)->Arg(16)->Arg(64)->Arg(256);

}  // namespace
