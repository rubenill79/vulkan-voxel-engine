#include "UI/ImGuiRenderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"

namespace ui {

namespace {

logging::Channel const uiChannel{"render.ui"};

constexpr vk::DeviceSize alignUp(vk::DeviceSize value, vk::DeviceSize alignment) noexcept { return (value + alignment - 1) / alignment * alignment; }

/** The smallest buffer the first frame makes, so that a few windows do not grow it five times. */
constexpr vk::DeviceSize minimumBufferBytes = vk::DeviceSize{256} << 10;

static_assert(sizeof(ImDrawVert) == 20, "ui.slang reads an ImDrawVert as five 32-bit words");
static_assert(sizeof(ImDrawIdx) == 2, "the index buffer is bound as 16-bit indices");

} // namespace

// ---- The pure parts ----

Scissor scissorOf(ImVec4 clip, ImVec2 displayPos, ImVec2 framebufferScale, std::uint32_t framebufferWidth, std::uint32_t framebufferHeight) noexcept {
  float const width = static_cast<float>(framebufferWidth);
  float const height = static_cast<float>(framebufferHeight);
  float minX = (clip.x - displayPos.x) * framebufferScale.x;
  float minY = (clip.y - displayPos.y) * framebufferScale.y;
  float maxX = (clip.z - displayPos.x) * framebufferScale.x;
  float maxY = (clip.w - displayPos.y) * framebufferScale.y;
  minX = std::max(minX, 0.0f);
  minY = std::max(minY, 0.0f);
  maxX = std::min(maxX, width);
  maxY = std::min(maxY, height);
  Scissor result;
  // NaN compares false everywhere: a rectangle that is not a number is empty.
  if (!(maxX > minX) || !(maxY > minY)) {
    return result;
  }
  result.x = static_cast<std::int32_t>(minX);
  result.y = static_cast<std::int32_t>(minY);
  result.width = static_cast<std::uint32_t>(maxX - static_cast<float>(result.x));
  result.height = static_cast<std::uint32_t>(maxY - static_cast<float>(result.y));
  result.empty = result.width == 0 || result.height == 0;
  return result;
}

void clipTransform(ImVec2 displayPos, ImVec2 displaySize, float scale[2], float translate[2]) noexcept {
  scale[0] = 2.0f / displaySize.x;
  scale[1] = 2.0f / displaySize.y;
  translate[0] = -1.0f - displayPos.x * scale[0];
  translate[1] = -1.0f - displayPos.y * scale[1];
}

bool isSrgbFormat(vk::Format format) noexcept {
  return format == vk::Format::eB8G8R8A8Srgb || format == vk::Format::eR8G8B8A8Srgb || format == vk::Format::eA8B8G8R8SrgbPack32;
}

// ---- Textures ----

struct ImGuiRenderer::Texture {
  rhi::BindlessSet *bindless = nullptr;
  rhi::Slot slot;
  ImTextureData *data = nullptr;
  /** What the GPU shows in the slot, once an upload has completed. */
  std::optional<rhi::Image> image;
  /** False until the first upload has completed: a command that uses the texture is left out until then (the slot shows a placeholder). */
  bool ready = false;
};

std::expected<std::unique_ptr<ImGuiRenderer>, std::string> ImGuiRenderer::create(rhi::Device &device, rhi::BindlessSet &bindless, rhi::PipelineLibrary &pipelines,
                                                                                 rhi::Uploader &uploader, std::uint32_t framesInFlight, Options const &options) {
  if (framesInFlight == 0) {
    return std::unexpected("the UI renderer needs at least one frame in flight");
  }
  if (ImGui::GetCurrentContext() == nullptr) {
    return std::unexpected("the UI renderer needs an ImGui context");
  }
  std::unique_ptr<ImGuiRenderer> renderer(new ImGuiRenderer(device, bindless, pipelines, uploader, options));
  renderer->frames_.resize(framesInFlight);
  ImGuiIO &io = ImGui::GetIO();
  io.BackendRendererName = "engine";
  io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
  return renderer;
}

ImGuiRenderer::~ImGuiRenderer() {
  bool const contextAlive = ImGui::GetCurrentContext() != nullptr;
  for (auto &[index, texture] : textures_) {
    bindless_.release(texture->slot);
    if (contextAlive && texture->data != nullptr) {
      texture->data->BackendUserData = nullptr;
      texture->data->SetTexID(ImTextureID_Invalid);
      texture->data->SetStatus(ImTextureStatus_Destroyed);
    }
  }
  textures_.clear();
  if (contextAlive) {
    ImGuiIO &io = ImGui::GetIO();
    io.BackendRendererName = nullptr;
    io.BackendFlags &= ~(ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset);
  }
}

void ImGuiRenderer::updateTextures(ImDrawData &drawData) {
  if (drawData.Textures == nullptr) {
    return;
  }
  for (ImTextureData *const data : *drawData.Textures) {
    switch (data->Status) {
    case ImTextureStatus_WantCreate:
      createTexture(*data);
      break;
    case ImTextureStatus_WantUpdates:
      updateTexture(*data);
      break;
    case ImTextureStatus_WantDestroy:
      destroyTexture(*data);
      break;
    default:
      break;
    }
  }
}

void ImGuiRenderer::createTexture(ImTextureData &data) {
  ENGINE_ASSERT(data.BackendUserData == nullptr);
  std::optional<rhi::Slot> const slot = bindless_.acquire();
  if (!slot) {
    ++deferred_;
    logging::warning(uiChannel, "no bindless slot for a UI texture of {}x{}: asked again next frame", data.Width, data.Height);
    return;
  }
  auto texture = std::make_shared<Texture>();
  texture->bindless = &bindless_;
  texture->slot = *slot;
  texture->data = &data;
  if (!startUpload(data, texture)) {
    // The slot goes back; the request stays, and ImGui makes it again next frame.
    bindless_.release(*slot);
    ++deferred_;
    return;
  }
  data.BackendUserData = texture.get();
  // The id is the slot's index, so a draw command carries what the shader indexes. Slot 0 is the missing texture's and never a UI texture's,
  // so an id of 0 (ImGui's "invalid") cannot be mistaken for one.
  data.SetTexID(static_cast<ImTextureID>(slot->index));
  data.SetStatus(ImTextureStatus_OK);
  textures_.emplace(slot->index, std::move(texture));
}

void ImGuiRenderer::updateTexture(ImTextureData &data) {
  auto const found = textures_.find(static_cast<std::uint32_t>(data.GetTexID()));
  if (data.BackendUserData == nullptr || found == textures_.end()) {
    // Not ours (a texture whose creation was refused): ask for it again from the start.
    data.BackendUserData = nullptr;
    data.SetStatus(ImTextureStatus_WantCreate);
    return;
  }
  // The whole texture is uploaded again into a new image that takes the slot when its copy has finished; until then the old one keeps showing.
  // ImGui keeps the whole pixel buffer on the CPU, so a partial update would save only bytes of a copy that is a few megabytes at the most.
  if (!startUpload(data, found->second)) {
    ++deferred_;
    return;
  }
  data.SetStatus(ImTextureStatus_OK);
}

void ImGuiRenderer::destroyTexture(ImTextureData &data) {
  auto *const texture = static_cast<Texture *>(data.BackendUserData);
  if (texture != nullptr) {
    // The slot is parked until the frame in progress has completed and the image is retired with the texture, so a frame that still samples
    // it is safe.
    bindless_.release(texture->slot);
    textures_.erase(texture->slot.index);
  }
  data.BackendUserData = nullptr;
  data.SetTexID(ImTextureID_Invalid);
  data.SetStatus(ImTextureStatus_Destroyed);
}

bool ImGuiRenderer::startUpload(ImTextureData &data, std::shared_ptr<Texture> const &texture) {
  std::size_t const pixels = static_cast<std::size_t>(data.Width) * static_cast<std::size_t>(data.Height);
  if (data.Pixels == nullptr || pixels == 0) {
    return false;
  }
  // RGBA8, unorm: ImGui's colours are encoded and are blended as they are. An alpha-only atlas becomes white with that alpha.
  std::vector<std::uint8_t> bytes(pixels * 4);
  if (data.Format == ImTextureFormat_Alpha8) {
    for (std::size_t i = 0; i < pixels; ++i) {
      bytes[i * 4 + 0] = 255;
      bytes[i * 4 + 1] = 255;
      bytes[i * 4 + 2] = 255;
      bytes[i * 4 + 3] = data.Pixels[i];
    }
  } else {
    std::memcpy(bytes.data(), data.Pixels, bytes.size());
  }
  auto image = rhi::Image::create(device_, rhi::ImageInfo{.extent = {static_cast<std::uint32_t>(data.Width), static_cast<std::uint32_t>(data.Height)},
                                                          .format = vk::Format::eR8G8B8A8Unorm,
                                                          .usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst});
  if (!image) {
    logging::error(uiChannel, "cannot make the image of a UI texture: {}", image.error());
    return false;
  }
  rhi::ImageTarget target;
  target.image = image->handle();
  target.regions.push_back(vk::BufferImageCopy{.imageSubresource = {.aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = 0, .layerCount = 1},
                                               .imageExtent = {static_cast<std::uint32_t>(data.Width), static_cast<std::uint32_t>(data.Height), 1}});
  // The completion holds the new image and the texture weakly: a texture destroyed before its copy finished (or a renderer that is gone) drops
  // the image here, and it is retired. Copies finish in the order they were recorded, so the last upload is what the slot shows in the end.
  auto const queued = uploader_.upload(std::move(target), bytes, [weak = std::weak_ptr<Texture>(texture), held = std::move(*image)]() mutable {
    if (std::shared_ptr<Texture> const alive = weak.lock()) {
      alive->bindless->write(alive->slot, held.view());
      alive->image = std::move(held); // the old image is retired by its destructor
      alive->ready = true;
    }
  });
  if (!queued) {
    if (queued.error() != rhi::UploadError::StagingFull) {
      logging::error(uiChannel, "cannot queue the upload of a UI texture");
    }
    return false;
  }
  ++uploads_;
  return true;
}

void ImGuiRenderer::draw(rhi::graph::PassContext &context, ImDrawData const &drawData, vk::Format format, UiStats *stats) {
  UiStats made;
  rhi::Frame const &frame = context.frame();
  ENGINE_CHECK(frame.slot < frames_.size(), "a frame slot past the UI renderer's buffers");
  if (frame.slot >= frames_.size()) {
    return;
  }
  vk::DeviceSize const vertexBytes = vk::DeviceSize{static_cast<std::uint32_t>(drawData.TotalVtxCount)} * sizeof(ImDrawVert);
  vk::DeviceSize const indexBytes = vk::DeviceSize{static_cast<std::uint32_t>(drawData.TotalIdxCount)} * sizeof(ImDrawIdx);
  vk::DeviceSize const indexOffset = alignUp(vertexBytes, 16);
  vk::DeviceSize const needed = indexOffset + indexBytes;
  made.vertices = static_cast<std::uint32_t>(drawData.TotalVtxCount);
  made.indices = static_cast<std::uint32_t>(drawData.TotalIdxCount);

  rhi::Buffer &buffer = frames_[frame.slot].buffer;
  if (!buffer || buffer.size() < needed) {
    // A bigger buffer replaces the old one (retired: a frame that still reads it is safe). Doubling keeps the number of remakes small.
    vk::DeviceSize const size = std::max({needed, buffer.size() * 2, minimumBufferBytes});
    auto grown = rhi::Buffer::create(device_, rhi::BufferInfo{.size = size,
                                                              .usage = vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eIndexBuffer,
                                                              .use = rhi::MemoryUse::Upload});
    if (!grown) {
      logging::error(uiChannel, "cannot make the UI's vertex buffer of {} bytes: {}", size, grown.error());
      if (stats != nullptr) {
        *stats = made;
      }
      return;
    }
    buffer = std::move(*grown);
  }
  made.bufferBytes = buffer.size();

  auto *const bytes = static_cast<std::uint8_t *>(buffer.mapped());
  vk::DeviceSize vertexCursor = 0;
  vk::DeviceSize indexCursor = indexOffset;
  for (int list = 0; list < drawData.CmdListsCount; ++list) {
    ImDrawList const &commands = *drawData.CmdLists[list];
    std::size_t const vertexCount = static_cast<std::size_t>(commands.VtxBuffer.Size) * sizeof(ImDrawVert);
    std::size_t const indexCount = static_cast<std::size_t>(commands.IdxBuffer.Size) * sizeof(ImDrawIdx);
    std::memcpy(bytes + vertexCursor, commands.VtxBuffer.Data, vertexCount);
    std::memcpy(bytes + indexCursor, commands.IdxBuffer.Data, indexCount);
    vertexCursor += vertexCount;
    indexCursor += indexCount;
  }
  buffer.flush();

  vk::Pipeline const pipeline = pipelines_.get(pipelineDesc(format));
  made.pipelineReady = pipeline != vk::Pipeline{};
  if (!made.pipelineReady) {
    if (stats != nullptr) {
      *stats = made;
    }
    return;
  }

  vk::raii::CommandBuffer &commands = context.commands();
  bindless_.bind(commands);
  commands.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
  commands.bindIndexBuffer(buffer.handle(), indexOffset, vk::IndexType::eUint16);

  UiPush push;
  clipTransform(drawData.DisplayPos, drawData.DisplaySize, push.scale, push.translate);
  push.sampler = static_cast<std::uint32_t>(rhi::SamplerKind::LinearClamp);
  push.flags = isSrgbFormat(format) ? pushFlagDecodeSrgb : 0u;
  vk::Extent2D const area = context.renderArea();
  vk::DeviceAddress const vertexBase = buffer.address();

  std::uint32_t globalVertexOffset = 0;
  std::uint32_t globalIndexOffset = 0;
  for (int list = 0; list < drawData.CmdListsCount; ++list) {
    ImDrawList const &drawList = *drawData.CmdLists[list];
    for (ImDrawCmd const &command : drawList.CmdBuffer) {
      if (command.UserCallback != nullptr) {
        // The engine's UI uses no callbacks; `ResetRenderState` asks to put back what this renderer never changes.
        continue;
      }
      Scissor const scissor = scissorOf(command.ClipRect, drawData.DisplayPos, drawData.FramebufferScale, area.width, area.height);
      if (scissor.empty) {
        ++made.clipped;
        continue;
      }
      std::uint32_t const texture = static_cast<std::uint32_t>(command.GetTexID());
      if (auto const found = textures_.find(texture); found != textures_.end() && !found->second->ready) {
        ++made.notReady;
        continue;
      }
      commands.setScissor(0, vk::Rect2D{{scissor.x, scissor.y}, {scissor.width, scissor.height}});
      push.vertices = vertexBase + vk::DeviceSize{globalVertexOffset + command.VtxOffset} * sizeof(ImDrawVert);
      push.texture = texture;
      commands.pushConstants<UiPush>(bindless_.pipelineLayout(), rhi::BindlessSet::stages, 0, push);
      commands.drawIndexed(command.ElemCount, 1, globalIndexOffset + command.IdxOffset, 0, 0);
      ++made.commands;
    }
    globalVertexOffset += static_cast<std::uint32_t>(drawList.VtxBuffer.Size);
    globalIndexOffset += static_cast<std::uint32_t>(drawList.IdxBuffer.Size);
  }
  if (stats != nullptr) {
    *stats = made;
  }
}

void ImGuiRenderer::addUi(rhi::graph::Graph &graph, rhi::graph::ImageId target, vk::Format format, ImDrawData *drawData, UiStats *stats) {
  if (drawData == nullptr || drawData->CmdListsCount == 0 || drawData->TotalVtxCount == 0 || drawData->DisplaySize.x <= 0.0f ||
      drawData->DisplaySize.y <= 0.0f) {
    if (stats != nullptr) {
      *stats = UiStats{};
    }
    return;
  }
  graph.addPass("ui", rhi::graph::PassKind::Raster, [&](rhi::graph::PassBuilder &builder) {
    builder.colorOutput(target, rhi::graph::AttachmentOp::keep());
    return rhi::graph::RecordFunction([this, drawData, format, stats](rhi::graph::PassContext &context) { draw(context, *drawData, format, stats); });
  });
}

rhi::GraphicsPipelineDesc ImGuiRenderer::pipelineDesc(vk::Format target) const {
  rhi::GraphicsPipelineDesc desc;
  desc.shader = options_.shader;
  desc.vertexEntry = "uiVertex";
  desc.fragmentEntry = "uiFragment";
  desc.colorFormat = target;
  desc.cull = vk::CullModeFlagBits::eNone;
  desc.alphaBlend = true;
  return desc;
}

RendererStats ImGuiRenderer::stats() const {
  RendererStats result;
  result.textures = static_cast<std::uint32_t>(textures_.size());
  for (auto const &[index, texture] : textures_) {
    result.texturesReady += texture->ready ? 1u : 0u;
  }
  result.uploads = uploads_;
  result.deferred = deferred_;
  return result;
}

} // namespace ui
