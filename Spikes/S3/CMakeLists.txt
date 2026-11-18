# Spike S3: does the threading model scale, and are generation and meshing the same bits at any thread count?
# See Main.cpp for what it does and how to run it. It answered its question (Docs/ENGINE_PLAN.md, section 8.1) and stays for
# one more reason: its terrain slice and the real mesher of vibe-coded are the headless multithreaded run whose hashes CI
# pins on both operating systems (the phase 1 exit criterion, below). Delete this folder when a real generator and mesher
# take that job.

add_executable(spike_s3 Main.cpp Terrain.cpp Reference/ChunkMesher.cpp)
target_link_libraries(spike_s3 PRIVATE Core EngineWarnings)

# The mesher of vibe-coded, vendored whole (Reference/): its headers are system headers and its one source is compiled
# without warnings, so that our warning policy applies to the spike's own files and not to code that is only a reference.
target_include_directories(spike_s3 SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Reference")
set_source_files_properties(Reference/ChunkMesher.cpp PROPERTIES COMPILE_OPTIONS "-w")

# ---- The phase 1 exit criterion: reproducible hashes on both operating systems ---------------------------------------------
#
# A headless run on the job system (a terrain slice of 33 x 33 columns, 8,712 chunks, generated and meshed, seed 1337) must
# give these two numbers, the generation's and the meshes', at 0, 1, 4 and 16 workers, in every build type, on Windows and on
# Linux. Windows gave them first (2026-10-18, five builds at 0 to 16 workers: ENGINE_PLAN.md, section 8.1); CI runs this test
# in every job that is not a sanitizer's. Changing a number needs a stated reason (the generator, the mesher or a rule of
# Docs/adr/002-determinism.md changed on purpose), never "it changed on this machine".
set(ENGINE_S3_GENERATION_HASH 597a2e4fad553cd3)
set(ENGINE_S3_MESH_HASH 6d720e730fde8f9f)
set(ENGINE_S3_CHECK_ARGUMENTS --repeats 1 --workers 0,1,4,16 --no-sweep --no-probe
    --expect-generation ${ENGINE_S3_GENERATION_HASH} --expect-mesh ${ENGINE_S3_MESH_HASH})

# 40 s on a fast machine in Debug, about 70 with two processors: the limit is for a slow runner.
#
# The run also does the same work as a task graph (a node for each chunk and a node for each column: Docs/adr/007), so the pinned
# hashes hold through the graph too. That is 85 s on a fast machine in Debug (44 s without the graph, `--no-graph`); CI's
# two-processor runners took 197 and 224 s for the two tests before the graph was added, about five times what the same
# tests took on a fast machine: hence the limit.
add_test(NAME spike_s3_hashes_are_the_pinned_ones_at_every_worker_count COMMAND spike_s3 ${ENGINE_S3_CHECK_ARGUMENTS})
set_tests_properties(spike_s3_hashes_are_the_pinned_ones_at_every_worker_count PROPERTIES TIMEOUT 900 LABELS golden)

# The same two hashes from a generator document instead of the hand-written terrain (Docs/adr/014-generation-graph.md, section G): s3.generator.json
# is S3's terrain as a graph of nodes with column rules, compiled and evaluated in batches by `gen::`, and the run must not tell the two apart, at any
# worker count. The document is frozen: an edit to it is a stated change of these hashes, like an edit of Terrain.cpp. The task-graph run is left
# out (`--no-graph`): the test above holds that, and the document's chunks are the same jobs.
add_test(NAME spike_s3_generator_document_gives_the_pinned_hashes_at_every_worker_count
    COMMAND spike_s3 ${ENGINE_S3_CHECK_ARGUMENTS} --no-graph --generator "${CMAKE_CURRENT_SOURCE_DIR}/s3.generator.json")
set_tests_properties(spike_s3_generator_document_gives_the_pinned_hashes_at_every_worker_count PROPERTIES TIMEOUT 900 LABELS golden)

# The control, so that a pass above means something (Docs/adr/002-determinism.md, rule 3; Tests/Fma/ does the same for the tests
# of the math layer): the same program with only the generator compiled so that a*b+c may be fused. It must give another
# generation hash, and the test passes only if the program says so (CTest then ignores the exit code, so a crash does not pass).
# -O2 in every build type: clang fuses only when it optimizes. x86 only: on ARM a fused instruction is part of the base
# architecture, so the engine's own build already has it and there is nothing to compare with.
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" ENGINE_PROCESSOR)
if(ENGINE_PROCESSOR MATCHES "^(amd64|x86_64|x86|i[3-6]86)$")
    add_library(spike_s3_fused_generator OBJECT TerrainFused.cpp)
    target_link_libraries(spike_s3_fused_generator PRIVATE Core EngineWarnings)
    target_include_directories(spike_s3_fused_generator SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Reference")
    set_source_files_properties(TerrainFused.cpp PROPERTIES COMPILE_OPTIONS "-mfma;-O2;-ffp-contract=fast")

    add_executable(spike_s3_fused Main.cpp Reference/ChunkMesher.cpp $<TARGET_OBJECTS:spike_s3_fused_generator>)
    target_link_libraries(spike_s3_fused PRIVATE Core EngineWarnings)
    target_include_directories(spike_s3_fused SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Reference")

    # Without the graph: the control only needs the generation hash, which the flat run already gives.
    add_test(NAME spike_s3_a_generator_that_may_fuse_gives_other_hashes COMMAND spike_s3_fused ${ENGINE_S3_CHECK_ARGUMENTS} --no-graph)
    set_tests_properties(spike_s3_a_generator_that_may_fuse_gives_other_hashes PROPERTIES TIMEOUT 600 LABELS golden
        PASS_REGULAR_EXPRESSION "generation against --expect-generation: [0-9a-f]+, expected")
endif()
