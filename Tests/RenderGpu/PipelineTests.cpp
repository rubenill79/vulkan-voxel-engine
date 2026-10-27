// The pipeline library on a real GPU: built on a job, found by description, rebuilt when the shader changes with the old one retired
// behind the frames that may still use it, a broken edit keeping the last good pipeline, and the driver's cache kept in a file.
// Offscreen only; no window. The shader is the bindless test's: it shows `textures[push.texture]`, which is grey for slot 1.

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "BindlessRig.hpp"
#include "Logging/Log.hpp"
#include "RHI/Pipelines.hpp"
#include "Support/TempDir.hpp"

using namespace gpurig;

namespace {

/** The slot that holds the grey "loading" image: a pipeline made from the plain shader draws it grey. */
constexpr std::uint32_t greySlot = 1;

/** The bindless shader with its fragment colour multiplied: grey (128) in red only. */
std::string redTinted() {
  std::string text = bindlessShader;
  std::string const from = "return textures[NonUniformResourceIndex(push.texture)].Sample(samplers[NonUniformResourceIndex(push.sampler)], input.uv);";
  auto const at = text.find(from);
  REQUIRE(at != std::string::npos);
  text.replace(at, from.size(), "return textures[NonUniformResourceIndex(push.texture)].Sample(samplers[NonUniformResourceIndex(push.sampler)], input.uv) * float4(1.0, 0.0, 0.0, 1.0);");
  return text;
}

/** The bindless shader with its alpha halved, to see what blending does with it. */
std::string halfAlpha() {
  std::string text = bindlessShader;
  std::string const from = "return textures[NonUniformResourceIndex(push.texture)].Sample(samplers[NonUniformResourceIndex(push.sampler)], input.uv);";
  auto const at = text.find(from);
  REQUIRE(at != std::string::npos);
  text.replace(at, from.size(), "return textures[NonUniformResourceIndex(push.texture)].Sample(samplers[NonUniformResourceIndex(push.sampler)], input.uv) * float4(1.0, 1.0, 1.0, 0.5);");
  return text;
}

/** The bindless shader with its two entry points under other names. */
std::string renamedEntries() {
  std::string text = bindlessShader;
  for (auto const &[from, to] : {std::pair<std::string, std::string>{"vertexMain", "vsMain"}, {"fragmentMain", "psMain"}}) {
    auto const at = text.find(from);
    REQUIRE(at != std::string::npos);
    text.replace(at, from.size(), to);
  }
  return text;
}

/** The same module with no fragment entry: the module is valid and the pipeline cannot be made from it. */
std::string noFragment() {
  return R"([[vk::binding(0, 0)]] Texture2D<float4> textures[];
[[vk::binding(1, 0)]] SamplerState samplers[];
struct Push { uint texture; uint sampler; };
[[vk::push_constant]] ConstantBuffer<Push> push;
struct VertexOutput { float4 position : SV_Position; float2 uv : TEXCOORD0; };
[shader("vertex")]
VertexOutput vertexMain(uint vertexId : SV_VertexID) {
  VertexOutput output;
  output.position = float4(0.0, 0.0, 0.0, 1.0);
  output.uv = float2(0.0, 0.0);
  return output;
}
)";
}

GraphicsPipelineDesc descFor(Rig &rig) {
  GraphicsPipelineDesc desc;
  desc.shader = "shaders/bindless.slang";
  desc.colorFormat = rig.target->format();
  return desc;
}

/** The first pixel of a drawn target. */
Pixel firstPixel(std::vector<std::uint8_t> const &pixels) { return at(pixels, side, 0, 0); }

struct Library {
  Library(gpu::World &world, Rig &rig, PipelineLibrary::Options options = {}, jobs::JobSystem *own = nullptr) {
    auto made = PipelineLibrary::create(*world.device, rig.set->pipelineLayout(), own ? *own : rig.shaders.setup.jobs, *rig.shaders.resources, options);
    REQUIRE_MESSAGE(made.has_value(), made.error());
    library = std::move(*made);
  }

  std::unique_ptr<PipelineLibrary> library;
};

std::size_t errorsAbout(std::shared_ptr<logging::MemorySink> const &sink, std::string_view part) {
  std::size_t count = 0;
  for (logging::MemorySink::Entry const &entry : sink->entries()) {
    if (entry.channel == "render.pipelines" && entry.level >= logging::Level::Error && entry.message.find(part) != std::string::npos) {
      ++count;
    }
  }
  return count;
}

std::vector<std::uint8_t> readBytes(std::filesystem::path const &file) {
  std::ifstream in(file, std::ios::binary);
  return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/** Whether a cache blob carries this device's vendor, device and driver identification. */
bool belongsToThisDevice(gpu::World &world, std::vector<std::uint8_t> const &bytes) {
  vk::PhysicalDeviceProperties const properties = world.device->physical().getProperties();
  std::array<std::uint8_t, VK_UUID_SIZE> uuid{};
  std::memcpy(uuid.data(), properties.pipelineCacheUUID.data(), VK_UUID_SIZE);
  return pipelineCacheMatches(bytes, properties.vendorID, properties.deviceID, uuid);
}

} // namespace

TEST_CASE("a_pipeline_is_not_ready_when_first_asked_for_is_built_on_a_job_and_then_draws") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  Library lib(world, *rig);
  GraphicsPipelineDesc const desc = descFor(*rig);

  CHECK(lib.library->get(desc) == vk::Pipeline{});
  CHECK(lib.library->stats().notReady == 1);
  CHECK(lib.library->stats().entries == 1);
  lib.library->waitIdle();
  vk::Pipeline const pipeline = lib.library->get(desc);
  REQUIRE(pipeline != vk::Pipeline{});
  CHECK(lib.library->stats().built == 1);
  CHECK(lib.library->stats().swapped == 0);
  CHECK(lib.library->stats().inFlight == 0);
  // Asking again gives the same one and queues nothing.
  CHECK(lib.library->get(desc) == pipeline);
  CHECK(lib.library->stats().notReady == 1);

  CHECK(near(firstPixel(rig->draw({greySlot, nearestClamp}, pipeline)), grey));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_pipeline_that_is_asked_for_again_while_it_builds_is_built_once") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  // No workers: nothing runs until `waitIdle`, so every `get` below sees the build in flight.
  jobs::JobSystem none(0);
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  Library lib(world, *rig, {}, &none);
  GraphicsPipelineDesc const desc = descFor(*rig);
  for (int i = 0; i < 5; ++i) {
    CHECK(lib.library->get(desc) == vk::Pipeline{});
  }
  CHECK(lib.library->stats().inFlight == 1);
  CHECK(lib.library->stats().notReady == 5);
  // The line that says the draws are skipped is written once for the pipeline, not once for each frame.
  std::size_t said = 0;
  for (logging::MemorySink::Entry const &entry : sink->entries()) {
    if (entry.channel == "render.pipelines" && entry.message.find("is not ready") != std::string::npos) {
      ++said;
    }
  }
  CHECK(said == 1);
  lib.library->waitIdle();
  CHECK(lib.library->stats().built == 1);
  CHECK(lib.library->stats().inFlight == 0);
  CHECK(lib.library->get(desc) != vk::Pipeline{});
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_library_destroyed_with_a_build_in_flight_finishes_the_build_first") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  // No workers: the job stays queued until someone runs it, and only the library's destructor is left to.
  jobs::JobSystem none(0);
  {
    Library lib(world, *rig, {}, &none);
    CHECK(lib.library->get(descFor(*rig)) == vk::Pipeline{});
    CHECK(lib.library->stats().inFlight == 1);
  }
  std::uint64_t finished = 0;
  for (jobs::JobSystem::Stats::Kind const &kind : none.sampleStats().kinds) {
    if (kind.label != nullptr && std::string_view(kind.label) == "pipeline build") {
      finished += kind.finished;
    }
  }
  CHECK(finished == 1);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_edit_of_the_shader_builds_a_new_pipeline_beside_the_old_and_retires_the_old_behind_the_frame_that_records_it") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  Library lib(world, *rig);
  GraphicsPipelineDesc const desc = descFor(*rig);
  lib.library->get(desc);
  lib.library->waitIdle();
  vk::Pipeline const first = lib.library->get(desc);
  REQUIRE(first != vk::Pipeline{});
  CHECK(near(firstPixel(rig->draw({greySlot, nearestClamp}, first)), grey));

  rig->shaders.put(redTinted());
  rig->shaders.edit();
  // The library has not looked yet: the old pipeline is the one it gives.
  CHECK(lib.library->get(desc) == first);
  lib.library->update();
  CHECK(lib.library->stats().inFlight == 1);
  // While the new one builds, the old one is still the one it gives, and still draws.
  CHECK(lib.library->get(desc) == first);
  CHECK(near(firstPixel(rig->draw({greySlot, nearestClamp}, first)), grey));

  // A frame records the old pipeline; the new one is installed before that frame is submitted. The old pipeline must live until the
  // frame has completed: the validation layer says so if it does not.
  Frame frame = rig->loop.begin();
  rig->record(frame, *rig->target, {greySlot, nearestClamp}, first);
  lib.library->waitIdle();
  vk::Pipeline const second = lib.library->get(desc);
  CHECK(second != first);
  CHECK(lib.library->stats().built == 2);
  CHECK(lib.library->stats().swapped == 1);
  rig->loop.submit(frame);
  rig->loop.waitIdle();
  std::span<std::uint8_t const> const old = rig->target->pixels();
  CHECK(near(at(old, side, 0, 0), grey));

  CHECK(near(firstPixel(rig->draw({greySlot, nearestClamp}, second)), Pixel{128, 0, 0, 255}));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("an_edit_made_while_a_rebuild_is_in_flight_waits_for_it_and_the_newest_version_is_built_next") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  // No workers: the first rebuild stays in flight until `waitIdle`, whatever the edits do meanwhile.
  jobs::JobSystem none(0);
  Library lib(world, *rig, {}, &none);
  GraphicsPipelineDesc const desc = descFor(*rig);
  lib.library->get(desc);
  lib.library->waitIdle();
  REQUIRE(lib.library->stats().built == 1);

  rig->shaders.put(redTinted());
  rig->shaders.edit();
  lib.library->update();
  CHECK(lib.library->stats().inFlight == 1);
  rig->shaders.put(halfAlpha());
  rig->shaders.edit();
  lib.library->update();
  // The newer edit does not start a second build beside the first.
  CHECK(lib.library->stats().inFlight == 1);
  lib.library->waitIdle();
  CHECK(lib.library->stats().built == 2);
  // It is built when the first has been installed and the library looks again.
  lib.library->update();
  CHECK(lib.library->stats().inFlight == 1);
  lib.library->waitIdle();
  CHECK(lib.library->stats().built == 3);
  CHECK(lib.library->stats().swapped == 2);
  lib.library->update();
  CHECK(lib.library->stats().inFlight == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_shader_that_cannot_make_the_pipeline_keeps_the_last_good_one_and_is_not_tried_again_until_it_changes") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  Library lib(world, *rig);
  GraphicsPipelineDesc const desc = descFor(*rig);
  lib.library->get(desc);
  lib.library->waitIdle();
  vk::Pipeline const good = lib.library->get(desc);
  REQUIRE(good != vk::Pipeline{});

  rig->shaders.put(noFragment());
  rig->shaders.edit();
  lib.library->update();
  lib.library->waitIdle();
  CHECK(lib.library->stats().failed == 1);
  CHECK(lib.library->stats().built == 1);
  CHECK(lib.library->get(desc) == good);
  CHECK(errorsAbout(sink, "last good one stays") == 1);
  CHECK(errorsAbout(sink, "no entry points") == 1);
  // Nothing changes, so nothing is tried: many frames later it is still one failure.
  for (int i = 0; i < 20; ++i) {
    lib.library->update();
    CHECK(lib.library->get(desc) == good);
  }
  lib.library->waitIdle();
  CHECK(lib.library->stats().failed == 1);
  CHECK(near(firstPixel(rig->draw({greySlot, nearestClamp}, good)), grey));

  // A repaired shader is a new version and builds.
  rig->shaders.put(redTinted());
  rig->shaders.edit();
  lib.library->update();
  lib.library->waitIdle();
  CHECK(lib.library->stats().built == 2);
  CHECK(lib.library->stats().swapped == 1);
  CHECK(near(firstPixel(rig->draw({greySlot, nearestClamp}, lib.library->get(desc))), Pixel{128, 0, 0, 255}));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_description_whose_first_build_fails_gives_no_pipeline_and_is_built_only_once") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  Library lib(world, *rig);
  GraphicsPipelineDesc desc = descFor(*rig);
  desc.fragmentEntry = "fragmentMissing";
  GraphicsPipelineDesc other = descFor(*rig);
  other.vertexEntry = "vertexMissing";
  for (int i = 0; i < 10; ++i) {
    CHECK(lib.library->get(desc) == vk::Pipeline{});
    CHECK(lib.library->get(other) == vk::Pipeline{});
    lib.library->update();
    lib.library->waitIdle();
  }
  CHECK(lib.library->stats().failed == 2);
  CHECK(lib.library->stats().built == 0);
  CHECK(errorsAbout(sink, "fragmentMissing") == 1);
  CHECK(errorsAbout(sink, "vertexMissing") == 1);
  CHECK(errorsAbout(sink, "last good one stays") == 0);
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_shader_that_is_not_there_gives_no_pipeline_until_the_file_appears") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  Library lib(world, *rig);
  GraphicsPipelineDesc desc = descFor(*rig);
  desc.shader = "shaders/later.slang";
  for (int i = 0; i < 5; ++i) {
    CHECK(lib.library->get(desc) == vk::Pipeline{});
    lib.library->update();
  }
  CHECK(lib.library->stats().inFlight == 0);
  CHECK(lib.library->stats().failed == 0);

  rig->shaders.setup.files.set("shaders/later.slang", bindlessShader);
  rig->shaders.edit();
  // The file is there now, but `update` alone starts nothing: a pipeline is built because a draw asked for it.
  lib.library->update();
  CHECK(lib.library->stats().inFlight == 0);
  CHECK(lib.library->stats().built == 0);
  CHECK(lib.library->get(desc) == vk::Pipeline{});
  lib.library->waitIdle();
  vk::Pipeline const pipeline = lib.library->get(desc);
  REQUIRE(pipeline != vk::Pipeline{});
  CHECK(near(firstPixel(rig->draw({greySlot, nearestClamp}, pipeline)), grey));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("several_descriptions_asked_for_together_each_get_their_own_pipeline") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  Library lib(world, *rig);
  std::vector<GraphicsPipelineDesc> descs;
  for (vk::CullModeFlagBits const cull : {vk::CullModeFlagBits::eNone, vk::CullModeFlagBits::eBack, vk::CullModeFlagBits::eFront}) {
    for (bool const blend : {false, true}) {
      GraphicsPipelineDesc desc = descFor(*rig);
      desc.cull = cull;
      desc.alphaBlend = blend;
      descs.push_back(desc);
    }
  }
  for (GraphicsPipelineDesc const &desc : descs) {
    lib.library->get(desc);
  }
  CHECK(lib.library->stats().entries == 6);
  lib.library->waitIdle();
  std::vector<vk::Pipeline> pipelines;
  for (GraphicsPipelineDesc const &desc : descs) {
    pipelines.push_back(lib.library->get(desc));
    CHECK(pipelines.back() != vk::Pipeline{});
  }
  CHECK(lib.library->stats().built == 6);
  for (std::size_t i = 0; i < pipelines.size(); ++i) {
    for (std::size_t j = i + 1; j < pipelines.size(); ++j) {
      CHECK(pipelines[i] != pipelines[j]);
    }
  }
  // The blended and unblended ones with no culling both draw the opaque grey over the cleared target.
  CHECK(near(firstPixel(rig->draw({greySlot, nearestClamp}, pipelines[0])), grey));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_pipeline_cache_is_written_once_when_the_builds_have_settled_and_read_back_by_the_next_library") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  support::TempDir dir;
  std::filesystem::path const file = dir.at("cache/pipelines.bin");
  {
    Library lib(world, *rig, {.cacheFile = file});
    CHECK(lib.library->stats().cacheBytesLoaded == 0);
    lib.library->get(descFor(*rig));
    lib.library->waitIdle();
    CHECK(lib.library->stats().cacheSaves == 0);
    lib.library->update();
    CHECK(lib.library->stats().cacheSaves == 1);
    CHECK(std::filesystem::exists(file));
    // Nothing new was built: no second write.
    lib.library->update();
    lib.library->update();
    CHECK(lib.library->stats().cacheSaves == 1);
  }
  std::uintmax_t const size = std::filesystem::file_size(file);
  CHECK(size > 16 + VK_UUID_SIZE);
  CHECK_FALSE(std::filesystem::exists(file.string() + ".tmp"));

  CHECK(belongsToThisDevice(world, readBytes(file)));

  {
    Library lib(world, *rig, {.cacheFile = file});
    CHECK(lib.library->stats().cacheBytesLoaded == size);
    GraphicsPipelineDesc const desc = descFor(*rig);
    lib.library->get(desc);
    lib.library->waitIdle();
    CHECK(near(firstPixel(rig->draw({greySlot, nearestClamp}, lib.library->get(desc))), grey));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_cache_file_from_another_driver_or_cut_short_is_dropped_and_replaced") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  support::TempDir dir;
  std::filesystem::path const file = dir.at("pipelines.bin");
  {
    Library lib(world, *rig, {.cacheFile = file});
    lib.library->get(descFor(*rig));
    lib.library->waitIdle();
  }
  std::uintmax_t const size = std::filesystem::file_size(file);
  REQUIRE(size > 16 + VK_UUID_SIZE);

  std::vector<std::uint8_t> const good = readBytes(file);
  REQUIRE(good.size() == size);
  CHECK(belongsToThisDevice(world, good));
  auto const write = [&](std::vector<std::uint8_t> const &bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<char const *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  };

  std::vector<std::uint8_t> otherDriver = good;
  otherDriver[16] ^= 0xFF;
  std::vector<std::uint8_t> cut(good.begin(), good.begin() + 10);
  std::vector<std::uint8_t> garbage(500, 0xAB);
  for (std::vector<std::uint8_t> const *bytes : {&otherDriver, &cut, &garbage}) {
    write(*bytes);
    {
      Library lib(world, *rig, {.cacheFile = file});
      CHECK(lib.library->stats().cacheBytesLoaded == 0);
      GraphicsPipelineDesc const desc = descFor(*rig);
      lib.library->get(desc);
      lib.library->waitIdle();
      CHECK(near(firstPixel(rig->draw({greySlot, nearestClamp}, lib.library->get(desc))), grey));
    }
    // The destructor wrote a file of this driver's over the bad one.
    CHECK(belongsToThisDevice(world, readBytes(file)));
  }
  // A cache file that is not there at all is no trouble either.
  std::filesystem::remove(file);
  {
    Library lib(world, *rig, {.cacheFile = file});
    CHECK(lib.library->stats().cacheBytesLoaded == 0);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("a_library_with_no_cache_file_never_writes_one_and_says_so") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  Library lib(world, *rig);
  lib.library->get(descFor(*rig));
  lib.library->waitIdle();
  lib.library->update();
  CHECK_FALSE(lib.library->saveCache());
  CHECK(lib.library->stats().cacheSaves == 0);
}

TEST_CASE("culling_the_winding_and_the_topology_of_a_description_reach_the_pipeline") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  Library lib(world, *rig);
  // The full-screen triangle of the test shader runs clockwise on the screen: counter-clockwise is "front" by default, so it is a back face.
  struct Case {
    vk::CullModeFlagBits cull;
    vk::FrontFace front;
    vk::PrimitiveTopology topology;
    bool drawn;
  };
  std::vector<Case> const cases{
      {vk::CullModeFlagBits::eNone, vk::FrontFace::eCounterClockwise, vk::PrimitiveTopology::eTriangleList, true},
      {vk::CullModeFlagBits::eBack, vk::FrontFace::eCounterClockwise, vk::PrimitiveTopology::eTriangleList, false},
      {vk::CullModeFlagBits::eFront, vk::FrontFace::eCounterClockwise, vk::PrimitiveTopology::eTriangleList, true},
      {vk::CullModeFlagBits::eBack, vk::FrontFace::eClockwise, vk::PrimitiveTopology::eTriangleList, true},
      {vk::CullModeFlagBits::eFront, vk::FrontFace::eClockwise, vk::PrimitiveTopology::eTriangleList, false},
      {vk::CullModeFlagBits::eNone, vk::FrontFace::eCounterClockwise, vk::PrimitiveTopology::eLineList, false},
  };
  for (Case const &c : cases) {
    GraphicsPipelineDesc desc = descFor(*rig);
    desc.cull = c.cull;
    desc.frontFace = c.front;
    desc.topology = c.topology;
    lib.library->get(desc);
  }
  lib.library->waitIdle();
  for (Case const &c : cases) {
    GraphicsPipelineDesc desc = descFor(*rig);
    desc.cull = c.cull;
    desc.frontFace = c.front;
    desc.topology = c.topology;
    vk::Pipeline const pipeline = lib.library->get(desc);
    REQUIRE(pipeline != vk::Pipeline{});
    // The middle of the image: inside the triangle, and not on the one line a line list would draw along its edge.
    Pixel const middle = at(rig->draw({greySlot, nearestClamp}, pipeline), side, side / 2, side / 2);
    CHECK_MESSAGE(near(middle, c.drawn ? grey : Pixel{0, 0, 0, 0}), "cull " << vk::to_string(c.cull) << " front " << vk::to_string(c.front) << " topology " << vk::to_string(c.topology));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("blending_in_a_description_reaches_the_pipeline_and_mixes_source_over") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  rig->shaders.put(halfAlpha());
  rig->shaders.edit();
  Library lib(world, *rig);
  GraphicsPipelineDesc plain = descFor(*rig);
  GraphicsPipelineDesc blended = descFor(*rig);
  blended.alphaBlend = true;
  lib.library->get(plain);
  lib.library->get(blended);
  lib.library->waitIdle();

  // Over a blue background a half-transparent grey: without blending the pixel is the shader's output as it is, with it a mix.
  rig->clearColor = {0.0f, 0.0f, 1.0f, 1.0f};
  Pixel const unblended = at(rig->draw({greySlot, nearestClamp}, lib.library->get(plain)), side, 0, 0);
  CHECK(near(unblended, Pixel{128, 128, 128, 128}, 2));
  Pixel const mixed = at(rig->draw({greySlot, nearestClamp}, lib.library->get(blended)), side, 0, 0);
  CHECK(near(mixed, Pixel{64, 64, 191, 255}, 2));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_entry_points_a_description_names_are_the_ones_the_pipeline_runs") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  rig->shaders.put(renamedEntries());
  rig->shaders.edit();
  Library lib(world, *rig);
  GraphicsPipelineDesc desc = descFor(*rig);
  desc.vertexEntry = "vsMain";
  desc.fragmentEntry = "psMain";
  lib.library->get(desc);
  lib.library->waitIdle();
  vk::Pipeline const pipeline = lib.library->get(desc);
  REQUIRE(pipeline != vk::Pipeline{});
  CHECK(lib.library->stats().failed == 0);
  CHECK(near(firstPixel(rig->draw({greySlot, nearestClamp}, pipeline)), grey));
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("the_cache_is_not_written_while_a_build_is_in_flight_and_is_written_when_it_has_settled") {
  GPU_WORLD(world);
  std::string skip;
  auto rig = makeRig(world, skip);
  if (!rig) {
    MESSAGE("skipped: no Slang compiler here: ", skip);
    return;
  }
  support::TempDir dir;
  std::filesystem::path const file = dir.at("pipelines.bin");
  jobs::JobSystem none(0);
  Library lib(world, *rig, {.cacheFile = file}, &none);
  GraphicsPipelineDesc const desc = descFor(*rig);
  lib.library->get(desc);
  lib.library->waitIdle();
  REQUIRE(lib.library->stats().built == 1);

  // A rebuild is queued and has not run: the first pipeline is not yet in the file, and still is not.
  rig->shaders.put(redTinted());
  rig->shaders.edit();
  lib.library->update();
  CHECK(lib.library->stats().inFlight == 1);
  CHECK(lib.library->stats().cacheSaves == 0);
  CHECK_FALSE(std::filesystem::exists(file));
  lib.library->waitIdle();
  lib.library->update();
  CHECK(lib.library->stats().cacheSaves == 1);
  CHECK(std::filesystem::exists(file));
}
