#include "Shaders/SlangCompiler.hpp"

#include <cstdlib>
#include <cstring>
#include <format>

#ifdef ENGINE_HAS_SLANG

#include <atomic>
#include <vector>

#include <slang.h>
#include <slang-com-ptr.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <vulkan/vulkan.hpp>

#include "Assert/Assert.hpp"

namespace shaders {

namespace {

bool same(SlangUUID const &a, SlangUUID const b) { return std::memcmp(&a, &b, sizeof(SlangUUID)) == 0; }

/** A blob of bytes the compiler can hold on to. */
class TextBlob final : public ISlangBlob {
public:
  explicit TextBlob(std::string text) : text_(std::move(text)) {}

  SLANG_NO_THROW SlangResult SLANG_MCALL queryInterface(SlangUUID const &uuid, void **out) override {
    if (same(uuid, ISlangUnknown::getTypeGuid()) || same(uuid, ISlangBlob::getTypeGuid())) {
      addRef();
      *out = static_cast<ISlangBlob *>(this);
      return SLANG_OK;
    }
    return SLANG_E_NO_INTERFACE;
  }
  SLANG_NO_THROW uint32_t SLANG_MCALL addRef() override { return ++references_; }
  SLANG_NO_THROW uint32_t SLANG_MCALL release() override {
    uint32_t const left = --references_;
    if (left == 0) {
      delete this;
    }
    return left;
  }
  SLANG_NO_THROW void const *SLANG_MCALL getBufferPointer() override { return text_.data(); }
  SLANG_NO_THROW size_t SLANG_MCALL getBufferSize() override { return text_.size(); }

private:
  std::string text_;
  std::atomic<uint32_t> references_{1};
};

/** The files of a compile come from the caller's function. It lives on the stack of the compile, so it counts no references. */
class CallbackFileSystem final : public ISlangFileSystem {
public:
  explicit CallbackFileSystem(SourceLoader const &loader) : loader_(loader) {}

  /** @brief The reason the last refused file could not be read, for the compile's error message. */
  std::string const &lastFailure() const noexcept { return lastFailure_; }

  SLANG_NO_THROW SlangResult SLANG_MCALL queryInterface(SlangUUID const &uuid, void **out) override {
    if (same(uuid, ISlangUnknown::getTypeGuid()) || same(uuid, ISlangFileSystem::getTypeGuid())) {
      *out = static_cast<ISlangFileSystem *>(this);
      return SLANG_OK;
    }
    return SLANG_E_NO_INTERFACE;
  }
  SLANG_NO_THROW uint32_t SLANG_MCALL addRef() override { return 1; }
  SLANG_NO_THROW uint32_t SLANG_MCALL release() override { return 1; }
  SLANG_NO_THROW void *SLANG_MCALL castAs(SlangUUID const &uuid) override {
    if (same(uuid, ISlangUnknown::getTypeGuid()) || same(uuid, ISlangFileSystem::getTypeGuid())) {
      return static_cast<ISlangFileSystem *>(this);
    }
    return nullptr;
  }
  SLANG_NO_THROW SlangResult SLANG_MCALL loadFile(char const *path, ISlangBlob **out) override {
    std::string virtualPath = path;
    for (char &c : virtualPath) {
      if (c == '\\') {
        c = '/';
      }
    }
    std::expected<std::string, std::string> text = loader_(virtualPath);
    if (!text) {
      lastFailure_ = std::move(text.error());
      return SLANG_E_NOT_FOUND;
    }
    *out = new TextBlob(std::move(*text));
    return SLANG_OK;
  }

private:
  SourceLoader const &loader_;
  std::string lastFailure_;
};

std::string textOf(ISlangBlob *blob) {
  if (blob == nullptr || blob->getBufferSize() == 0) {
    return {};
  }
  std::string text(static_cast<char const *>(blob->getBufferPointer()), blob->getBufferSize());
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == '\0')) {
    text.pop_back();
  }
  return text;
}

vk::ShaderStageFlagBits stageOf(SlangStage stage) {
  switch (stage) {
  case SLANG_STAGE_VERTEX:
    return vk::ShaderStageFlagBits::eVertex;
  case SLANG_STAGE_HULL:
    return vk::ShaderStageFlagBits::eTessellationControl;
  case SLANG_STAGE_DOMAIN:
    return vk::ShaderStageFlagBits::eTessellationEvaluation;
  case SLANG_STAGE_GEOMETRY:
    return vk::ShaderStageFlagBits::eGeometry;
  case SLANG_STAGE_FRAGMENT:
    return vk::ShaderStageFlagBits::eFragment;
  case SLANG_STAGE_COMPUTE:
    return vk::ShaderStageFlagBits::eCompute;
  case SLANG_STAGE_RAY_GENERATION:
    return vk::ShaderStageFlagBits::eRaygenKHR;
  case SLANG_STAGE_INTERSECTION:
    return vk::ShaderStageFlagBits::eIntersectionKHR;
  case SLANG_STAGE_ANY_HIT:
    return vk::ShaderStageFlagBits::eAnyHitKHR;
  case SLANG_STAGE_CLOSEST_HIT:
    return vk::ShaderStageFlagBits::eClosestHitKHR;
  case SLANG_STAGE_MISS:
    return vk::ShaderStageFlagBits::eMissKHR;
  case SLANG_STAGE_CALLABLE:
    return vk::ShaderStageFlagBits::eCallableKHR;
  case SLANG_STAGE_MESH:
    return vk::ShaderStageFlagBits::eMeshEXT;
  case SLANG_STAGE_AMPLIFICATION:
    return vk::ShaderStageFlagBits::eTaskEXT;
  default:
    return vk::ShaderStageFlagBits{};
  }
}

} // namespace

/** The loaded library and the one global session (the part of the compiler that costs 116 ms to make). */
struct SlangCompiler::Library {
#ifdef _WIN32
  HMODULE handle = nullptr;
  ~Library() {
    session = nullptr; // the session before the library that holds its code
    if (handle != nullptr) {
      FreeLibrary(handle);
    }
  }
#else
  void *handle = nullptr;
  ~Library() {
    session = nullptr;
    if (handle != nullptr) {
      dlclose(handle);
    }
  }
#endif
  Slang::ComPtr<slang::IGlobalSession> session;

  // The reflection's C functions: slang.h wraps them in inline methods that call them directly, which would need the import
  // library at link time. They are looked up by name like the entry point that makes the session.
  SlangUInt (*entryPointCount)(SlangReflection *) = nullptr;
  SlangReflectionEntryPoint *(*entryPointByIndex)(SlangReflection *, SlangUInt) = nullptr;
  char const *(*entryPointName)(SlangReflectionEntryPoint *) = nullptr;
  SlangStage (*entryPointStage)(SlangReflectionEntryPoint *) = nullptr;

  template <class F> bool find(F &function, char const *name) const {
#ifdef _WIN32
    function = reinterpret_cast<F>(GetProcAddress(handle, name));
#else
    function = reinterpret_cast<F>(dlsym(handle, name));
#endif
    return function != nullptr;
  }
};

SlangCompiler::SlangCompiler(std::unique_ptr<Library> library) : library_(std::move(library)) {}

SlangCompiler::~SlangCompiler() = default;

std::expected<std::unique_ptr<SlangCompiler>, std::string> SlangCompiler::create() {
  auto library = std::make_unique<Library>();
  std::string tried;

#ifdef _WIN32
  std::vector<std::string> candidates;
  if (char const *const sdk = std::getenv("VULKAN_SDK")) {
    candidates.push_back(std::string(sdk) + "\\Bin\\slang.dll");
  }
  candidates.push_back("slang.dll");
  for (std::string const &candidate : candidates) {
    // With a full path, the DLLs it depends on (slang-compiler.dll...) are looked for beside it.
    library->handle = LoadLibraryExA(candidate.c_str(), nullptr, candidate.find('\\') != std::string::npos ? LOAD_WITH_ALTERED_SEARCH_PATH : 0);
    tried += (tried.empty() ? "" : ", ") + candidate;
    if (library->handle != nullptr) {
      break;
    }
  }
  auto *const createSession =
      library->handle != nullptr ? reinterpret_cast<SlangResult (*)(SlangInt, slang::IGlobalSession **)>(GetProcAddress(library->handle, "slang_createGlobalSession"))
                                 : nullptr;
#else
  std::vector<std::string> candidates;
  if (char const *const sdk = std::getenv("VULKAN_SDK")) {
    candidates.push_back(std::string(sdk) + "/lib/libslang.so");
  }
  candidates.push_back("libslang.so");
  for (std::string const &candidate : candidates) {
    library->handle = dlopen(candidate.c_str(), RTLD_NOW | RTLD_LOCAL);
    tried += (tried.empty() ? "" : ", ") + candidate;
    if (library->handle != nullptr) {
      break;
    }
  }
  auto *const createSession = library->handle != nullptr ? reinterpret_cast<SlangResult (*)(SlangInt, slang::IGlobalSession **)>(dlsym(library->handle, "slang_createGlobalSession"))
                                                          : nullptr;
#endif
  if (library->handle == nullptr) {
    return std::unexpected(std::format("the Slang library was not found (tried {}); install the Vulkan SDK", tried));
  }
  if (createSession == nullptr) {
    return std::unexpected("the Slang library has no slang_createGlobalSession");
  }
  if (SLANG_FAILED(createSession(SLANG_API_VERSION, library->session.writeRef()))) {
    return std::unexpected("Slang could not make its global session");
  }
  if (!library->find(library->entryPointCount, "spReflection_getEntryPointCount") ||
      !library->find(library->entryPointByIndex, "spReflection_getEntryPointByIndex") ||
      !library->find(library->entryPointName, "spReflectionEntryPoint_getName") ||
      !library->find(library->entryPointStage, "spReflectionEntryPoint_getStage")) {
    return std::unexpected("the Slang library lacks the reflection functions of its own header (a different version?)");
  }
  return std::unique_ptr<SlangCompiler>(new SlangCompiler(std::move(library)));
}

std::expected<CompiledShader, std::string> SlangCompiler::compile(std::string_view path, std::string_view source, SourceLoader const &loader) {
  std::lock_guard lock(mutex_);
  slang::IGlobalSession &global = *library_->session;

  CallbackFileSystem files(loader);
  slang::TargetDesc target = {};
  target.format = SLANG_SPIRV;
  target.profile = global.findProfile("spirv_1_4+spvRayQueryKHR+spvImageQuery");
  slang::CompilerOptionEntry options[1];
  options[0].name = slang::CompilerOptionName::VulkanUseEntryPointName;
  options[0].value.kind = slang::CompilerOptionValueKind::Int;
  options[0].value.intValue0 = 1;
  slang::SessionDesc description = {};
  description.targets = &target;
  description.targetCount = 1;
  description.fileSystem = &files;
  description.compilerOptionEntries = options;
  description.compilerOptionEntryCount = 1;

  Slang::ComPtr<slang::ISession> session;
  if (SLANG_FAILED(global.createSession(description, session.writeRef()))) {
    return std::unexpected("Slang could not make a session");
  }

  std::string const modulePath(path);
  // The module's name is the file's, without its folder and its suffix.
  std::string moduleName = modulePath.substr(modulePath.find_last_of('/') == std::string::npos ? 0 : modulePath.find_last_of('/') + 1);
  moduleName = moduleName.substr(0, moduleName.find_last_of('.'));
  std::string const text(source);

  Slang::ComPtr<ISlangBlob> diagnostics;
  Slang::ComPtr<slang::IModule> module;
  module = session->loadModuleFromSourceString(moduleName.c_str(), modulePath.c_str(), text.c_str(), diagnostics.writeRef());
  std::string messages = textOf(diagnostics);
  if (!module) {
    return std::unexpected(messages.empty() ? std::format("{}: Slang could not read the file{}", path,
                                                          files.lastFailure().empty() ? "" : ": " + files.lastFailure())
                                            : messages);
  }

  std::vector<slang::IComponentType *> parts{module};
  std::vector<Slang::ComPtr<slang::IEntryPoint>> entryPoints;
  SlangInt32 const count = module->getDefinedEntryPointCount();
  if (count == 0) {
    return std::unexpected(std::format("{}: the file defines no entry point (mark one with [shader(\"vertex\")] and so on)", path));
  }
  for (SlangInt32 i = 0; i < count; ++i) {
    Slang::ComPtr<slang::IEntryPoint> entry;
    module->getDefinedEntryPoint(i, entry.writeRef());
    parts.push_back(entry);
    entryPoints.push_back(std::move(entry));
  }

  Slang::ComPtr<slang::IComponentType> composed;
  Slang::ComPtr<ISlangBlob> composeDiagnostics;
  if (SLANG_FAILED(session->createCompositeComponentType(parts.data(), static_cast<SlangInt>(parts.size()), composed.writeRef(),
                                                         composeDiagnostics.writeRef()))) {
    return std::unexpected(textOf(composeDiagnostics));
  }
  Slang::ComPtr<slang::IComponentType> linked;
  Slang::ComPtr<ISlangBlob> linkDiagnostics;
  if (SLANG_FAILED(composed->link(linked.writeRef(), linkDiagnostics.writeRef()))) {
    return std::unexpected(textOf(linkDiagnostics));
  }
  Slang::ComPtr<ISlangBlob> code;
  Slang::ComPtr<ISlangBlob> codeDiagnostics;
  if (SLANG_FAILED(linked->getTargetCode(0, code.writeRef(), codeDiagnostics.writeRef()))) {
    return std::unexpected(textOf(codeDiagnostics));
  }

  CompiledShader result;
  auto const *bytes = static_cast<std::uint8_t const *>(code->getBufferPointer());
  result.binary.spirv.assign(bytes, bytes + code->getBufferSize());
  auto *const layout = reinterpret_cast<SlangReflection *>(linked->getLayout(0));
  Library const &functions = *library_;
  for (SlangUInt i = 0; i < functions.entryPointCount(layout); ++i) {
    SlangReflectionEntryPoint *const entry = functions.entryPointByIndex(layout, i);
    result.binary.entries.push_back(
        ShaderEntry{functions.entryPointName(entry), static_cast<std::uint32_t>(stageOf(functions.entryPointStage(entry)))});
  }
  for (std::string const &more : {textOf(composeDiagnostics), textOf(linkDiagnostics), textOf(codeDiagnostics)}) {
    if (!more.empty()) {
      messages += (messages.empty() ? "" : "\n") + more;
    }
  }
  result.warnings = std::move(messages);
  return result;
}

} // namespace shaders

#else // no Slang header when this was configured

namespace shaders {

struct SlangCompiler::Library {};

SlangCompiler::SlangCompiler(std::unique_ptr<Library> library) : library_(std::move(library)) {}

SlangCompiler::~SlangCompiler() = default;

std::expected<std::unique_ptr<SlangCompiler>, std::string> SlangCompiler::create() {
  return std::unexpected("this build has no Slang compiler (slang.h was not found when it was configured; install the Vulkan SDK and configure again)");
}

std::expected<CompiledShader, std::string> SlangCompiler::compile(std::string_view, std::string_view, SourceLoader const &) {
  return std::unexpected("this build has no Slang compiler");
}

} // namespace shaders

#endif
