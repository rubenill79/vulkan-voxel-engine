# Spike S3: does the threading model scale, and are generation and meshing the same bits at any thread count?
# See Main.cpp for what it does and how to run it. Throwaway: delete this folder once the answer is in the plan.

add_executable(spike_s3 Main.cpp Terrain.cpp Reference/ChunkMesher.cpp)
target_link_libraries(spike_s3 PRIVATE Core EngineWarnings)

# The mesher of vibe-coded, vendored whole (Reference/): its headers are system headers and its one source is compiled
# without warnings, so that our warning policy applies to the spike's own files and not to code that is only a reference.
target_include_directories(spike_s3 SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Reference")
set_source_files_properties(Reference/ChunkMesher.cpp PROPERTIES COMPILE_OPTIONS "-w")

# Negative control for the determinism check: compile the generator with fused multiply-add allowed, which Core forbids
# (Docs/adr/002-determinism.md, rule 3). The hashes must then differ from a normal build's; if they did not, matching hashes
# would prove nothing about that rule. Off by default; Tests/Fma/ does the same for the tests of the math layer.
option(ENGINE_S3_FUSE_CONTROL "Spike S3: let the compiler fuse a*b+c in the generator, to see the hashes change" OFF)
if(ENGINE_S3_FUSE_CONTROL)
    set_source_files_properties(Terrain.cpp PROPERTIES COMPILE_OPTIONS "-mfma;-ffp-contract=fast")
endif()
