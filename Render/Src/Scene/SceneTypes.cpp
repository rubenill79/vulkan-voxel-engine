#include "Scene/SceneTypes.hpp"

#include <cmath>

#include "Assert/Assert.hpp"

namespace scene {

glm::mat4 projection(float verticalFov, float aspect, float nearPlane) {
  ENGINE_ASSERT(aspect > 0.0f && nearPlane > 0.0f, "a projection needs a positive aspect and near plane");
  float const f = 1.0f / std::tan(verticalFov * 0.5f);
  glm::mat4 result(0.0f);
  result[0][0] = f / aspect;
  // Vulkan's clip space has y pointing down.
  result[1][1] = -f;
  // w is the distance in front of the camera; z is the near plane over it: 1 at the near plane, 0 at infinity.
  result[2][3] = -1.0f;
  result[3][2] = nearPlane;
  return result;
}

glm::mat4 viewRotation(glm::dquat const &orientation) { return glm::mat4_cast(glm::inverse(glm::quat(orientation))); }

glm::mat4 viewProjection(Camera const &camera, float aspect) {
  return projection(camera.verticalFov, aspect, camera.nearPlane) * viewRotation(camera.orientation);
}

FrameConstants makeFrameConstants(Camera const &camera, float aspect, Sun const &sun) {
  FrameConstants constants{};
  glm::mat4 const matrix = viewProjection(camera, aspect);
  for (int column = 0; column < 4; ++column) {
    constants.viewProjection[column] = matrix[column];
  }
  constants.sunDirection = glm::vec4(glm::normalize(sun.direction), 0.0f);
  constants.sunColor = glm::vec4(sun.color, 0.0f);
  constants.ambientColor = glm::vec4(sun.ambient, 0.0f);
  constants.star = sun.eclipse.star;
  for (std::size_t i = 0; i < maxOccluders; ++i) {
    constants.occluders[i] = sun.eclipse.occluders[i];
  }
  return constants;
}

std::vector<NodePlacement> placeNodes(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Camera const &camera,
                                      Placement const &placement, std::span<models::ModelNode const> nodes) {
  // The one place a position becomes a float: the origin of the object, from the camera.
  glm::vec3 const origin = tree.relative(locals, placement.frame, placement.position, camera.frame, camera.position);
  universe::Pose const link = tree.relativePose(locals, placement.frame, camera.frame);
  glm::dquat const turn = universe::multiply(link.orientation, placement.orientation);
  glm::mat3 const rotation = glm::mat3_cast(glm::quat(turn)) * static_cast<float>(placement.scale);

  std::vector<glm::mat4> world(nodes.size());
  std::vector<NodePlacement> placed(nodes.size());
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    models::ModelNode const &node = nodes[i];
    glm::mat4 local = glm::mat4_cast(node.rotation);
    local[0] *= node.scale.x;
    local[1] *= node.scale.y;
    local[2] *= node.scale.z;
    local[3] = glm::vec4(node.translation, 1.0f);
    bool const hasParent = node.parent >= 0 && static_cast<std::size_t>(node.parent) < i;
    world[i] = hasParent ? world[static_cast<std::size_t>(node.parent)] * local : local;
    glm::mat3 const axes = rotation * glm::mat3(world[i]);
    placed[i] = {axes[0], axes[1], axes[2], origin + rotation * glm::vec3(world[i][3])};
  }
  return placed;
}

glm::vec3 directionInCameraFrame(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Camera const &camera, universe::FrameId frame,
                                 glm::dvec3 const &direction) {
  universe::Pose const link = tree.relativePose(locals, frame, camera.frame);
  return glm::vec3(universe::rotate(link.orientation, direction));
}

namespace {

void setLight(DrawData &draw, DrawLight const &light) noexcept {
  // A mask of eight bits is a float exactly.
  draw.offset.w = static_cast<float>(light.occluders);
  draw.light = glm::vec4(light.toStar, light.scale);
  draw.ownSun = light.sunColor ? glm::vec4(*light.sunColor, 1.0f) : glm::vec4(0.0f);
  draw.emission = glm::vec4(light.emission, light.ambient);
}

} // namespace

std::uint32_t SceneList::add(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Camera const &camera,
                             Placement const &placement, models::GpuModel const &model, glm::vec4 const &tint, DrawLight const &light) {
  if (!model.ready()) {
    return 0;
  }
  std::vector<NodePlacement> const placed = placeNodes(tree, locals, camera, placement, model.nodes);
  std::uint32_t added = 0;
  for (std::size_t i = 0; i < model.nodes.size(); ++i) {
    std::int32_t const mesh = model.nodes[i].mesh;
    if (mesh < 0 || static_cast<std::size_t>(mesh) >= model.meshRanges.size()) {
      continue;
    }
    models::GpuModel::MeshRange const range = model.meshRanges[static_cast<std::size_t>(mesh)];
    for (std::uint32_t p = range.first; p < range.first + range.count; ++p) {
      models::GpuPrimitive const &primitive = model.primitives[p];
      models::GpuMaterial const *const material =
          primitive.material >= 0 && static_cast<std::size_t>(primitive.material) < model.materials.size() ? &model.materials[static_cast<std::size_t>(primitive.material)]
                                                                                                         : nullptr;
      DrawData draw{};
      draw.axisX = glm::vec4(placed[i].axisX, 0.0f);
      draw.axisY = glm::vec4(placed[i].axisY, 0.0f);
      draw.axisZ = glm::vec4(placed[i].axisZ, 0.0f);
      draw.offset = glm::vec4(placed[i].offset, 0.0f);
      draw.baseColor = (material ? material->baseColor : glm::vec4(1.0f)) * tint;
      setLight(draw, light);
      draw.vertexAddress = primitive.mesh.vertexAddress();
      draw.baseColorTexture = material ? material->baseColorTexture : models::noTexture;
      draw.baseColorSampler = material ? material->baseColorSampler : 0;
      calls_.push_back({primitive.mesh.indexBuffer(), primitive.mesh.indexCount(), primitive.mesh.firstIndex(), static_cast<std::uint32_t>(data_.size())});
      data_.push_back(draw);
      ++added;
    }
  }
  return added;
}

std::uint32_t SceneList::addMesh(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Camera const &camera, Placement const &placement,
                                 rhi::Mesh const &mesh, glm::vec4 const &baseColor, std::uint32_t baseColorTexture, std::uint32_t baseColorSampler,
                                 HandOverDraw const &handOver, DrawLight const &light) {
  if (!mesh || !mesh.ready()) {
    return 0;
  }
  // One node with no place of its own: the mesh is where the placement says and turned as it says.
  models::ModelNode const node;
  std::vector<NodePlacement> const placed = placeNodes(tree, locals, camera, placement, std::span<models::ModelNode const>(&node, 1));
  DrawData draw{};
  draw.axisX = glm::vec4(placed[0].axisX, 0.0f);
  draw.axisY = glm::vec4(placed[0].axisY, 0.0f);
  draw.axisZ = glm::vec4(placed[0].axisZ, 0.0f);
  draw.offset = glm::vec4(placed[0].offset, 0.0f);
  draw.baseColor = baseColor;
  draw.handOver = glm::vec4(static_cast<float>(static_cast<std::uint32_t>(handOver.mode)), handOver.inner, handOver.outer, handOver.drop);
  draw.down = glm::vec4(handOver.down, 0.0f);
  setLight(draw, light);
  draw.vertexAddress = mesh.vertexAddress();
  draw.baseColorTexture = baseColorTexture;
  draw.baseColorSampler = baseColorSampler;
  calls_.push_back({mesh.indexBuffer(), mesh.indexCount(), mesh.firstIndex(), static_cast<std::uint32_t>(data_.size())});
  data_.push_back(draw);
  return 1;
}

} // namespace scene
