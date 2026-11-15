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

} // namespace game
