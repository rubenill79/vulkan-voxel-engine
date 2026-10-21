#pragma once

#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

#include "Shaders/ShaderBinary.hpp"

namespace slang {
struct IGlobalSession;
}

/**
 * @file
 * The Slang compiler in the process (Docs/adr/009-graphics-foundation.md, section F). The library (`slang.dll`, `libslang.so`) is
 * loaded by name when the first shader is compiled, from the Vulkan SDK (`VULKAN_SDK`) or the system's search path, so a machine
 * without it builds and runs everything but this. The files a shader includes are read through a function the caller gives, which
 * is how the asset database sees them as dependencies and a mod's layer can replace them.
 *
 * Measured (Release, this machine, the reference scene shader with 4 entry points, 520 KB of SPIR-V): loading the library 9 ms and
 * the global session 116 ms once, then about 320 ms a compile, against 490 ms for `slangc` as a process.
 */
namespace shaders {

/**
 * @brief Gives the text of a file the shader asked for (`#include`, `import`) by its virtual path: `common.slang` next to
 * `shaders/scene.slang` is `shaders/common.slang`. The reason it cannot is the sentence for the shader's author.
 */
using SourceLoader = std::function<std::expected<std::string, std::string>(std::string_view path)>;

/** @brief The result of a compile: the module, and what the compiler said that was not an error. */
struct CompiledShader {
  ShaderBinary binary;
  std::string warnings;
};

class SlangCompiler {
public:
  /** @brief Whether this build can compile at all (the Slang header was found when it was configured). */
  static constexpr bool builtIn() noexcept {
#ifdef ENGINE_HAS_SLANG
    return true;
#else
    return false;
#endif
  }

  /** @brief Load the library and make the compiler's global session; the reason is a sentence ("slang.dll was not found...") if it cannot. */
  static std::expected<std::unique_ptr<SlangCompiler>, std::string> create();

  ~SlangCompiler();
  SlangCompiler(SlangCompiler const &) = delete;
  SlangCompiler &operator=(SlangCompiler const &) = delete;

  /**
   * @brief Compile every entry point of a Slang file to one SPIR-V module (Vulkan 1.3 target, ray query and image query allowed,
   * entry points keep their names). Any thread: compiles run one at a time, since the global session is not made for two at once.
   *
   * @param path The file's virtual path, which the includes are relative to.
   * @param source Its text.
   * @return The error is the compiler's own diagnostics (`file(line): error ...`), as text.
   */
  std::expected<CompiledShader, std::string> compile(std::string_view path, std::string_view source, SourceLoader const &loader);

private:
  struct Library;
  explicit SlangCompiler(std::unique_ptr<Library> library);

  std::unique_ptr<Library> library_;
  std::mutex mutex_;
};

} // namespace shaders
