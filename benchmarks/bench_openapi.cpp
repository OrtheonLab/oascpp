// OpenAPI parse and compile benchmarks. Compile rows consume a ParsedDocument
// built outside the timed loop (the copy of that document is measured separately
// as BM_OpenApiDocumentCopy so the copy can be subtracted from compile time).
// Parse/load rows require the optional nlohmann/json or yaml-cpp adapter and are
// compiled out when the adapter is unavailable.

#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <oascpp/document_builder.hpp>
#include <oascpp/openapi/openapi.hpp>
#include <oascpp/schema/schema.hpp>
#include <string>
#include <string_view>

#include "allocation_counter.hpp"

#if __has_include(<oascpp/adapters/nlohmann_json.hpp>)
#include <oascpp/adapters/nlohmann_json.hpp>
#endif
#if __has_include(<oascpp/adapters/yaml_cpp.hpp>)
#include <oascpp/adapters/yaml_cpp.hpp>
#endif

namespace {

void require(bool condition, const char* what) {
  if (!condition) {
    std::fprintf(stderr, "Benchmark setup check failed: %s\n", what);
    std::exit(1);
  }
}

oascpp::DocumentBuilder::NodeId add_type(oascpp::DocumentBuilder& b, std::string_view type_name) {
  const auto node = b.make_object();
  b.append_member(node, "type", b.make_string(type_name));
  return node;
}

oascpp::DocumentBuilder::NodeId add_ref(oascpp::DocumentBuilder& b, std::string_view target) {
  const auto node = b.make_object();
  b.append_member(node, "$ref", b.make_string(target));
  return node;
}

// Builds an OpenAPI 3.1 description with count paths and count component schemas.
oascpp::ParsedDocument build_openapi_doc(int count) {
  oascpp::DocumentBuilder b;
  const auto root = b.make_object();
  b.append_member(root, "openapi", b.make_string("3.1.0"));

  const auto info = b.make_object();
  b.append_member(info, "title", b.make_string("Bench API"));
  b.append_member(info, "version", b.make_string("1.0.0"));
  b.append_member(root, "info", info);

  const auto paths = b.make_object();
  for (int i = 0; i < count; ++i) {
    const std::string suffix = std::to_string(i);
    const auto path_item = b.make_object();
    const auto post = b.make_object();
    b.append_member(post, "operationId", b.make_string("op_" + suffix));

    const auto request_body = b.make_object();
    b.append_member(request_body, "required", b.make_boolean(true));
    const auto content = b.make_object();
    const auto media = b.make_object();
    b.append_member(media, "schema", add_ref(b, "#/components/schemas/Schema_" + suffix));
    b.append_member(content, "application/json", media);
    b.append_member(request_body, "content", content);
    b.append_member(post, "requestBody", request_body);

    const auto responses = b.make_object();
    const auto ok = b.make_object();
    b.append_member(ok, "description", b.make_string("ok"));
    b.append_member(responses, "200", ok);
    b.append_member(post, "responses", responses);
    b.append_member(path_item, "post", post);
    b.append_member(paths, "/op_" + suffix, path_item);
  }
  b.append_member(root, "paths", paths);

  const auto components = b.make_object();
  const auto schemas = b.make_object();
  for (int i = 0; i < count; ++i) {
    const std::string suffix = std::to_string(i);
    const auto schema = b.make_object();
    b.append_member(schema, "type", b.make_string("object"));
    const auto props = b.make_object();
    b.append_member(props, "id", add_type(b, "integer"));
    b.append_member(props, "label", add_type(b, "string"));
    b.append_member(schema, "properties", props);
    const auto required = b.make_array();
    b.append(required, b.make_string("id"));
    b.append_member(schema, "required", required);
    b.append_member(schemas, "Schema_" + suffix, schema);
  }
  b.append_member(components, "schemas", schemas);
  b.append_member(root, "components", components);
  return b.finish();
}

std::string build_openapi_json(int count) {
  // No serializer exists in the library; produce the equivalent JSON text directly.
  std::string out;
  out.reserve(static_cast<std::size_t>(count) * 512 + 256);
  out += R"({"openapi":"3.1.0","info":{"title":"Bench API","version":"1.0.0"},"paths":{)";
  for (int i = 0; i < count; ++i) {
    if (i != 0) {
      out += ',';
    }
    const std::string suffix = std::to_string(i);
    out += "\"/op_" + suffix + "\":{\"post\":{\"operationId\":\"op_" + suffix +
           "\",\"requestBody\":{\"required\":true,\"content\":{\"application/json\":{\"schema\":{\"$ref\":\"#/components/schemas/Schema_" +
           suffix + "\"}}}},\"responses\":{\"200\":{\"description\":\"ok\"}}}}";
  }
  out += R"(},"components":{"schemas":{)";
  for (int i = 0; i < count; ++i) {
    if (i != 0) {
      out += ',';
    }
    const std::string suffix = std::to_string(i);
    out += "\"Schema_" + suffix +
           "\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"integer\"},\"label\":{\"type\":\"string\"}},\"required\":[\"id\"]}";
  }
  out += "}}}";
  return out;
}

std::string build_openapi_yaml(int count) {
  std::string out;
  out.reserve(static_cast<std::size_t>(count) * 300 + 256);
  out += "openapi: 3.1.0\ninfo:\n  title: Bench API\n  version: 1.0.0\npaths:\n";
  for (int i = 0; i < count; ++i) {
    const std::string suffix = std::to_string(i);
    out += "  /op_" + suffix + ":\n    post:\n      operationId: op_" + suffix +
           "\n      requestBody:\n        required: true\n        content:\n          application/json:\n            schema:\n              $ref: '#/components/schemas/Schema_" +
           suffix +
           "'\n      responses:\n        '200':\n          description: ok\n";
  }
  out += "components:\n  schemas:\n";
  for (int i = 0; i < count; ++i) {
    const std::string suffix = std::to_string(i);
    out += "    Schema_" + suffix +
           ":\n      type: object\n      properties:\n        id:\n          type: integer\n        label:\n          type: string\n      required:\n        - id\n";
  }
  return out;
}

std::string build_schema_json(int count) {
  std::string out = R"({"type":"object","properties":{)";
  for (int i = 0; i < count; ++i) {
    if (i != 0) {
      out += ',';
    }
    const std::string suffix = std::to_string(i);
    out += R"("prop_)" + suffix + R"(":{"type":"integer","minimum":0})";
  }
  out += R"(},"required":[)";
  for (int i = 0; i < count; ++i) {
    if (i != 0) {
      out += ',';
    }
    out += R"("prop_)" + std::to_string(i) + R"(")";
  }
  out += R"(],"additionalProperties":false})";
  return out;
}

void BM_OpenApiCompile(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  const auto source = build_openapi_doc(count);
  auto check = oascpp::openapi::Document::compile(source);
  require(check.has_value(), "compile OpenAPI document");
  require(check.value().operations().size() == static_cast<std::size_t>(count), "OpenAPI operation count");

  oascpp_bench::run_counted(state, [&] {
    auto compiled = oascpp::openapi::Document::compile(source);
    benchmark::DoNotOptimize(compiled);
  });
}

void BM_OpenApiDocumentCopy(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  const auto source = build_openapi_doc(count);
  require(source.node_count() > 0, "build OpenAPI document");

  oascpp_bench::run_counted(state, [&] {
    oascpp::ParsedDocument copy = source;
    benchmark::DoNotOptimize(copy);
  });
}

#if defined(OASCPP_HAS_NLOHMANN_JSON) && OASCPP_HAS_NLOHMANN_JSON

void BM_ParseOpenApiJson(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  const std::string text = build_openapi_json(count);
  const auto parsed = oascpp::adapters::nlohmann_json::try_parse(text);
  require(parsed.has_value(), "parse OpenAPI JSON");
  auto check = oascpp::openapi::Document::compile(parsed.value());
  require(check.has_value(), "compile parsed OpenAPI JSON");

  oascpp_bench::run_counted(state, [&] {
    auto doc = oascpp::adapters::nlohmann_json::parse(text);
    benchmark::DoNotOptimize(doc);
  });
}

void BM_LoadOpenApiJson(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  const std::string text = build_openapi_json(count);
  const auto check = oascpp::adapters::nlohmann_json::load_openapi(text);
  require(check.has_value(), "load OpenAPI JSON");

  oascpp_bench::run_counted(state, [&] {
    auto loaded = oascpp::adapters::nlohmann_json::load_openapi(text);
    benchmark::DoNotOptimize(loaded);
  });
}

void BM_LoadSchemaJson(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  const std::string text = build_schema_json(count);
  const auto check = oascpp::adapters::nlohmann_json::load_schema(text);
  require(check.has_value(), "load schema JSON");

  oascpp_bench::run_counted(state, [&] {
    auto loaded = oascpp::adapters::nlohmann_json::load_schema(text);
    benchmark::DoNotOptimize(loaded);
  });
}

#endif  // OASCPP_HAS_NLOHMANN_JSON

#if defined(OASCPP_HAS_YAML_CPP) && OASCPP_HAS_YAML_CPP

void BM_ParseOpenApiYaml(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  const std::string text = build_openapi_yaml(count);
  const auto parsed = oascpp::adapters::yaml_cpp::try_parse(text);
  require(parsed.has_value(), "parse OpenAPI YAML");
  auto check = oascpp::openapi::Document::compile(parsed.value());
  require(check.has_value(), "compile parsed OpenAPI YAML");

  oascpp_bench::run_counted(state, [&] {
    auto doc = oascpp::adapters::yaml_cpp::parse(text);
    benchmark::DoNotOptimize(doc);
  });
}

void BM_LoadOpenApiYaml(benchmark::State& state) {
  const auto count = static_cast<int>(state.range(0));
  const std::string text = build_openapi_yaml(count);
  const auto check = oascpp::adapters::yaml_cpp::load_openapi(text);
  require(check.has_value(), "load OpenAPI YAML");

  oascpp_bench::run_counted(state, [&] {
    auto loaded = oascpp::adapters::yaml_cpp::load_openapi(text);
    benchmark::DoNotOptimize(loaded);
  });
}

#endif  // OASCPP_HAS_YAML_CPP

}  // namespace

BENCHMARK(BM_OpenApiCompile)->Arg(1)->Arg(8)->Arg(32);
BENCHMARK(BM_OpenApiDocumentCopy)->Arg(1)->Arg(8)->Arg(32);
#if defined(OASCPP_HAS_NLOHMANN_JSON) && OASCPP_HAS_NLOHMANN_JSON
BENCHMARK(BM_ParseOpenApiJson)->Arg(1)->Arg(8)->Arg(32);
BENCHMARK(BM_LoadOpenApiJson)->Arg(1)->Arg(8)->Arg(32);
BENCHMARK(BM_LoadSchemaJson)->Arg(4)->Arg(32)->Arg(128);
#endif
#if defined(OASCPP_HAS_YAML_CPP) && OASCPP_HAS_YAML_CPP
BENCHMARK(BM_ParseOpenApiYaml)->Arg(1)->Arg(8)->Arg(32);
BENCHMARK(BM_LoadOpenApiYaml)->Arg(1)->Arg(8)->Arg(32);
#endif
