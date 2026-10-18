#include "Assets/Cache.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstring>
#include <format>
#include <fstream>
#include <new>
#include <random>
#include <system_error>
#include <utility>

#include "Math/Hash.hpp"

namespace assets {

namespace fs = std::filesystem;

namespace {

constexpr char magic[8] = {'E', 'N', 'G', 'C', 'O', 'O', 'K', '1'};

void putLittleEndian(std::byte *out, std::uint64_t value) noexcept {
  for (int i = 0; i < 8; ++i) {
    out[i] = static_cast<std::byte>((value >> (8 * i)) & 0xFF);
  }
}

std::uint64_t getLittleEndian(std::byte const *in) noexcept {
  std::uint64_t value = 0;
  for (int i = 0; i < 8; ++i) {
    value |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(in[i])) << (8 * i);
  }
  return value;
}

/** A name nobody else writes: this process's nonce and a counter, so that two writers never share a temporary file. */
std::string temporarySuffix() {
  static std::uint64_t const nonce = [] {
    std::random_device device;
    return (static_cast<std::uint64_t>(device()) << 32) | device();
  }();
  static std::atomic<std::uint64_t> counter{0};
  return std::format(".{:016x}.{}.tmp", nonce, counter.fetch_add(1));
}

/** The key a file name stands for (`0123456789abcdef.bin`), if it is one. */
bool keyOfName(std::string const &name, std::uint64_t &key) {
  if (name.size() != 16 + 4 || !name.ends_with(".bin")) {
    return false;
  }
  auto const [end, error] = std::from_chars(name.data(), name.data() + 16, key, 16);
  return error == std::errc() && end == name.data() + 16;
}

Error ioError(std::string message) { return Error{ErrorCode::Io, std::move(message)}; }

} // namespace

CookedCache::CookedCache(fs::path directory) : directory_(std::move(directory)) {}

fs::path CookedCache::objectPath(std::uint64_t key) const {
  std::string const name = std::format("{:016x}", key);
  return directory_ / "objects" / name.substr(0, 2) / (name + ".bin");
}

fs::path CookedCache::manifestPath() const { return directory_ / "manifest.json"; }

std::expected<void, Error> CookedCache::store(std::uint64_t key, std::span<std::byte const> bytes) const {
  fs::path const file = objectPath(key);
  std::error_code error;
  std::uintmax_t const existing = fs::file_size(file, error);
  if (!error && existing == headerBytes + bytes.size()) {
    return {};
  }
  fs::create_directories(file.parent_path(), error); // a failure shows up as the open's below

  fs::path temporary = file;
  temporary += temporarySuffix();
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out) {
      return std::unexpected(ioError(std::format("cannot write {}", temporary.string())));
    }
    std::byte header[headerBytes];
    std::memcpy(header, magic, sizeof(magic));
    putLittleEndian(header + 8, bytes.size());
    putLittleEndian(header + 16, math::hashBytes(bytes.data(), bytes.size()));
    out.write(reinterpret_cast<char const *>(header), static_cast<std::streamsize>(headerBytes));
    out.write(reinterpret_cast<char const *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    if (!out) {
      out.close();
      fs::remove(temporary, error);
      return std::unexpected(ioError(std::format("cannot write {}", temporary.string())));
    }
  }
  fs::rename(temporary, file, error);
  if (error) {
    // Another writer of the same key can have put its file there first and be reading it: the cache holds it, which is
    // all that was asked.
    std::error_code ignored;
    bool const there = fs::exists(file, ignored);
    fs::remove(temporary, ignored);
    if (!there) {
      return std::unexpected(ioError(std::format("cannot move {} into place: {}", temporary.string(), error.message())));
    }
  }
  return {};
}

std::expected<Bytes, Error> CookedCache::load(std::uint64_t key, std::pmr::memory_resource &memory) const {
  fs::path const file = objectPath(key);
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    std::error_code error;
    bool const missing = !fs::exists(file, error) && !error;
    return std::unexpected(Error{missing ? ErrorCode::NotFound : ErrorCode::Io,
                                 std::format("cannot open {}", file.string())});
  }
  in.seekg(0, std::ios::end);
  std::streamoff const size = in.tellg();
  in.seekg(0, std::ios::beg);
  if (size < static_cast<std::streamoff>(headerBytes)) {
    return std::unexpected(ioError(std::format("{} is damaged: {} bytes is shorter than its header", file.string(), size)));
  }
  std::byte header[headerBytes];
  if (!in.read(reinterpret_cast<char *>(header), static_cast<std::streamsize>(headerBytes))) {
    return std::unexpected(ioError(std::format("cannot read {}", file.string())));
  }
  if (std::memcmp(header, magic, sizeof(magic)) != 0) {
    return std::unexpected(ioError(std::format("{} is damaged: it does not start like a cooked file", file.string())));
  }
  std::uint64_t const payload = getLittleEndian(header + 8);
  std::uint64_t const expectedHash = getLittleEndian(header + 16);
  if (payload != static_cast<std::uint64_t>(size) - headerBytes) {
    return std::unexpected(
        ioError(std::format("{} is damaged: it says {} bytes of data and has {}", file.string(), payload,
                            static_cast<std::uint64_t>(size) - headerBytes)));
  }

  Bytes bytes{std::pmr::polymorphic_allocator<std::byte>(&memory)};
  try {
    bytes.resize(static_cast<std::size_t>(payload));
  } catch (std::bad_alloc const &) {
    return std::unexpected(
        Error{ErrorCode::LimitExceeded, std::format("no room in memory for the {} bytes of {}", payload, file.string())});
  }
  if (payload > 0 && !in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(payload))) {
    return std::unexpected(ioError(std::format("cannot read {}", file.string())));
  }
  if (math::hashBytes(bytes.data(), bytes.size()) != expectedHash) {
    return std::unexpected(ioError(std::format("{} is damaged: its data does not match its hash", file.string())));
  }
  return bytes;
}

bool CookedCache::contains(std::uint64_t key) const {
  std::error_code error;
  std::uintmax_t const size = fs::file_size(objectPath(key), error);
  return !error && size >= headerBytes;
}

bool CookedCache::remove(std::uint64_t key) const {
  std::error_code error;
  return fs::remove(objectPath(key), error) && !error;
}

std::vector<CookedCache::Object> CookedCache::objects() const {
  std::vector<Object> found;
  std::error_code error;
  fs::recursive_directory_iterator it(directory_ / "objects", fs::directory_options::skip_permission_denied, error);
  for (; !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
    std::error_code entryError;
    if (!it->is_regular_file(entryError) || entryError) {
      continue;
    }
    Object object;
    if (!keyOfName(it->path().filename().string(), object.key)) {
      continue;
    }
    object.fileBytes = it->file_size(entryError);
    if (entryError) {
      continue;
    }
    found.push_back(object);
  }
  std::ranges::sort(found, {}, &Object::key);
  return found;
}

std::size_t CookedCache::removeTemporaries() const {
  std::vector<fs::path> temporaries;
  std::error_code error;
  fs::recursive_directory_iterator it(directory_ / "objects", fs::directory_options::skip_permission_denied, error);
  for (; !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
    std::error_code entryError;
    if (it->is_regular_file(entryError) && !entryError && it->path().filename().string().ends_with(".tmp")) {
      temporaries.push_back(it->path());
    }
  }
  std::size_t removed = 0;
  for (fs::path const &path : temporaries) {
    std::error_code removeError;
    if (fs::remove(path, removeError) && !removeError) {
      ++removed;
    }
  }
  return removed;
}

} // namespace assets
