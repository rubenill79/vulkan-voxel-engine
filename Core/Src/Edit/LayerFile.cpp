#include "Edit/LayerFile.hpp"

#include <format>
#include <fstream>
#include <system_error>

#include "VFS/Path.hpp"

namespace edit {

std::filesystem::path editorLayerDirectory(std::filesystem::path const &stateDirectory) { return stateDirectory / "editor"; }

std::expected<std::filesystem::path, std::string> layerFilePath(std::filesystem::path const &layerDirectory, std::string_view virtualPath) {
  if (virtualPath.empty()) {
    return std::unexpected(std::string("the document has no path to save to"));
  }
  if (std::string_view const problem = vfs::pathProblem(virtualPath); !problem.empty()) {
    return std::unexpected(std::format("cannot save to \"{}\": {}", virtualPath, problem));
  }
  // A virtual path is names joined by '/', and every name is safe on both systems: joining them cannot leave the folder.
  std::filesystem::path file = layerDirectory;
  std::size_t begin = 0;
  while (begin <= virtualPath.size()) {
    std::size_t end = virtualPath.find('/', begin);
    if (end == std::string_view::npos) {
      end = virtualPath.size();
    }
    std::string_view const name = virtualPath.substr(begin, end - begin);
    file /= std::filesystem::path(std::u8string(reinterpret_cast<char8_t const *>(name.data()), name.size())); // virtual paths are UTF-8
    begin = end + 1;
  }
  return file;
}

std::expected<std::filesystem::path, std::string> saveToLayer(std::filesystem::path const &layerDirectory, std::string_view virtualPath,
                                                              std::string_view text) {
  std::expected<std::filesystem::path, std::string> file = layerFilePath(layerDirectory, virtualPath);
  if (!file) {
    return file;
  }
  std::error_code error;
  std::filesystem::create_directories(file->parent_path(), error);
  if (error) {
    return std::unexpected(std::format("cannot make {}: {}", file->parent_path().string(), error.message()));
  }
  std::filesystem::path temporary = *file;
  temporary += ".tmp";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.flush();
    if (!out) {
      out.close();
      std::filesystem::remove(temporary, error);
      return std::unexpected(std::format("cannot write {}", temporary.string()));
    }
  }
  std::filesystem::rename(temporary, *file, error);
  if (error) {
    std::string message = std::format("cannot replace {}: {}", file->string(), error.message());
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    return std::unexpected(std::move(message));
  }
  return file;
}

} // namespace edit
