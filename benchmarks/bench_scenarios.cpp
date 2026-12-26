// Scenario coverage beyond the original small-object, pattern and decode fixtures:
// schema compilation, array-heavy validation (items/uniqueItems), recursive $ref
// trees, wide enum lookup, format assertion, composition/unevaluated* keywords,
// error-path collection, long UTF-8 string length checks, and decoding a larger
// array payload. Every fixture is built before the timed loop; sizes vary with
// Arg() where the cost is expected to scale with input size.

#include <benchmark/benchmark.h>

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

namespace {

using oascpp::DocumentBuilder;
using oascpp::schema::Schema;
using oascpp::schema::ValidationOptions;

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
  for (auto _ : state) {
    auto compiled = oascpp::schema::compile_schema(document, root_view);
    benchmark::DoNotOptimize(compiled);
  }
}

void BM_ValidateArrayItems(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  DocumentBuilder sb;
  const auto root = sb.make_object();
  const auto props = sb.make_object();
  const auto values = add_type(sb, "array");
  const auto item = add_type(sb, "integer");
  sb.append_member(item, "minimum", sb.make_integer(0));
  sb.append_member(item, "maximum", sb.make_integer(100000));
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
  for (auto _ : state) {
    auto result = compiled.value().validate(root_view);
    benchmark::DoNotOptimize(result);
  }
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
  for (auto _ : state) {
    auto result = compiled.value().validate(root_view);
    benchmark::DoNotOptimize(result);
  }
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
  for (auto _ : state) {
    auto result = compiled.value().validate(root_view);
    benchmark::DoNotOptimize(result);
  }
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
  for (auto _ : state) {
    auto result = compiled.value().validate(root_view);
    benchmark::DoNotOptimize(result);
  }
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
  for (auto _ : state) {
    auto result = compiled.value().validate(root_view);
    benchmark::DoNotOptimize(result);
  }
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
  for (auto _ : state) {
    auto result = compiled.value().validate(root_view, options);
    benchmark::DoNotOptimize(result);
  }
}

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
  for (auto _ : state) {
    auto result = compiled.value().validate(root_view);
    benchmark::DoNotOptimize(result);
  }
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
  for (auto _ : state) {
    auto result = compiled.value().validate(root_view);
    benchmark::DoNotOptimize(result);
  }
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
  for (auto _ : state) {
    auto result = compiled.value().validate(root_view, options);
    benchmark::DoNotOptimize(result);
  }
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
  for (auto _ : state) {
    auto result = compiled.value().validate(root_view);
    benchmark::DoNotOptimize(result);
  }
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
  for (auto _ : state) {
    auto decoded = oascpp::decode<BenchValues>(root_view);
    benchmark::DoNotOptimize(decoded);
  }
}

BENCHMARK(BM_CompileSchemaProperties)->Arg(4)->Arg(32)->Arg(128);
BENCHMARK(BM_ValidateArrayItems)->Arg(16)->Arg(64)->Arg(256);
BENCHMARK(BM_ValidateArrayUniqueItems)->Arg(2)->Arg(4)->Arg(8)->Arg(16)->Arg(17)->Arg(32)->Arg(64)->Arg(256);
BENCHMARK(BM_ValidateArrayUniqueItemsLateDuplicate)->Arg(16)->Arg(64)->Arg(256);
BENCHMARK(BM_ValidateRecursiveTree)->Arg(3)->Arg(5)->Arg(7);
BENCHMARK(BM_ValidateEnumLookup)->Arg(8)->Arg(32)->Arg(128);
BENCHMARK(BM_ValidateFormatFields);
BENCHMARK(BM_ValidateOneOfBranches)->Arg(4)->Arg(16);
BENCHMARK(BM_ValidateUnevaluatedProperties)->Arg(8)->Arg(32);
BENCHMARK(BM_ValidateErrorCollection)->Arg(4)->Arg(32);
BENCHMARK(BM_ValidateStringLength)->Arg(64)->Arg(1024)->Arg(8192);
BENCHMARK(BM_DecodeLargeArray)->Arg(16)->Arg(64)->Arg(256);

}  // namespace
