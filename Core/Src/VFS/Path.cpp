#include "VFS/Path.hpp"

#include <cstddef>

namespace vfs {

namespace {

constexpr char upper(char c) noexcept { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c; }

bool equalsIgnoringCase(std::string_view text, std::string_view upperCaseWord) noexcept {
  if (text.size() != upperCaseWord.size()) {
    return false;
  }
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (upper(text[i]) != upperCaseWord[i]) {
      return false;
    }
  }
  return true;
}

// Windows treats these as devices whatever follows the first dot: "con", "Aux.txt", "com1.tar.gz".
bool isReservedDeviceName(std::string_view name) noexcept {
  std::string_view const stem = name.substr(0, name.find('.'));
  if (stem.size() == 3) {
    return equalsIgnoringCase(stem, "CON") || equalsIgnoringCase(stem, "PRN") || equalsIgnoringCase(stem, "AUX") ||
           equalsIgnoringCase(stem, "NUL");
  }
  if (stem.size() == 4 && stem[3] >= '1' && stem[3] <= '9') {
    return equalsIgnoringCase(stem.substr(0, 3), "COM") || equalsIgnoringCase(stem.substr(0, 3), "LPT");
  }
  return false;
}

} // namespace

bool isValidUtf8(std::string_view text) noexcept {
  std::size_t i = 0;
  auto const continuation = [&](std::size_t at, unsigned char low = 0x80, unsigned char high = 0xBF) {
    if (at >= text.size()) {
      return false;
    }
    auto const byte = static_cast<unsigned char>(text[at]);
    return byte >= low && byte <= high;
  };

  while (i < text.size()) {
    auto const lead = static_cast<unsigned char>(text[i]);
    if (lead < 0x80) {
      i += 1;
    } else if (lead >= 0xC2 && lead <= 0xDF) {
      if (!continuation(i + 1)) {
        return false;
      }
      i += 2;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
      // E0 must not start an overlong form, ED must not encode a surrogate (U+D800 to U+DFFF).
      unsigned char const low = lead == 0xE0 ? 0xA0 : 0x80;
      unsigned char const high = lead == 0xED ? 0x9F : 0xBF;
      if (!continuation(i + 1, low, high) || !continuation(i + 2)) {
        return false;
      }
      i += 3;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
      // F0 must not start an overlong form, F4 must not go past U+10FFFF.
      unsigned char const low = lead == 0xF0 ? 0x90 : 0x80;
      unsigned char const high = lead == 0xF4 ? 0x8F : 0xBF;
      if (!continuation(i + 1, low, high) || !continuation(i + 2) || !continuation(i + 3)) {
        return false;
      }
      i += 4;
    } else {
      return false;
    }
  }
  return true;
}

std::string_view nameProblem(std::string_view name) noexcept {
  if (name.empty()) {
    return "a name is empty";
  }
  if (name.size() > maxNameLength) {
    return "a name is longer than 255 bytes";
  }
  if (name == "." || name == "..") {
    return "'.' and '..' are not allowed";
  }
  for (char const c : name) {
    auto const byte = static_cast<unsigned char>(c);
    if (byte < 0x20 || byte == 0x7F) {
      return "a name contains a control character";
    }
    if (std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) {
      return "a name contains one of < > : \" / \\ | ? *";
    }
  }
  if (name.back() == ' ' || name.back() == '.') {
    return "a name ends with a space or a dot";
  }
  if (isReservedDeviceName(name)) {
    return "a name is one that Windows reserves for devices (CON, PRN, AUX, NUL, COM1-9, LPT1-9)";
  }
  if (!isValidUtf8(name)) {
    return "a name is not valid UTF-8";
  }
  return {};
}

std::string_view pathProblem(std::string_view path) noexcept {
  if (path.empty()) {
    return "the path is empty";
  }
  if (path.front() == '/') {
    return "the path starts with '/'";
  }
  if (path.back() == '/') {
    return "the path ends with '/'";
  }
  for (;;) {
    std::size_t const slash = path.find('/');
    if (std::string_view const problem = nameProblem(path.substr(0, slash)); !problem.empty()) {
      return problem;
    }
    if (slash == std::string_view::npos) {
      return {};
    }
    path.remove_prefix(slash + 1);
  }
}

} // namespace vfs
