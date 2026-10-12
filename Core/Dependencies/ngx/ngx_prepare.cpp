// Takes some of the objects out of NVIDIA's NGX static library (an MSVC `.lib`: an `ar` archive of COFF objects) so that GNU ld can link them.
//
//   ngx_prepare <library.lib> <output folder> <member>...
//
// Two things in an MSVC object that GNU ld gets wrong, and what is done to them here:
//  * The code is built with /Gy: every function is a COMDAT section, and they are all called `.text$mn`. ld takes the sections that share a name as copies of one
//    another and keeps one: the rest of the functions come out undefined. The COMDAT flag is cleared on every section, so they are plain sections.
//  * With that gone nothing says that the inline functions and the string constants that several objects hold are the same thing, and ld reports them as defined twice.
//    A symbol that an earlier object (in the order of the arguments) has defined already becomes a local one in the later object, which is what the COMDAT was for:
//    each object uses a copy of its own.
// The objects' `.drectve` sections (MSVC's linker directives, which ld complains about as corrupt on every link) are renamed so that ld leaves them alone.
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

constexpr uint32_t SCN_LNK_COMDAT = 0x1000;
constexpr uint8_t SYM_CLASS_EXTERNAL = 2;
constexpr uint8_t SYM_CLASS_STATIC = 3;
constexpr uint16_t MACHINE_AMD64 = 0x8664;

struct Member {
  std::string name; ///< the file name without any folder
  std::vector<uint8_t> data;
};

template <typename T> T read(const std::vector<uint8_t> &bytes, size_t offset) {
  T value;
  std::memcpy(&value, bytes.data() + offset, sizeof(T));
  return value;
}
template <typename T> void write(std::vector<uint8_t> &bytes, size_t offset, T value) { std::memcpy(bytes.data() + offset, &value, sizeof(T)); }

std::vector<uint8_t> readFile(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/// The members of an `ar` archive (the names of the long-name table are resolved, the symbol tables are left out).
std::vector<Member> readArchive(const std::vector<uint8_t> &file) {
  std::vector<Member> members;
  if (file.size() < 8 || std::memcmp(file.data(), "!<arch>\n", 8) != 0) {
    return members;
  }
  std::string longNames;
  size_t position = 8;
  while (position + 60 <= file.size()) {
    std::string name(reinterpret_cast<const char *>(file.data() + position), 16);
    std::string sizeText(reinterpret_cast<const char *>(file.data() + position + 48), 10);
    size_t size = static_cast<size_t>(std::stoull(sizeText));
    size_t body = position + 60;
    if (body + size > file.size()) {
      break;
    }
    while (!name.empty() && name.back() == ' ') {
      name.pop_back();
    }
    if (name == "//") {
      longNames.assign(reinterpret_cast<const char *>(file.data() + body), size);
    } else if (name != "/" && name != "/SYM64/") {
      if (name.size() > 1 && name[0] == '/' && std::isdigit(static_cast<unsigned char>(name[1]))) {
        size_t start = std::stoull(name.substr(1));
        size_t end = longNames.find_first_of(std::string("\n\0", 2), start);
        name = longNames.substr(start, end == std::string::npos ? std::string::npos : end - start);
      }
      if (!name.empty() && name.back() == '/') {
        name.pop_back();
      }
      size_t slash = name.find_last_of("/\\");
      if (slash != std::string::npos) {
        name = name.substr(slash + 1);
      }
      members.push_back({name, std::vector<uint8_t>(file.begin() + body, file.begin() + body + size)});
    }
    position = body + size + (size & 1);
  }
  return members;
}

/// Makes the object linkable by ld; `defined` holds the external symbols the objects before this one define.
bool prepare(std::vector<uint8_t> &object, std::unordered_set<std::string> &defined, const std::string &name) {
  if (object.size() < 20 || read<uint16_t>(object, 0) != MACHINE_AMD64) {
    std::fprintf(stderr, "ngx_prepare: %s is not an x64 COFF object\n", name.c_str());
    return false;
  }
  uint16_t sectionCount = read<uint16_t>(object, 2);
  uint32_t symbolTable = read<uint32_t>(object, 8);
  uint32_t symbolCount = read<uint32_t>(object, 12);
  uint16_t optionalSize = read<uint16_t>(object, 16);
  for (uint16_t i = 0; i < sectionCount; ++i) {
    size_t header = 20 + optionalSize + 40 * static_cast<size_t>(i);
    if (header + 40 > object.size()) {
      return false;
    }
    uint32_t flags = read<uint32_t>(object, header + 36);
    write<uint32_t>(object, header + 36, flags & ~SCN_LNK_COMDAT);
    if (std::memcmp(object.data() + header, ".drectve", 8) == 0) {
      std::memcpy(object.data() + header, ".ngxdrv", 8);
    }
  }
  size_t stringTable = static_cast<size_t>(symbolTable) + 18 * static_cast<size_t>(symbolCount);
  size_t localised = 0;
  for (uint32_t i = 0; i < symbolCount;) {
    size_t entry = static_cast<size_t>(symbolTable) + 18 * static_cast<size_t>(i);
    if (entry + 18 > object.size()) {
      return false;
    }
    uint8_t storageClass = object[entry + 16];
    uint8_t auxiliary = object[entry + 17];
    int16_t section = read<int16_t>(object, entry + 12);
    if (storageClass == SYM_CLASS_EXTERNAL && section > 0) {
      std::string symbol;
      if (read<uint32_t>(object, entry) == 0) {
        size_t offset = stringTable + read<uint32_t>(object, entry + 4);
        symbol = reinterpret_cast<const char *>(object.data() + offset);
      } else {
        symbol.assign(reinterpret_cast<const char *>(object.data() + entry), strnlen(reinterpret_cast<const char *>(object.data() + entry), 8));
      }
      if (!defined.insert(symbol).second) {
        object[entry + 16] = SYM_CLASS_STATIC;
        ++localised;
      }
    }
    i += 1 + auxiliary;
  }
  std::printf("ngx_prepare: %s: %u sections, %u symbols, %zu defined by an earlier object\n", name.c_str(), static_cast<unsigned>(sectionCount),
              static_cast<unsigned>(symbolCount), localised);
  return true;
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: ngx_prepare <library.lib> <output folder> <member>...\n");
    return 2;
  }
  std::vector<uint8_t> file = readFile(argv[1]);
  std::vector<Member> members = readArchive(file);
  if (members.empty()) {
    std::fprintf(stderr, "ngx_prepare: cannot read %s\n", argv[1]);
    return 1;
  }
  std::unordered_set<std::string> defined;
  for (int i = 3; i < argc; ++i) {
    const Member *found = nullptr;
    for (const Member &member : members) {
      if (member.name == argv[i]) {
        found = &member;
        break;
      }
    }
    if (!found) {
      std::fprintf(stderr, "ngx_prepare: %s has no member %s\n", argv[1], argv[i]);
      return 1;
    }
    std::vector<uint8_t> object = found->data;
    if (!prepare(object, defined, found->name)) {
      return 1;
    }
    std::string path = std::string(argv[2]) + "/" + found->name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(object.data()), static_cast<std::streamsize>(object.size()));
    if (!out) {
      std::fprintf(stderr, "ngx_prepare: cannot write %s\n", path.c_str());
      return 1;
    }
  }
  return 0;
}
