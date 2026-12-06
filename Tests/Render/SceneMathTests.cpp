// The scene pass's mathematics without a GPU (Docs/adr/010-drawing-a-scene.md, sections E and F): the reverse-Z projection with Vulkan's
// y-down clip space, a view with no translation, and where a model's nodes are as the camera sees them, through the tree of frames,
// with the one `double` to `float` step (`FrameTree::relative`) doing the work that keeps a distant object steady.

#include <cmath>
#include <vector>

#include <doctest/doctest.h>

#include "Scene/SceneTypes.hpp"
#include "Universe/Frames.hpp"
#include "Universe/Pose.hpp"

using namespace scene;
using universe::FrameDesc;
using universe::FrameId;
using universe::FrameTree;
using universe::Pose;

namespace {

constexpr double halfPi = 1.5707963267948966;

glm::vec4 clipOf(glm::mat4 const &matrix, glm::vec3 const &point) { return matrix * glm::vec4(point, 1.0f); }

bool close(glm::vec3 const &a, glm::vec3 const &b, float tolerance = 1e-5f) {
  return std::abs(a.x - b.x) <= tolerance && std::abs(a.y - b.y) <= tolerance && std::abs(a.z - b.z) <= tolerance;
}

std::vector<Pose> localsOf(FrameTree const &tree) {
  std::vector<Pose> locals(tree.size());
  tree.evaluateLocal(universe::Time{}, locals);
  return locals;
}

models::ModelNode node(std::int32_t parent, glm::vec3 translation, glm::quat rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3 scale = glm::vec3(1.0f)) {
  models::ModelNode result;
  result.parent = parent;
  result.translation = translation;
  result.rotation = rotation;
  result.scale = scale;
  return result;
}

} // namespace

TEST_CASE("a_point_at_the_near_plane_has_depth_one_and_one_far_away_is_close_to_zero") {
  glm::mat4 const matrix = projection(glm::radians(90.0f), 2.0f, 0.5f);
  glm::vec4 const nearPoint = clipOf(matrix, {0.0f, 0.0f, -0.5f});
  CHECK(nearPoint.w == doctest::Approx(0.5f));
  CHECK(nearPoint.z / nearPoint.w == doctest::Approx(1.0f));
  glm::vec4 const farPoint = clipOf(matrix, {0.0f, 0.0f, -1.0e6f});
  CHECK(farPoint.z / farPoint.w == doctest::Approx(5.0e-7f).epsilon(1e-4));
  // Depth falls as the point goes away: reverse-Z, so a nearer fragment is greater.
  float previous = 2.0f;
  for (float distance : {0.5f, 1.0f, 2.0f, 10.0f, 1000.0f, 1.0e9f}) {
    glm::vec4 const clip = clipOf(matrix, {0.0f, 0.0f, -distance});
    CHECK(clip.z / clip.w < previous);
    CHECK(clip.z / clip.w > 0.0f);
    previous = clip.z / clip.w;
  }
}

TEST_CASE("the_edges_of_the_field_of_view_reach_the_edges_of_the_screen_and_up_is_negative_y") {
  float const aspect = 2.0f;
  glm::mat4 const matrix = projection(glm::radians(90.0f), aspect, 0.1f);
  float const d = 7.0f;
  // A 90 degree field: at distance d the screen spans [-d, d] vertically and [-d * aspect, d * aspect] across.
  glm::vec4 const right = clipOf(matrix, {d * aspect, 0.0f, -d});
  CHECK(right.x / right.w == doctest::Approx(1.0f));
  CHECK(right.y / right.w == doctest::Approx(0.0f).epsilon(1e-6));
  glm::vec4 const left = clipOf(matrix, {-d * aspect, 0.0f, -d});
  CHECK(left.x / left.w == doctest::Approx(-1.0f));
  // Vulkan's y runs down the screen: a point above the axis (+y) has a negative clip y.
  glm::vec4 const up = clipOf(matrix, {0.0f, d, -d});
  CHECK(up.y / up.w == doctest::Approx(-1.0f));
  glm::vec4 const down = clipOf(matrix, {0.0f, -d, -d});
  CHECK(down.y / down.w == doctest::Approx(1.0f));
  // The camera looks along -z: w is the distance in front of it, and a point behind has a negative w.
  CHECK(clipOf(matrix, {0.0f, 0.0f, -3.0f}).w == doctest::Approx(3.0f));
  CHECK(clipOf(matrix, {0.0f, 0.0f, 3.0f}).w == doctest::Approx(-3.0f));
}

TEST_CASE("a_narrower_field_of_view_and_a_wider_screen_scale_the_axes_alone") {
  glm::mat4 const narrow = projection(glm::radians(60.0f), 1.0f, 1.0f);
  glm::mat4 const wide = projection(glm::radians(60.0f), 4.0f, 1.0f);
  float const f = 1.0f / std::tan(glm::radians(30.0f));
  CHECK(narrow[0][0] == doctest::Approx(f));
  CHECK(wide[0][0] == doctest::Approx(f / 4.0f));
  CHECK(narrow[1][1] == doctest::Approx(-f));
  CHECK(wide[1][1] == doctest::Approx(-f));
  CHECK(narrow[2][3] == -1.0f);
  CHECK(narrow[3][2] == 1.0f);
  CHECK(narrow[2][2] == 0.0f);
  CHECK(narrow[3][3] == 0.0f);
}

TEST_CASE("the_view_rotation_takes_the_cameras_axes_to_its_own_and_has_no_translation_for_any_turn") {
  glm::mat4 const identity = viewRotation(glm::dquat(1.0, 0.0, 0.0, 0.0));
  CHECK(close(glm::vec3(identity * glm::vec4(1.0f, 2.0f, 3.0f, 1.0f)), {1.0f, 2.0f, 3.0f}));

  // A camera turned a quarter about +y looks along the frame's -x (its own -z, turned): a point 5 along -x is 5 in front of it.
  glm::dquat const yaw = universe::axisAngle({0.0, 1.0, 0.0}, halfPi);
  glm::mat4 const view = viewRotation(yaw);
  CHECK(close(glm::vec3(view * glm::vec4(-5.0f, 0.0f, 0.0f, 1.0f)), {0.0f, 0.0f, -5.0f}, 1e-4f));
  // Its up stays up and its right is the frame's -z... turned: a point along the frame's +z is to its left (-x of the view).
  CHECK(close(glm::vec3(view * glm::vec4(0.0f, 4.0f, 0.0f, 1.0f)), {0.0f, 4.0f, 0.0f}, 1e-4f));

  for (glm::dquat const &turn : {glm::dquat(1.0, 0.0, 0.0, 0.0), yaw, universe::axisAngle({1.0, 0.0, 0.0}, 0.3), universe::axisAngle({0.0, 0.0, 1.0}, 2.0)}) {
    Camera camera;
    camera.orientation = turn;
    glm::mat4 const matrix = viewProjection(camera, 1.5f);
    // The last column is the image of the origin: with no translation, it is (0, 0, near, 0) whatever the camera's turn.
    CHECK(matrix[3][0] == doctest::Approx(0.0f).epsilon(1e-6));
    CHECK(matrix[3][1] == doctest::Approx(0.0f).epsilon(1e-6));
    CHECK(matrix[3][2] == doctest::Approx(camera.nearPlane));
    CHECK(matrix[3][3] == doctest::Approx(0.0f).epsilon(1e-6));
  }
}

TEST_CASE("the_frame_constants_hold_the_matrix_by_columns_and_a_unit_sun") {
  Camera camera;
  camera.orientation = universe::axisAngle({0.0, 1.0, 0.0}, 0.7);
  camera.verticalFov = glm::radians(50.0f);
  camera.nearPlane = 0.25f;
  Sun sun;
  sun.direction = {0.0f, 3.0f, 4.0f};
  sun.color = {2.0f, 1.5f, 1.0f};
  sun.ambient = {0.1f, 0.2f, 0.3f};
  FrameConstants const constants = makeFrameConstants(camera, 1.6f, sun);
  glm::mat4 const matrix = viewProjection(camera, 1.6f);
  for (int column = 0; column < 4; ++column) {
    CHECK(constants.viewProjection[column] == matrix[column]);
  }
  CHECK(constants.sunDirection == glm::vec4(0.0f, 0.6f, 0.8f, 0.0f));
  CHECK(constants.sunColor == glm::vec4(2.0f, 1.5f, 1.0f, 0.0f));
  CHECK(constants.ambientColor == glm::vec4(0.1f, 0.2f, 0.3f, 0.0f));
  CHECK(constants.star == glm::vec4(0.0f));
}

TEST_CASE("the_frame_constants_carry_the_star_and_the_spheres_that_may_shadow_a_draw") {
  Sun sun;
  sun.eclipse.star = glm::vec4(1.0f, 2.0f, 3.0f, 4.0f);
  for (std::size_t i = 0; i < maxOccluders; ++i) {
    float const k = static_cast<float>(i + 1);
    sun.eclipse.occluders[i] = glm::vec4(k, -k, 2.0f * k, 5.0f * k);
  }
  FrameConstants const constants = makeFrameConstants(Camera{}, 1.0f, sun);
  CHECK(constants.star == sun.eclipse.star);
  for (std::size_t i = 0; i < maxOccluders; ++i) {
    CHECK(constants.occluders[i] == sun.eclipse.occluders[i]);
  }
}

TEST_CASE("a_node_of_an_object_in_the_cameras_frame_is_where_the_camera_sees_it") {
  FrameTree tree;
  FrameId const root = tree.add(FrameDesc{});
  std::vector<Pose> const locals = localsOf(tree);
  Camera camera;
  camera.frame = root;
  camera.position = {10.0, 20.0, 30.0};
  Placement placement;
  placement.frame = root;
  placement.position = {11.0, 22.0, 27.0};
  std::vector<models::ModelNode> const nodes{node(-1, {0.5f, 0.0f, 0.0f})};
  std::vector<NodePlacement> const placed = placeNodes(tree, locals, camera, placement, nodes);
  REQUIRE(placed.size() == 1);
  CHECK(placed[0].axisX == glm::vec3(1.0f, 0.0f, 0.0f));
  CHECK(placed[0].axisY == glm::vec3(0.0f, 1.0f, 0.0f));
  CHECK(placed[0].axisZ == glm::vec3(0.0f, 0.0f, 1.0f));
  CHECK(placed[0].offset == glm::vec3(1.5f, 2.0f, -3.0f));
}

TEST_CASE("an_object_a_hundred_billion_meters_from_the_origin_is_placed_exactly_from_a_camera_beside_it") {
  FrameTree tree;
  FrameId const root = tree.add(FrameDesc{});
  FrameDesc far;
  far.parent = root;
  far.fixed.position = {1.0e11, 2.0e11, -3.0e11};
  FrameId const planet = tree.add(far);
  std::vector<Pose> const locals = localsOf(tree);

  Camera camera;
  camera.frame = planet;
  camera.position = {10.0, 0.0, 0.0};
  // The same point named in two frames: both give an offset of 5 in front of the camera, exact, where a float in the root cannot hold it.
  Placement inPlanet;
  inPlanet.frame = planet;
  inPlanet.position = {10.0, 0.0, -5.0};
  Placement inRoot;
  inRoot.frame = root;
  inRoot.position = {1.0e11 + 10.0, 2.0e11, -3.0e11 - 5.0};
  std::vector<models::ModelNode> const nodes{node(-1, {0.0f, 0.0f, 0.0f})};
  std::vector<NodePlacement> const a = placeNodes(tree, locals, camera, inPlanet, nodes);
  std::vector<NodePlacement> const b = placeNodes(tree, locals, camera, inRoot, nodes);
  CHECK(a[0].offset == glm::vec3(0.0f, 0.0f, -5.0f));
  CHECK(b[0].offset == glm::vec3(0.0f, 0.0f, -5.0f));
  // What a float position in the root would have made of it: the spacing of a float at 3e11 is 32768 m.
  CHECK(static_cast<float>(inRoot.position.z) - static_cast<float>(camera.position.z) != -5.0f);
}

TEST_CASE("the_turn_between_the_objects_frame_and_the_cameras_is_composed_with_the_objects_own") {
  FrameTree tree;
  FrameId const root = tree.add(FrameDesc{});
  FrameDesc turned;
  turned.parent = root;
  turned.fixed.orientation = universe::axisAngle({0.0, 0.0, 1.0}, halfPi);
  FrameId const side = tree.add(turned);
  std::vector<Pose> const locals = localsOf(tree);

  Camera camera;
  camera.frame = root;
  Placement placement;
  placement.frame = side;
  std::vector<models::ModelNode> const nodes{node(-1, {1.0f, 0.0f, 0.0f})};
  // The frame is turned a quarter about +z: the object's +x runs along the root's +y, its +y along the root's -x.
  std::vector<NodePlacement> placed = placeNodes(tree, locals, camera, placement, nodes);
  CHECK(close(placed[0].axisX, {0.0f, 1.0f, 0.0f}));
  CHECK(close(placed[0].axisY, {-1.0f, 0.0f, 0.0f}));
  CHECK(close(placed[0].axisZ, {0.0f, 0.0f, 1.0f}));
  CHECK(close(placed[0].offset, {0.0f, 1.0f, 0.0f}));

  // The object's own quarter turn about +z, in the turned frame, makes half a turn in the root.
  placement.orientation = universe::axisAngle({0.0, 0.0, 1.0}, halfPi);
  placed = placeNodes(tree, locals, camera, placement, nodes);
  CHECK(close(placed[0].axisX, {-1.0f, 0.0f, 0.0f}));
  CHECK(close(placed[0].axisY, {0.0f, -1.0f, 0.0f}));
  CHECK(close(placed[0].offset, {-1.0f, 0.0f, 0.0f}));
}

TEST_CASE("turns_that_do_not_commute_are_composed_with_the_objects_own_first_and_its_frames_last") {
  FrameTree tree;
  FrameId const root = tree.add(FrameDesc{});
  FrameDesc turned;
  turned.parent = root;
  turned.fixed.orientation = universe::axisAngle({1.0, 0.0, 0.0}, halfPi);
  FrameId const side = tree.add(turned);
  std::vector<Pose> const locals = localsOf(tree);

  Camera camera;
  camera.frame = root;
  Placement placement;
  placement.frame = side;
  placement.orientation = universe::axisAngle({0.0, 0.0, 1.0}, halfPi);
  std::vector<models::ModelNode> const nodes{node(-1, {1.0f, 0.0f, 0.0f})};
  // The object's quarter turn about +z takes +x to +y, +y to -x and leaves +z; its frame's quarter turn about +x then takes +y to +z and +z
  // to -y. The other order gives +x to +y and +z to +z, which is not this.
  std::vector<NodePlacement> const placed = placeNodes(tree, locals, camera, placement, nodes);
  REQUIRE(placed.size() == 1);
  CHECK(close(placed[0].axisX, {0.0f, 0.0f, 1.0f}));
  CHECK(close(placed[0].axisY, {-1.0f, 0.0f, 0.0f}));
  CHECK(close(placed[0].axisZ, {0.0f, -1.0f, 0.0f}));
  CHECK(close(placed[0].offset, {0.0f, 0.0f, 1.0f}));
}

TEST_CASE("nodes_compose_parents_first_under_the_objects_scale_and_a_node_with_no_earlier_parent_is_a_root") {
  FrameTree tree;
  FrameId const root = tree.add(FrameDesc{});
  std::vector<Pose> const locals = localsOf(tree);
  Camera camera;
  camera.frame = root;
  camera.position = {100.0, 0.0, 0.0};
  Placement placement;
  placement.frame = root;
  placement.position = {101.0, 0.0, 0.0};
  placement.scale = 3.0;

  glm::quat const quarter = glm::quat(static_cast<float>(std::cos(halfPi / 2.0)), 0.0f, 0.0f, static_cast<float>(std::sin(halfPi / 2.0)));
  std::vector<models::ModelNode> const nodes{
      node(-1, {0.0f, 1.0f, 0.0f}, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::vec3(2.0f)),
      node(0, {1.0f, 0.0f, 0.0f}, quarter),
      // A parent that is the node itself, and one that comes later: both are taken as roots.
      node(2, {0.0f, 0.0f, 4.0f}),
      node(9, {0.0f, 0.0f, 5.0f}),
  };
  std::vector<NodePlacement> const placed = placeNodes(tree, locals, camera, placement, nodes);
  REQUIRE(placed.size() == 4);
  // Node 0: scaled by 2 and the object's 3, placed at (0, 1, 0) of the model.
  CHECK(close(placed[0].axisX, {6.0f, 0.0f, 0.0f}));
  CHECK(close(placed[0].offset, {1.0f, 3.0f, 0.0f}));
  // Node 1: a quarter turn about z in node 0's frame, at (1, 0, 0) of it: the model position (0, 1, 0) + 2 * (1, 0, 0) = (2, 1, 0).
  CHECK(close(placed[1].axisX, {0.0f, 6.0f, 0.0f}));
  CHECK(close(placed[1].axisY, {-6.0f, 0.0f, 0.0f}));
  CHECK(close(placed[1].axisZ, {0.0f, 0.0f, 6.0f}));
  CHECK(close(placed[1].offset, {1.0f + 6.0f, 3.0f, 0.0f}));
  // Nodes 2 and 3 have nothing above them: only the object's scale and place.
  CHECK(close(placed[2].axisX, {3.0f, 0.0f, 0.0f}));
  CHECK(close(placed[2].offset, {1.0f, 0.0f, 12.0f}));
  CHECK(close(placed[3].offset, {1.0f, 0.0f, 15.0f}));
}

TEST_CASE("a_model_with_no_nodes_has_no_placements") {
  FrameTree tree;
  tree.add(FrameDesc{});
  std::vector<Pose> const locals = localsOf(tree);
  CHECK(placeNodes(tree, locals, Camera{}, Placement{}, {}).empty());
}

TEST_CASE("a_mesh_that_is_empty_adds_no_draw_and_leaves_the_list_as_it_was") {
  FrameTree tree;
  tree.add(FrameDesc{});
  std::vector<Pose> const locals = localsOf(tree);
  scene::SceneList list;
  rhi::Mesh const none;
  CHECK_FALSE(none);
  CHECK(list.addMesh(tree, locals, Camera{}, Placement{}, none, glm::vec4(1.0f)) == 0);
  CHECK(list.data().empty());
  CHECK(list.calls().empty());
}

TEST_CASE("a_direction_is_turned_by_the_turn_between_its_frame_and_the_cameras_and_by_nothing_else") {
  FrameTree tree;
  FrameId const root = tree.add(FrameDesc{});
  FrameDesc turned;
  turned.parent = root;
  turned.fixed.position = {1.0e11, -3.0e10, 7.0e9}; // far from the root: a position must not touch a direction
  turned.fixed.orientation = universe::axisAngle({0.0, 0.0, 1.0}, halfPi);
  FrameId const side = tree.add(turned);
  std::vector<Pose> const locals = localsOf(tree);

  Camera inRoot;
  inRoot.frame = root;
  // The turned frame's +x runs along the root's +y, and its +y along the root's -x.
  CHECK(close(directionInCameraFrame(tree, locals, inRoot, side, {1.0, 0.0, 0.0}), {0.0f, 1.0f, 0.0f}));
  CHECK(close(directionInCameraFrame(tree, locals, inRoot, side, {0.0, 1.0, 0.0}), {-1.0f, 0.0f, 0.0f}));
  CHECK(close(directionInCameraFrame(tree, locals, inRoot, side, {0.0, 0.0, -1.0}), {0.0f, 0.0f, -1.0f}));
  // A direction in the camera's own frame stays as it is.
  CHECK(close(directionInCameraFrame(tree, locals, inRoot, root, {0.6, 0.0, -0.8}), {0.6f, 0.0f, -0.8f}));

  // From the turned frame, the root's +x is the turned frame's -y.
  Camera inSide;
  inSide.frame = side;
  CHECK(close(directionInCameraFrame(tree, locals, inSide, root, {1.0, 0.0, 0.0}), {0.0f, -1.0f, 0.0f}));
  // A unit vector stays a unit vector.
  glm::vec3 const slanted = directionInCameraFrame(tree, locals, inRoot, side, glm::normalize(glm::dvec3(0.3, -0.5, 0.8)));
  CHECK(glm::length(slanted) == doctest::Approx(1.0f).epsilon(1e-6));
}
