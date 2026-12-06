#pragma once

#include <string>

#include "App/Application.hpp"

namespace game {

/**
 * @brief `Game --scene-check`: the first scene without a window or a GPU (Docs/adr/012-input-ui-and-gpu-timing.md, section H). Reads the scene file and
 * the models it names through the asset database (so the importers run on the committed files), puts the camera at each place, hands it to every frame
 * of the tree and checks that nothing moved on the screen, and flies a scripted camera from "1 AU out" to the beacon on the moon at the speed the camera's
 * law gives, checking that it arrives, through which frames, and that the clock's warp steps. Each check is a line on the log, `ok` or `FAILED`.
 * @return 0 when every check passed, 1 otherwise.
 */
int runSceneCheck(app::Application &application, std::string const &scenePath);

/**
 * @brief `Game --scene-check`, the planet's half (Docs/adr/015-far-terrain-on-a-sphere.md, section G): `scenes/planet.scene.json` with no window and no GPU. The scene
 * and the generator document go through the importers; the entry's defaults are held to the file's; every place is above the ground of this generator; the declared
 * steepest slope and height range are held against samples of the graph; the camera, taken down from orbit to 2 m above the ground through the frames, is given a
 * selection at each step whose count of tiles stays inside a budget; the tiles of the final view are made on the job system and drawn from the nearest ancestor that is
 * ready; an edit of the document makes other tiles and one that does not compile keeps the last; and the speed law follows the ground.
 * @return 0 when every check passed, 1 otherwise.
 */
int runPlanetCheck(app::Application &application, std::string const &scenePath);

/**
 * @brief `Game --scene-check`, the bodies' half (Docs/adr/022-bodies-as-data.md, section E): the scenes that name a system document, with no window and no GPU. The scene, the system
 * and the sphere model go through the importers; the scene is built from the system (a proxy for every body but the one drawn as the far terrain, a place for every body, the planet entry's
 * frame, radius and air the body's); the colony is lit at the start and the far side is not; the camera flies to Jupiter and the offset of its centre is exact; an edit of the system builds
 * the scene again and a broken one keeps the last good; and every refusal names its field. In the eclipse's scene (ADR 028) the Moon covers the Sun at the colony and each draw is given the
 * spheres that may shadow it.
 * @return 0 when every check passed, 1 otherwise.
 */
int runSystemCheck(app::Application &application, std::string const &solScene, std::string const &aureliaScene, std::string const &eclipseScene);

} // namespace game
