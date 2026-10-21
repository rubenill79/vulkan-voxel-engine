#include "Shaders/SlangImporter.hpp"

#include "Logging/Log.hpp"
#include <cstring>

#include "Serialization/Binary.hpp"

namespace shaders {

namespace {

logging::Channel const shaderChannel{"shaders"};

} // namespace

std::expected<assets::Bytes, std::string> SlangImporter::import(assets::ImportContext &context) const {
  SlangCompiler *compiler = nullptr;
  {
    std::lock_guard lock(mutex_);
    if (!compiler_ && failure_.empty()) {
      std::expected<std::unique_ptr<SlangCompiler>, std::string> made = SlangCompiler::create();
      if (made) {
        compiler_ = std::move(*made);
      } else {
        failure_ = std::move(made.error());
      }
    }
    if (!compiler_) {
      return std::unexpected(failure_);
    }
    compiler = compiler_.get();
  }

  // Every file the compile asks for goes through the context, which records it as a dependency (also one that is missing, so
  // that its appearing imports again).
  SourceLoader const loader = [&context](std::string_view path) -> std::expected<std::string, std::string> {
    std::expected<assets::Bytes, std::string> bytes = context.readDependency(path);
    if (!bytes) {
      return std::unexpected(std::move(bytes.error()));
    }
    return std::string(reinterpret_cast<char const *>(bytes->data()), bytes->size());
  };
  std::expected<CompiledShader, std::string> compiled = compiler->compile(context.path(), context.sourceText(), loader);
  if (!compiled) {
    return std::unexpected(std::move(compiled.error()));
  }
  if (!compiled->warnings.empty()) {
    logging::warning(shaderChannel, "{}: {}", context.path(), compiled->warnings);
  }

  std::expected<std::vector<std::uint8_t>, serialization::Issue> encoded = serialization::toBinary(compiled->binary);
  if (!encoded) {
    return std::unexpected(serialization::formatBinary(encoded.error(), context.path()));
  }
  assets::Bytes result(&context.memory());
  result.resize(encoded->size());
  std::memcpy(result.data(), encoded->data(), encoded->size());
  return result;
}

} // namespace shaders
