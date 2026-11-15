# Editor (L4): the in-engine editor's windows over the documents of `Core/Include/Edit/` (Docs/adr/013-inspector-and-undo.md). The inspector is a
# visitor of the walker that draws ImGui widgets and hands every change to a `Document` as (path, Value); the workspace holds the documents,
# the Edit menu, the actions (undo, redo, save), the save job and the conflict banner. Sources are globbed recursively from Editor/Src/ and grouped
# by subsystem like Core's and Render's; Tests/Editor/ tests it.
file(GLOB_RECURSE EDITOR_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Src/*.cpp")

add_library(Editor STATIC)

target_sources(Editor PRIVATE ${EDITOR_SOURCES})

target_include_directories(Editor PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Include"
)

# Render brings Core, ImGui and the window; the editor draws with ImGui and needs no Vulkan of its own.
target_link_libraries(Editor PUBLIC Render Core)
target_link_libraries(Editor PRIVATE EngineWarnings)
