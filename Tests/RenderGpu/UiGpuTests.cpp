// The UI pass and the shared frame step on a real GPU (Docs/adr/012-input-ui-and-gpu-timing.md, sections D and G): ImGui's draw data drawn by the
// engine's own renderer into an offscreen image and read back (a filled rectangle, alpha, a clip rectangle, text from the atlas that was
// uploaded as a bindless texture, an engine texture drawn in a window by its slot, an sRGB target), and `frame::recordFrame` running a program's
// function into an offscreen image as it runs into a swapchain image. No window: the context is headless and is told its size.

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include <imgui.h>

#include "Assets/AssetDatabase.hpp"
#include "Assets/AssetResources.hpp"
#include "Assets/Importers.hpp"
#include "BindlessRig.hpp"
#include "Frame/FrameInput.hpp"
#include "Graph/Execute.hpp"
#include "Input/InputState.hpp"
#include "RHI/Pipelines.hpp"
#include "RHI/Upload.hpp"
#include "Shaders/SlangImporter.hpp"
#include "Support/AssetFixtures.hpp"
#include "UI/Context.hpp"
#include "UI/ImGuiRenderer.hpp"

using namespace rhi;
using namespace shaders;
using gpurig::at;
using gpurig::near;
using gpurig::Pixel;

namespace {

namespace graph = rhi::graph;

constexpr std::uint32_t side = 64;

std::string readText(std::filesystem::path const &path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/** The renderer's whole surroundings, over a frame loop, with an offscreen target that the picture is read from. */
struct UiStage {
  explicit UiStage(gpu::World &world, vk::Format format = vk::Format::eR8G8B8A8Unorm, std::uint32_t width = side, std::uint32_t height = side)
      : world(world), pixelWidth(width), pixelHeight(height) {
    setup.files.set("shaders/ui.slang", readText(std::filesystem::path(ENGINE_RENDER_RESOURCES_DIR) / "shaders/ui.slang"));
    database = std::make_unique<assets::AssetDatabase>(setup.config());
    REQUIRE(database->addImporter(std::make_unique<SlangImporter>()));
    setup.files.files.rescan();
    database->scan();
    shaders = std::make_unique<assets::AssetResources<ShaderBinary>>(*database, setup.bus, shaderDecoder());

    auto bindless = BindlessSet::create(*world.device, {.maxTextures = 4096, .anisotropy = 1.0f});
    REQUIRE_MESSAGE(bindless.has_value(), bindless.error());
    set = std::move(*bindless);
    loop = std::make_unique<FrameLoop>(*world.device, 2);
    auto up = Uploader::create(*world.device, {.stagingBytes = 8 << 20, .budgetBytes = 8 << 20});
    REQUIRE_MESSAGE(up.has_value(), up.error());
    uploader = std::move(*up);
    auto library = PipelineLibrary::create(*world.device, set->pipelineLayout(), setup.jobs, *shaders, {});
    REQUIRE_MESSAGE(library.has_value(), library.error());
    pipelines = std::move(*library);
    executor = std::make_unique<graph::Executor>(*world.device, set.get(), graph::ExecutorOptions{.framesInFlight = 2, .keepFrames = 3});
    auto out = OffscreenTarget::create(*world.device, {width, height}, format);
    REQUIRE_MESSAGE(out.has_value(), out.error());
    target.emplace(std::move(*out));

    context = ui::Context::create({});
    REQUIRE(context != nullptr);
    auto made = ui::ImGuiRenderer::create(*world.device, *set, *pipelines, *uploader, 2, {});
    REQUIRE_MESSAGE(made.has_value(), made.error());
    renderer = std::move(*made);
  }

  ~UiStage() { loop->waitIdle(); }

  /** True, with a message, when this machine has no Slang compiler: the test then says `skipped` and returns. */
  bool noCompiler() {
    auto const shader = shaders->acquire("shaders/ui.slang");
    if (!shader.isReady() && shader.error().contains("Slang library was not found")) {
      MESSAGE("skipped: no Slang compiler here: ", shader.error());
      return true;
    }
    return false;
  }

  /** One frame: `widgets` builds the UI, which is drawn over black into the target and read back. */
  ui::UiStats shoot(std::function<void()> const &widgets) {
    Frame frame = loop->begin();
    uploader->collect(loop->completed());
    pipelines->update();

    context->newFrame(ImVec2(static_cast<float>(pixelWidth), static_cast<float>(pixelHeight)), 1.0f / 60.0f, nullptr);
    if (widgets) {
      widgets();
    }
    context->render();
    ImDrawData *const drawData = context->drawData();
    renderer->updateTextures(*drawData);

    // The same step the window's loop runs, with the same upload pass: a clear, and the UI's pass after it.
    ui::UiStats stats;
    frame::Target where;
    where.image = target->color().handle();
    where.view = target->color().view();
    where.format = target->format();
    where.extent = target->extent();
    where.startsIn = std::nullopt;
    where.endsIn = graph::Usage::TransferSrc;
    where.usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc;
    frame::FrameFunction const fill = [&](frame::FrameInput const &given) {
      given.graph.addPass("clear", graph::PassKind::Raster, [back = given.backbuffer](graph::PassBuilder &builder) {
        builder.colorOutput(back, graph::AttachmentOp::clearColor(0.0f, 0.0f, 0.0f, 1.0f));
        return graph::RecordFunction([](graph::PassContext &) {});
      });
      renderer->addUi(given.graph, given.backbuffer, given.format, drawData, &stats);
    };
    frame::Recorded const recorded = frame::recordFrame(*executor, frameGraph, frame, where, frames++, 0.0, 0.0, state, fill, uploader.get());
    lastRun = recorded.stats;
    target->recordCopyOut(*frame.commands);
    loop->submit(frame);
    loop->waitIdle();
    uploader->collect(loop->completed());
    std::span<std::uint8_t const> const pixels = target->pixels();
    picture.assign(pixels.begin(), pixels.end());
    return stats;
  }

  /** Frames until the pipeline is built, every texture the draw data uses has arrived and something was drawn, or `limit` of them. */
  ui::UiStats settle(std::function<void()> const &widgets, int limit = 120) {
    ui::UiStats stats;
    for (int i = 0; i < limit; ++i) {
      stats = shoot(widgets);
      if (stats.pipelineReady && stats.commands > 0 && stats.notReady == 0) {
        break;
      }
      pipelines->waitIdle();
    }
    return stats;
  }

  /** `count` more frames of the same widgets, for what ImGui bakes and uploads while they are on screen to arrive. */
  ui::UiStats run(std::function<void()> const &widgets, int count) {
    ui::UiStats stats;
    for (int i = 0; i < count; ++i) {
      stats = shoot(widgets);
      pipelines->waitIdle();
    }
    return stats;
  }

  Pixel pixel(std::uint32_t x, std::uint32_t y) const { return at(picture, pixelWidth, x, y); }

  /** How many pixels differ from the black the frame is cleared to. */
  std::size_t lit(std::uint32_t x0 = 0, std::uint32_t y0 = 0, std::uint32_t x1 = 0, std::uint32_t y1 = 0) const {
    if (x1 == 0) {
      x1 = pixelWidth;
    }
    if (y1 == 0) {
      y1 = pixelHeight;
    }
    std::size_t count = 0;
    for (std::uint32_t y = y0; y < y1; ++y) {
      for (std::uint32_t x = x0; x < x1; ++x) {
        Pixel const p = pixel(x, y);
        count += (p.r != 0 || p.g != 0 || p.b != 0) ? 1 : 0;
      }
    }
    return count;
  }

  gpu::World &world;
  std::uint32_t pixelWidth;
  std::uint32_t pixelHeight;
  support::Setup setup;
  std::unique_ptr<assets::AssetDatabase> database;
  std::unique_ptr<assets::AssetResources<ShaderBinary>> shaders;
  std::unique_ptr<BindlessSet> set;
  std::unique_ptr<FrameLoop> loop;
  std::unique_ptr<Uploader> uploader;
  std::unique_ptr<PipelineLibrary> pipelines;
  std::unique_ptr<graph::Executor> executor;
  std::optional<OffscreenTarget> target;
  // The renderer goes before the context it was made for, and before everything it holds slots and pipelines of.
  std::unique_ptr<ui::Context> context;
  std::unique_ptr<ui::ImGuiRenderer> renderer;
  graph::Graph frameGraph;
  graph::ExecuteStats lastRun;
  input::InputState state;
  std::uint64_t frames = 0;
  std::vector<std::uint8_t> picture;
};

void rectangle(ImU32 color, ImVec2 from = ImVec2(8, 8), ImVec2 to = ImVec2(40, 40)) { ImGui::GetBackgroundDrawList()->AddRectFilled(from, to, color); }

} // namespace

TEST_CASE("ui pass: a filled rectangle is drawn where ImGui put it and nowhere else") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    UiStage stage(world);
    if (stage.noCompiler()) {
      return;
    }
    ui::UiStats const stats = stage.settle([] { rectangle(IM_COL32(200, 40, 40, 255)); });
    CHECK(stats.pipelineReady);
    CHECK(stats.commands >= 1);
    CHECK(stats.vertices >= 4);
    CHECK(stats.indices >= 6);
    CHECK(near(stage.pixel(24, 24), {200, 40, 40, 255}));
    CHECK(near(stage.pixel(8, 8), {200, 40, 40, 255}));
    CHECK(near(stage.pixel(39, 39), {200, 40, 40, 255}));
    CHECK(near(stage.pixel(4, 4), gpurig::black));
    CHECK(near(stage.pixel(44, 44), gpurig::black));
    CHECK(near(stage.pixel(60, 4), gpurig::black));
    CHECK(near(stage.pixel(4, 60), gpurig::black));
    CHECK(stage.lit() == 32 * 32);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ui pass: the y axis runs down, as ImGui's does") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    UiStage stage(world);
    if (stage.noCompiler()) {
      return;
    }
    stage.settle([] { rectangle(IM_COL32(0, 255, 0, 255), ImVec2(0, 0), ImVec2(64, 16)); });
    CHECK(near(stage.pixel(32, 4), gpurig::green));
    CHECK(near(stage.pixel(32, 60), gpurig::black));
    stage.settle([] { rectangle(IM_COL32(0, 0, 255, 255), ImVec2(0, 0), ImVec2(16, 64)); });
    CHECK(near(stage.pixel(4, 32), gpurig::blue));
    CHECK(near(stage.pixel(60, 32), gpurig::black));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ui pass: alpha blends over what is there") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    UiStage stage(world);
    if (stage.noCompiler()) {
      return;
    }
    stage.settle([] {
      rectangle(IM_COL32(255, 255, 255, 255), ImVec2(0, 0), ImVec2(64, 64));
      rectangle(IM_COL32(200, 100, 0, 128), ImVec2(8, 8), ImVec2(40, 40));
    });
    CHECK(near(stage.pixel(60, 60), gpurig::white));
    // 128/255 of (200, 100, 0) over white: 255 + (c - 255) * 0.502
    CHECK(near(stage.pixel(24, 24), {228, 177, 127, 255}, 2));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ui pass: a clip rectangle cuts what is drawn inside it") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    UiStage stage(world);
    if (stage.noCompiler()) {
      return;
    }
    ui::UiStats const stats = stage.settle([] {
      ImDrawList *const list = ImGui::GetBackgroundDrawList();
      list->PushClipRect(ImVec2(20, 20), ImVec2(30, 30), true);
      list->AddRectFilled(ImVec2(0, 0), ImVec2(64, 64), IM_COL32(255, 255, 0, 255));
      list->PopClipRect();
    });
    CHECK(stats.commands >= 1);
    CHECK(near(stage.pixel(25, 25), {255, 255, 0, 255}));
    CHECK(near(stage.pixel(20, 20), {255, 255, 0, 255}));
    CHECK(near(stage.pixel(29, 29), {255, 255, 0, 255}));
    CHECK(near(stage.pixel(19, 25), gpurig::black));
    CHECK(near(stage.pixel(30, 25), gpurig::black));
    CHECK(near(stage.pixel(25, 19), gpurig::black));
    CHECK(near(stage.pixel(25, 30), gpurig::black));
    CHECK(stage.lit() == 100);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ui pass: an sRGB target shows the colours ImGui meant, not the ones the hardware would make of them") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    UiStage stage(world, vk::Format::eR8G8B8A8Srgb);
    if (stage.noCompiler()) {
      return;
    }
    stage.settle([] { rectangle(IM_COL32(200, 40, 40, 255)); });
    // The shader decodes and the hardware encodes: what is stored is ImGui's own byte, give or take the rounding of the two curves.
    CHECK(near(stage.pixel(24, 24), {200, 40, 40, 255}, 2));
    CHECK(near(stage.pixel(4, 4), gpurig::black));
    stage.settle([] { rectangle(IM_COL32(128, 128, 128, 255)); });
    CHECK(near(stage.pixel(24, 24), {128, 128, 128, 255}, 2));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ui pass: text is drawn from an atlas that is a bindless texture of the renderer") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    UiStage stage(world, vk::Format::eR8G8B8A8Unorm, 128, 64);
    if (stage.noCompiler()) {
      return;
    }
    // Before anything has arrived the atlas is not on the GPU: the commands that use it are left out (not drawn as a grey box).
    ui::UiStats const first = stage.shoot([] {
      ImGui::SetNextWindowPos(ImVec2(0, 0));
      ImGui::Begin("w", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
      ImGui::TextUnformatted("Hello");
      ImGui::End();
    });
    CHECK(first.commands == 0);
    CHECK(stage.lit() == 0);
    CHECK(stage.renderer->stats().textures == 1);
    CHECK(stage.renderer->stats().uploads >= 1);

    ui::UiStats const stats = stage.settle([] {
      ImGui::SetNextWindowPos(ImVec2(0, 0));
      ImGui::Begin("w", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
      ImGui::TextUnformatted("Hello");
      ImGui::End();
    });
    CHECK(stats.commands >= 1);
    CHECK(stats.notReady == 0);
    CHECK(stage.renderer->stats().texturesReady == 1);
    // Glyphs were drawn in the top left corner and nowhere near the bottom right.
    CHECK(stage.lit(0, 0, 64, 24) > 20);
    CHECK(stage.lit(64, 40, 128, 64) == 0);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ui pass: a bigger font bakes more glyphs and the atlas goes up again into the same slot") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    UiStage stage(world, vk::Format::eR8G8B8A8Unorm, 160, 80);
    if (stage.noCompiler()) {
      return;
    }
    auto const window = [](float size, char const *text) {
      return [size, text] {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::Begin("w", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
        ImGui::PushFont(nullptr, size);
        ImGui::TextUnformatted(text);
        ImGui::PopFont();
        ImGui::End();
      };
    };
    stage.settle(window(13.0f, "Hello"));
    std::size_t const small = stage.lit();
    std::uint64_t const uploadsBefore = stage.renderer->stats().uploads;
    CHECK(small > 0);

    // The commands exist at once, drawn with the glyphs the atlas has; the new size's glyphs are baked by this frame and arrive a few frames on.
    stage.settle(window(40.0f, "Hello"), 200);
    ui::UiStats const stats = stage.run(window(40.0f, "Hello"), 12);
    CHECK(stats.commands >= 1);
    CHECK(stage.renderer->stats().uploads > uploadsBefore);
    CHECK(stage.renderer->stats().textures == 1);
    CHECK(stage.renderer->stats().texturesReady == 1);
    CHECK(stage.lit() > small * 3);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ui pass: any engine texture is drawn in a window by passing its bindless slot") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    UiStage stage(world);
    if (stage.noCompiler()) {
      return;
    }
    // Red and green on the top row, blue and white below.
    Image picture = gpurig::makeTexture(*world.device, 2, 2, gpurig::bytesOf({gpurig::red, gpurig::green, gpurig::blue, gpurig::white}));
    std::optional<Slot> const slot = stage.set->acquire();
    REQUIRE(slot.has_value());
    REQUIRE(stage.set->write(*slot, picture.view()));
    ui::UiStats const stats = stage.settle([&] {
      ImGui::GetBackgroundDrawList()->AddImage(ImTextureRef(static_cast<ImTextureID>(slot->index)), ImVec2(0, 0), ImVec2(64, 64));
    });
    CHECK(stats.commands >= 1);
    // The centres of the four texels: a sampler that filters still gives their own colours there.
    // The sampler filters: a pixel half a pixel from a texel's centre is that texel's colour with 1.6% of its neighbours', so 8 levels.
    CHECK(near(stage.pixel(16, 16), gpurig::red, 8));
    CHECK(near(stage.pixel(48, 16), gpurig::green, 8));
    CHECK(near(stage.pixel(16, 48), gpurig::blue, 8));
    CHECK(near(stage.pixel(48, 48), gpurig::white, 8));
    stage.loop->waitIdle();
    stage.set->release(*slot);
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ui pass: a frame with no UI adds no pass and draws nothing") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    UiStage stage(world);
    if (stage.noCompiler()) {
      return;
    }
    stage.settle([] { rectangle(IM_COL32(255, 0, 0, 255)); });
    CHECK(stage.lit() > 0);
    ui::UiStats const empty = stage.shoot({});
    CHECK(empty.commands == 0);
    CHECK(empty.vertices == 0);
    CHECK(stage.lit() == 0);
    for (graph::PlannedPass const &pass : stage.frameGraph.plan().passes) {
      CHECK(pass.name != "ui");
    }
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ui pass: the vertex buffer grows when a frame needs more and the picture stays right") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    UiStage stage(world);
    if (stage.noCompiler()) {
      return;
    }
    ui::UiStats const small = stage.settle([] { rectangle(IM_COL32(255, 0, 0, 255)); });
    std::uint64_t const before = small.bufferBytes;
    // 20,000 rectangles are 80,000 vertices and 120,000 indices: more than the first buffer holds.
    ui::UiStats const big = stage.settle([] {
      ImDrawList *const list = ImGui::GetBackgroundDrawList();
      for (int i = 0; i < 20000; ++i) {
        list->AddRectFilled(ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 0, 0, 255));
      }
      list->AddRectFilled(ImVec2(8, 8), ImVec2(40, 40), IM_COL32(0, 0, 255, 255));
    });
    CHECK(big.vertices >= 80000);
    CHECK(big.bufferBytes > before);
    CHECK(near(stage.pixel(24, 24), gpurig::blue));
    CHECK(near(stage.pixel(0, 0), gpurig::red));
    CHECK(near(stage.pixel(60, 60), gpurig::black));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("ui pass: the renderer can go while ImGui's context stays, and the textures it made are given back") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    UiStage stage(world);
    if (stage.noCompiler()) {
      return;
    }
    stage.settle([] {
      rectangle(IM_COL32(255, 0, 0, 255));
      ImGui::Begin("w");
      ImGui::TextUnformatted("text");
      ImGui::End();
    });
    CHECK(stage.renderer->stats().textures == 1);
    SlotTable::Counts const before = stage.set->counts();
    stage.loop->waitIdle();
    stage.renderer.reset();
    // The slot is parked until the next frame completes, then free.
    SlotTable::Counts const after = stage.set->counts();
    CHECK(after.live + 1 == before.live);
    for (ImTextureData *const data : ImGui::GetPlatformIO().Textures) {
      CHECK(data->BackendUserData == nullptr);
      CHECK(data->Status != ImTextureStatus_OK);
    }
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}

TEST_CASE("frame: a program's function fills the graph the same way into an offscreen image as into the swapchain's") {
  gpu::World world;
  if (!world.ok()) {
    MESSAGE("skipped: ", world.skipReason);
    return;
  }
  {
    FrameLoop loop(*world.device, 2);
    graph::Executor executor(*world.device, nullptr, graph::ExecutorOptions{.framesInFlight = 2, .keepFrames = 3});
    graph::Graph frameGraph;
    input::InputState input;
    auto out = OffscreenTarget::create(*world.device, {16, 16});
    REQUIRE_MESSAGE(out.has_value(), out.error());
    OffscreenTarget &target = *out;

    frame::Target where;
    where.image = target.color().handle();
    where.view = target.color().view();
    where.format = target.format();
    where.extent = target.extent();
    where.startsIn = std::nullopt;
    where.endsIn = graph::Usage::TransferSrc;
    where.usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc;

    std::uint64_t seenIndex = 99;
    double seenSeconds = -1.0;
    double seenDelta = -1.0;
    vk::Extent2D seenExtent{};
    vk::Format seenFormat = vk::Format::eUndefined;
    std::uint64_t seenFrame = 0;
    input::InputState const *seenInput = nullptr;
    int calls = 0;
    frame::FrameFunction const fill = [&](frame::FrameInput const &given) {
      ++calls;
      seenIndex = given.index;
      seenSeconds = given.seconds;
      seenDelta = given.deltaSeconds;
      seenExtent = given.extent;
      seenFormat = given.format;
      seenFrame = given.frame.number;
      seenInput = &given.input;
      given.graph.addPass("clear", graph::PassKind::Raster, [back = given.backbuffer](graph::PassBuilder &builder) {
        builder.colorOutput(back, graph::AttachmentOp::clearColor(0.25f, 0.5f, 0.75f, 1.0f));
        return graph::RecordFunction([](graph::PassContext &) {});
      });
    };

    Frame frame = loop.begin();
    frame::Recorded const recorded = frame::recordFrame(executor, frameGraph, frame, where, 7, 1.5, 0.25, input, fill);
    CHECK(recorded.stats.recorded);
    CHECK(recorded.stats.passes == 1);
    CHECK((recorded.backbufferFirstStage & vk::PipelineStageFlagBits2::eColorAttachmentOutput) == vk::PipelineStageFlagBits2::eColorAttachmentOutput);
    // The two halves of the acquire's contract: the stage a windowed frame's submit waits at is the very stage the plan's first barrier of the
    // image starts from (the first windowed run found the second missing: SYNC-HAZARD-WRITE-AFTER-READ against vkAcquireNextImageKHR).
    {
      graph::Plan const &plan = frameGraph.plan();
      std::uint32_t backbuffer = graph::invalidIndex;
      for (std::uint32_t i = 0; i < plan.resources.size(); ++i) {
        if (plan.resources[i].name == "backbuffer") {
          backbuffer = i;
        }
      }
      REQUIRE(backbuffer != graph::invalidIndex);
      int barriers = 0;
      for (graph::PlannedPass const &pass : plan.passes) {
        for (graph::PlannedBarrier const &barrier : pass.barriers) {
          if (barrier.resource == backbuffer) {
            ++barriers;
            CHECK(barrier.barrier.oldLayout == vk::ImageLayout::eUndefined);
            CHECK(barrier.barrier.srcStage == recorded.backbufferFirstStage);
          }
        }
      }
      CHECK(barriers == 1);
    }
    target.recordCopyOut(*frame.commands);
    loop.submit(frame);
    loop.waitIdle();

    CHECK(calls == 1);
    CHECK(seenIndex == 7);
    CHECK(seenSeconds == 1.5);
    CHECK(seenDelta == 0.25);
    CHECK(seenExtent == vk::Extent2D{16, 16});
    CHECK(seenFormat == vk::Format::eR8G8B8A8Unorm);
    CHECK(seenFrame == frame.number);
    CHECK(seenInput == &input);
    std::span<std::uint8_t const> const pixels = target.pixels();
    CHECK(near(at(pixels, 16, 0, 0), {64, 128, 191, 255}));
    CHECK(near(at(pixels, 16, 15, 15), {64, 128, 191, 255}));

    // The graph is made again each frame: the same function into the same graph gives the same picture, and a function that is gone adds nothing.
    Frame second = loop.begin();
    frame::Recorded const again = frame::recordFrame(executor, frameGraph, second, where, 8, 1.75, 0.25, input, fill);
    CHECK(again.stats.recorded);
    CHECK(again.stats.passes == 1);
    target.recordCopyOut(*second.commands);
    loop.submit(second);
    loop.waitIdle();
    CHECK(calls == 2);
    CHECK(seenIndex == 8);
    CHECK(near(at(target.pixels(), 16, 8, 8), {64, 128, 191, 255}));
  }
  CHECK_MESSAGE(world.validationMessages() == 0, world.validationText());
}
