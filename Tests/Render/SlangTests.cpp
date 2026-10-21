// The Slang compiler and the shader importer, on the CPU: no GPU, no window. They need the library from the Vulkan SDK (slang.dll),
// which CI does not install, so on a machine without it each test says `skipped` and returns (CLAUDE.md, "Testing"): run
// `RenderTests -s` and look for those messages before trusting a green run on a new machine.

#include <algorithm>
#include <cstring>
#include <expected>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assets/AssetDatabase.hpp"
#include "Assets/AssetResources.hpp"
#include "Shaders/SlangCompiler.hpp"
#include "Shaders/SlangImporter.hpp"
#include "Support/AssetFixtures.hpp"

using namespace shaders;

namespace {

/** The compiler is loaded once for the whole program: it takes 120 ms to make. Null, with the reason in `failure`, if this machine has none. */
SlangCompiler *sharedCompiler(std::string &failure) {
  static std::once_flag once;
  static std::unique_ptr<SlangCompiler> compiler;
  static std::string reason;
  std::call_once(once, [] {
    auto made = SlangCompiler::create();
    if (made) {
      compiler = std::move(*made);
    } else {
      reason = made.error();
    }
  });
  failure = reason;
  return compiler.get();
}

#define REQUIRE_COMPILER(name)                                   \
  std::string name##Failure;                                     \
  SlangCompiler *const name = sharedCompiler(name##Failure);     \
  if (name == nullptr) {                                         \
    MESSAGE("skipped: no Slang compiler here: ", name##Failure); \
    return;                                                      \
  }

constexpr char const *commonSource = "float3 tint() { return float3(1.0, 0.5, 0.25); }\n";

std::string triangleSource(std::string_view include = "#include \"common.slang\"") {
  return std::string(include) + R"(
struct VertexOutput { float4 position : SV_Position; };

[shader("vertex")]
VertexOutput vertexMain(uint vertexId : SV_VertexID) {
  float2 corners[3] = { float2(-1.0, -1.0), float2(3.0, -1.0), float2(-1.0, 3.0) };
  VertexOutput output;
  output.position = float4(corners[vertexId], 0.0, 1.0);
  return output;
}

[shader("fragment")]
float4 fragmentMain() : SV_Target { return float4(tint(), 1.0); }
)";
}

SourceLoader loaderOf(std::vector<std::string> &asked, std::string common = commonSource) {
  return [&asked, common = std::move(common)](std::string_view path) -> std::expected<std::string, std::string> {
    asked.emplace_back(path);
    if (path == "shaders/common.slang") {
      return common;
    }
    return std::unexpected("no such file: " + std::string(path));
  };
}

} // namespace

TEST_CASE("a_file_with_two_entry_points_compiles_to_one_module_that_lists_them_with_their_stages") {
  REQUIRE_COMPILER(compiler);
  std::vector<std::string> asked;
  auto const compiled = compiler->compile("shaders/triangle.slang", triangleSource(), loaderOf(asked));
  REQUIRE_MESSAGE(compiled.has_value(), compiled.error());

  std::uint32_t magic = 0;
  REQUIRE(compiled->binary.spirv.size() > 20);
  std::memcpy(&magic, compiled->binary.spirv.data(), sizeof magic);
  CHECK(magic == 0x07230203);
  CHECK(compiled->binary.spirv.size() % 4 == 0);

  REQUIRE(compiled->binary.entries.size() == 2);
  ShaderEntry const *vertex = compiled->binary.find("vertexMain");
  ShaderEntry const *fragment = compiled->binary.find("fragmentMain");
  REQUIRE(vertex != nullptr);
  REQUIRE(fragment != nullptr);
  CHECK(vertex->stage == static_cast<std::uint32_t>(vk::ShaderStageFlagBits::eVertex));
  CHECK(fragment->stage == static_cast<std::uint32_t>(vk::ShaderStageFlagBits::eFragment));
}

TEST_CASE("an_include_is_asked_of_the_loader_by_its_virtual_path_relative_to_the_file_that_includes_it") {
  REQUIRE_COMPILER(compiler);
  std::vector<std::string> asked;
  auto const compiled = compiler->compile("shaders/triangle.slang", triangleSource(), loaderOf(asked));
  REQUIRE_MESSAGE(compiled.has_value(), compiled.error());
  CHECK(std::ranges::count(asked, "shaders/common.slang") >= 1);
  for (std::string const &path : asked) {
    CHECK_MESSAGE(path.find('\\') == std::string::npos, "asked for ", path);
  }
}

TEST_CASE("the_same_text_gives_the_same_spirv_every_time") {
  REQUIRE_COMPILER(compiler);
  std::vector<std::string> asked;
  auto const first = compiler->compile("shaders/triangle.slang", triangleSource(), loaderOf(asked));
  auto const second = compiler->compile("shaders/triangle.slang", triangleSource(), loaderOf(asked));
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  CHECK(first->binary.spirv == second->binary.spirv);
}

TEST_CASE("a_change_in_an_include_changes_the_module") {
  REQUIRE_COMPILER(compiler);
  std::vector<std::string> asked;
  auto const before = compiler->compile("shaders/triangle.slang", triangleSource(), loaderOf(asked));
  auto const after =
      compiler->compile("shaders/triangle.slang", triangleSource(), loaderOf(asked, "float3 tint() { return float3(0.0, 1.0, 0.0); }\n"));
  REQUIRE(before.has_value());
  REQUIRE(after.has_value());
  CHECK(before->binary.spirv != after->binary.spirv);
}

TEST_CASE("a_mistake_in_the_source_is_an_error_that_names_the_file_and_the_line") {
  REQUIRE_COMPILER(compiler);
  std::vector<std::string> asked;
  std::string const source = "// line 1\n// line 2\nfloat4 broken( { return 1; }\n";
  auto const compiled = compiler->compile("shaders/broken.slang", source, loaderOf(asked));
  REQUIRE_FALSE(compiled.has_value());
  CHECK(compiled.error().contains("shaders/broken.slang"));
  CHECK_MESSAGE(compiled.error().contains("shaders/broken.slang:3:"), compiled.error());
  CHECK(compiled.error().contains("error"));
}

TEST_CASE("an_include_the_loader_cannot_find_is_an_error_and_not_a_crash") {
  REQUIRE_COMPILER(compiler);
  std::vector<std::string> asked;
  auto const compiled = compiler->compile("shaders/triangle.slang", triangleSource("#include \"missing.slang\""), loaderOf(asked));
  REQUIRE_FALSE(compiled.has_value());
  CHECK(compiled.error().contains("missing.slang"));
  CHECK(std::ranges::count(asked, "shaders/missing.slang") >= 1);
}

TEST_CASE("a_file_with_no_entry_point_is_refused_with_a_reason_that_says_so") {
  REQUIRE_COMPILER(compiler);
  std::vector<std::string> asked;
  auto const compiled = compiler->compile("shaders/library.slang", "float3 tint() { return float3(1.0); }\n", loaderOf(asked));
  REQUIRE_FALSE(compiled.has_value());
  CHECK(compiled.error().contains("no entry point"));
}

namespace {

/** The chain the application's frame runs for shaders, with no GPU: an edit in memory, rescan, apply, import, dispatch. */
struct ShaderWorld {
  ShaderWorld() {
    setup.files.set("shaders/common.slang", commonSource);
    setup.files.set("shaders/triangle.slang", triangleSource());
    database = std::make_unique<assets::AssetDatabase>(setup.config());
    REQUIRE(database->addImporter(std::make_unique<SlangImporter>()));
    setup.files.files.rescan();
    database->scan();
    resources = std::make_unique<assets::AssetResources<ShaderBinary>>(*database, setup.bus, shaderDecoder());
  }

  void frame() {
    database->apply(setup.files.files.rescan());
    database->waitIdle();
    database->update();
    setup.bus.dispatch();
  }

  support::Setup setup;
  std::unique_ptr<assets::AssetDatabase> database;
  std::unique_ptr<assets::AssetResources<ShaderBinary>> resources;
};

} // namespace

TEST_CASE("a_shader_is_an_asset_that_reloads_when_the_file_or_a_file_it_includes_changes") {
  REQUIRE_COMPILER(compiler);
  ShaderWorld world;
  auto shader = world.resources->acquire("shaders/triangle.slang");
  REQUIRE_MESSAGE(shader.isReady(), shader.error());
  std::uint32_t const first = shader.version();
  std::vector<std::uint8_t> const firstCode = shader->spirv;
  CHECK(shader->entries.size() == 2);

  // The include is a dependency of the shader, so the shader is what is imported again when it changes.
  CHECK(world.database->dependentsOf("shaders/common.slang") == std::vector<std::string>{"shaders/triangle.slang"});
  world.setup.files.set("shaders/common.slang", "float3 tint() { return float3(0.0, 1.0, 0.0); }\n");
  world.frame();
  CHECK(shader.version() > first);
  CHECK(shader->spirv != firstCode);

  // The shader's own file.
  std::uint32_t const second = shader.version();
  std::string edited = triangleSource();
  edited.replace(edited.find("tint()"), 6, "tint() * 0.5");
  world.setup.files.set("shaders/triangle.slang", edited);
  world.frame();
  CHECK(shader.version() > second);
}

TEST_CASE("a_shader_that_does_not_compile_keeps_the_last_good_module_and_says_why_and_a_fix_brings_it_back") {
  REQUIRE_COMPILER(compiler);
  ShaderWorld world;
  auto shader = world.resources->acquire("shaders/triangle.slang");
  REQUIRE_MESSAGE(shader.isReady(), shader.error());
  std::vector<std::uint8_t> const good = shader->spirv;
  std::uint32_t const version = shader.version();

  world.setup.files.set("shaders/triangle.slang", "// 1\n// 2\nfloat4 broken( { }\n");
  world.frame();
  auto const info = world.database->info("shaders/triangle.slang");
  REQUIRE(info.has_value());
  CHECK(info->status == assets::Status::Failed);
  CHECK(info->error.contains("triangle.slang"));
  CHECK(shader.isReady());
  CHECK(shader->spirv == good);
  CHECK(shader.version() == version);

  world.setup.files.set("shaders/triangle.slang", triangleSource());
  world.frame();
  CHECK(world.database->info("shaders/triangle.slang")->status == assets::Status::Ready);
  CHECK(shader->spirv == good);
}
