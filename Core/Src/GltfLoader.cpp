#include "Engine/ModelData.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <utility>

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <stb_image.h>

namespace {

[[noreturn]] void fail(std::string const &what) { throw std::runtime_error(what); }

// ---- JSON: just enough of it to read a glTF file's description. ----

struct Json {
  enum class Kind { Null, Bool, Number, String, Array, Object };
  Kind kind = Kind::Null;
  bool boolean = false;
  double number = 0.0;
  std::string text;
  std::vector<Json> items;
  std::vector<std::string> keys; // (an object's members: the keys and, in the same order, the values)
  std::vector<Json> values;

  Json const *find(std::string_view key) const {
    if (kind != Kind::Object) {
      return nullptr;
    }
    for (std::size_t i = 0; i < keys.size(); ++i) {
      if (keys[i] == key) {
        return &values[i];
      }
    }
    return nullptr;
  }
  bool isNumber() const { return kind == Kind::Number; }
};

class JsonParser {
public:
  explicit JsonParser(std::string_view source) : source(source) {}

  Json parse() {
    Json value = parseValue(0);
    skipSpace();
    if (position != source.size()) {
      error("there is more after the end of the JSON");
    }
    return value;
  }

private:
  std::string_view source;
  std::size_t position = 0;

  [[noreturn]] void error(std::string const &what) const { fail("the glTF JSON is wrong at byte " + std::to_string(position) + ": " + what); }

  void skipSpace() {
    while (position < source.size() && (source[position] == ' ' || source[position] == '\t' || source[position] == '\n' || source[position] == '\r')) {
      ++position;
    }
  }

  bool take(char c) {
    skipSpace();
    if (position < source.size() && source[position] == c) {
      ++position;
      return true;
    }
    return false;
  }

  void expect(char c) {
    if (!take(c)) {
      error(std::string("expected ") + c);
    }
  }

  Json parseValue(int depth) {
    if (depth > 64) {
      error("nested too deeply");
    }
    skipSpace();
    if (position >= source.size()) {
      error("the file ends in the middle of a value");
    }
    char const c = source[position];
    Json value;
    if (c == '{') {
      ++position;
      value.kind = Json::Kind::Object;
      if (!take('}')) {
        do {
          skipSpace();
          std::string key = parseString();
          expect(':');
          value.keys.push_back(std::move(key));
          value.values.push_back(parseValue(depth + 1));
        } while (take(','));
        expect('}');
      }
    } else if (c == '[') {
      ++position;
      value.kind = Json::Kind::Array;
      if (!take(']')) {
        do {
          value.items.push_back(parseValue(depth + 1));
        } while (take(','));
        expect(']');
      }
    } else if (c == '"') {
      value.kind = Json::Kind::String;
      value.text = parseString();
    } else if (source.substr(position, 4) == "true") {
      position += 4;
      value.kind = Json::Kind::Bool;
      value.boolean = true;
    } else if (source.substr(position, 5) == "false") {
      position += 5;
      value.kind = Json::Kind::Bool;
    } else if (source.substr(position, 4) == "null") {
      position += 4;
    } else {
      value.kind = Json::Kind::Number;
      char const *begin = source.data() + position;
      char const *end = source.data() + source.size();
      auto const result = std::from_chars(begin, end, value.number);
      if (result.ec != std::errc() || !std::isfinite(value.number)) {
        error("a value was expected");
      }
      position += static_cast<std::size_t>(result.ptr - begin);
    }
    return value;
  }

  static void appendUtf8(std::string &out, uint32_t code) {
    if (code < 0x80) {
      out += static_cast<char>(code);
    } else if (code < 0x800) {
      out += static_cast<char>(0xC0 | (code >> 6));
      out += static_cast<char>(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
      out += static_cast<char>(0xE0 | (code >> 12));
      out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (code & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (code >> 18));
      out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (code & 0x3F));
    }
  }

  uint32_t parseHex4() {
    if (position + 4 > source.size()) {
      error("a \\u escape is cut short");
    }
    uint32_t code = 0;
    for (int i = 0; i < 4; ++i) {
      char const c = source[position++];
      code <<= 4;
      if (c >= '0' && c <= '9') {
        code |= static_cast<uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        code |= static_cast<uint32_t>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        code |= static_cast<uint32_t>(c - 'A' + 10);
      } else {
        error("a \\u escape needs four hex digits");
      }
    }
    return code;
  }

  std::string parseString() {
    if (position >= source.size() || source[position] != '"') {
      error("a string was expected");
    }
    ++position;
    std::string out;
    while (true) {
      if (position >= source.size()) {
        error("a string is not closed");
      }
      char const c = source[position++];
      if (c == '"') {
        return out;
      }
      if (c != '\\') {
        out += c;
        continue;
      }
      if (position >= source.size()) {
        error("a string is not closed");
      }
      char const escape = source[position++];
      switch (escape) {
      case '"': out += '"'; break;
      case '\\': out += '\\'; break;
      case '/': out += '/'; break;
      case 'b': out += '\b'; break;
      case 'f': out += '\f'; break;
      case 'n': out += '\n'; break;
      case 'r': out += '\r'; break;
      case 't': out += '\t'; break;
      case 'u': {
        uint32_t code = parseHex4();
        if (code >= 0xD800 && code < 0xDC00 && source.substr(position, 2) == "\\u") {
          position += 2;
          uint32_t const low = parseHex4();
          if (low >= 0xDC00 && low < 0xE000) {
            code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
          }
        }
        appendUtf8(out, code);
        break;
      }
      default: error("an unknown escape in a string");
      }
    }
  }
};

// ---- Bytes: the file's buffers and pictures can be in the file, beside it, or in the JSON itself (a data: URI). ----

int base64Value(char c) {
  if (c >= 'A' && c <= 'Z') {
    return c - 'A';
  }
  if (c >= 'a' && c <= 'z') {
    return c - 'a' + 26;
  }
  if (c >= '0' && c <= '9') {
    return c - '0' + 52;
  }
  if (c == '+' || c == '-') {
    return 62;
  }
  if (c == '/' || c == '_') {
    return 63;
  }
  return -1;
}

std::vector<uint8_t> decodeBase64(std::string_view text) {
  std::vector<uint8_t> out;
  out.reserve(text.size() / 4 * 3);
  uint32_t bits = 0;
  int count = 0;
  for (char c : text) {
    if (c == '=') {
      break;
    }
    int const value = base64Value(c);
    if (value < 0) {
      continue; // (white space and the like)
    }
    bits = (bits << 6) | static_cast<uint32_t>(value);
    if (++count == 4) {
      out.push_back(static_cast<uint8_t>(bits >> 16));
      out.push_back(static_cast<uint8_t>(bits >> 8));
      out.push_back(static_cast<uint8_t>(bits));
      bits = 0;
      count = 0;
    }
  }
  if (count == 3) {
    out.push_back(static_cast<uint8_t>(bits >> 10));
    out.push_back(static_cast<uint8_t>(bits >> 2));
  } else if (count == 2) {
    out.push_back(static_cast<uint8_t>(bits >> 4));
  }
  return out;
}

std::string decodePercent(std::string_view text) {
  std::string out;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '%' && i + 2 < text.size() && std::isxdigit(static_cast<unsigned char>(text[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(text[i + 2]))) {
      out += static_cast<char>(std::stoi(std::string(text.substr(i + 1, 2)), nullptr, 16));
      i += 2;
    } else {
      out += text[i];
    }
  }
  return out;
}

std::filesystem::path pathOf(std::string const &utf8) {
  return std::filesystem::path(std::u8string(reinterpret_cast<char8_t const *>(utf8.data()), utf8.size()));
}

std::vector<uint8_t> readWholeFile(std::filesystem::path const &path) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in) {
    fail("could not open " + path.string());
  }
  std::streamsize const size = in.tellg();
  if (size < 0 || static_cast<std::uint64_t>(size) > (std::uint64_t{1} << 31)) {
    fail(path.string() + " is too big");
  }
  std::vector<uint8_t> bytes(static_cast<std::size_t>(size));
  in.seekg(0);
  if (size > 0 && !in.read(reinterpret_cast<char *>(bytes.data()), size)) {
    fail("could not read " + path.string());
  }
  return bytes;
}

// ---- The reader. ----

class GltfReader {
public:
  explicit GltfReader(std::filesystem::path const &file) : file(file) {}

  ModelData read() {
    std::vector<uint8_t> const bytes = readWholeFile(file);
    std::string_view jsonText;
    if (bytes.size() >= 12 && std::memcmp(bytes.data(), "glTF", 4) == 0) {
      jsonText = parseBinaryContainer(bytes);
    } else {
      jsonText = std::string_view(reinterpret_cast<char const *>(bytes.data()), bytes.size());
    }
    root = JsonParser(jsonText).parse();
    if (root.kind != Json::Kind::Object) {
      fail("the glTF file does not hold an object");
    }
    checkExtensions();

    model.name = file.stem().string();
    Json const *scenes = root.find("scenes");
    Json const *nodes = root.find("nodes");
    if (!nodes || nodes->items.empty()) {
      fail("the glTF file has no nodes");
    }
    std::vector<int> roots;
    int sceneIndex = integer(root.find("scene"), 0);
    if (scenes && sceneIndex >= 0 && static_cast<std::size_t>(sceneIndex) < scenes->items.size()) {
      if (Json const *sceneNodes = scenes->items[static_cast<std::size_t>(sceneIndex)].find("nodes")) {
        for (Json const &node : sceneNodes->items) {
          roots.push_back(integer(&node, -1));
        }
      }
    } else {
      // No scene: every node that is nobody's child.
      std::vector<bool> isChild(nodes->items.size(), false);
      for (Json const &node : nodes->items) {
        if (Json const *children = node.find("children")) {
          for (Json const &child : children->items) {
            int const index = integer(&child, -1);
            if (index >= 0 && static_cast<std::size_t>(index) < isChild.size()) {
              isChild[static_cast<std::size_t>(index)] = true;
            }
          }
        }
      }
      for (std::size_t i = 0; i < isChild.size(); ++i) {
        if (!isChild[i]) {
          roots.push_back(static_cast<int>(i));
        }
      }
    }
    for (int node : roots) {
      visit(node, glm::mat4(1.0f), 0);
    }
    finish();
    return std::move(model);
  }

private:
  struct BufferView {
    int buffer = 0;
    std::size_t offset = 0;
    std::size_t length = 0;
    std::size_t stride = 0;
  };
  struct Elements {
    uint8_t const *data = nullptr; // null: all zeros
    std::size_t stride = 0;
    std::size_t count = 0;
    int components = 0;
    int componentType = 0;
    bool normalized = false;
  };

  std::filesystem::path file;
  Json root;
  std::vector<uint8_t> binaryChunk;
  std::map<int, std::vector<uint8_t>> buffers;
  ModelData model;
  std::map<int, uint32_t> materialOf;        // glTF material index (-1: none) -> index in model.materials
  std::map<int, int> imageOf;                // glTF image index -> index in model.images
  std::vector<std::vector<uint32_t>> indicesOfMaterial; // by index in model.materials
  bool boundsStarted = false;

  std::string_view parseBinaryContainer(std::vector<uint8_t> const &bytes) {
    auto word = [&](std::size_t at) {
      uint32_t value = 0;
      std::memcpy(&value, bytes.data() + at, 4);
      return value;
    };
    if (word(4) != 2) {
      fail("only glTF version 2 is supported");
    }
    std::size_t length = std::min<std::size_t>(word(8), bytes.size());
    std::string_view json;
    bool haveJson = false;
    for (std::size_t at = 12; at + 8 <= length;) {
      std::size_t const chunkLength = word(at);
      uint32_t const chunkType = word(at + 4);
      at += 8;
      if (chunkLength > length - at) {
        fail("a chunk of the .glb file is longer than the file");
      }
      if (chunkType == 0x4E4F534Au && !haveJson) {
        json = std::string_view(reinterpret_cast<char const *>(bytes.data() + at), chunkLength);
        haveJson = true;
      } else if (chunkType == 0x004E4942u && binaryChunk.empty()) {
        binaryChunk.assign(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.begin() + static_cast<std::ptrdiff_t>(at + chunkLength));
      }
      at += (chunkLength + 3) & ~std::size_t{3};
    }
    if (!haveJson) {
      fail("the .glb file has no JSON chunk");
    }
    return json;
  }

  void checkExtensions() const {
    Json const *required = root.find("extensionsRequired");
    if (!required) {
      return;
    }
    static const char *const KNOWN[] = {"KHR_materials_emissive_strength", "KHR_texture_transform", "KHR_mesh_quantization"};
    for (Json const &extension : required->items) {
      bool known = false;
      for (char const *name : KNOWN) {
        known = known || extension.text == name;
      }
      if (!known) {
        fail("the glTF file needs the extension " + extension.text + ", which is not supported");
      }
    }
  }

  static int integer(Json const *value, int fallback) {
    if (!value || !value->isNumber() || value->number < -2147483648.0 || value->number > 2147483647.0) {
      return fallback;
    }
    return static_cast<int>(value->number);
  }
  static float real(Json const *value, float fallback) { return value && value->isNumber() ? static_cast<float>(value->number) : fallback; }
  static bool flag(Json const *value, bool fallback) { return value && value->kind == Json::Kind::Bool ? value->boolean : fallback; }

  Json const &element(char const *list, int index) const {
    Json const *array = root.find(list);
    if (!array || index < 0 || static_cast<std::size_t>(index) >= array->items.size()) {
      fail(std::string("the glTF file refers to ") + list + "[" + std::to_string(index) + "], which is not there");
    }
    return array->items[static_cast<std::size_t>(index)];
  }

  static std::size_t sizeOf(Json const *value, std::size_t fallback) {
    if (!value || !value->isNumber() || value->number < 0.0 || value->number > 1.0e12) {
      return fallback;
    }
    return static_cast<std::size_t>(value->number);
  }

  // The bytes of a uri: a data: URI, or a file beside the glTF file.
  std::vector<uint8_t> readUri(std::string const &uri) const {
    if (uri.rfind("data:", 0) == 0) {
      std::size_t const comma = uri.find(',');
      if (comma == std::string::npos) {
        fail("a data: URI has no data");
      }
      return decodeBase64(std::string_view(uri).substr(comma + 1));
    }
    return readWholeFile(file.parent_path() / pathOf(decodePercent(uri)));
  }

  std::vector<uint8_t> const &bufferBytes(int index) {
    if (auto found = buffers.find(index); found != buffers.end()) {
      return found->second;
    }
    Json const &buffer = element("buffers", index);
    std::vector<uint8_t> bytes;
    if (Json const *uri = buffer.find("uri")) {
      bytes = readUri(uri->text);
    } else if (index == 0 && !binaryChunk.empty()) {
      bytes = binaryChunk;
    } else {
      fail("buffer " + std::to_string(index) + " has no data");
    }
    if (bytes.size() < sizeOf(buffer.find("byteLength"), 0)) {
      fail("buffer " + std::to_string(index) + " is shorter than it says");
    }
    return buffers.emplace(index, std::move(bytes)).first->second;
  }

  BufferView bufferView(int index) const {
    Json const &view = element("bufferViews", index);
    BufferView out;
    out.buffer = integer(view.find("buffer"), -1);
    out.offset = sizeOf(view.find("byteOffset"), 0);
    out.length = sizeOf(view.find("byteLength"), 0);
    out.stride = sizeOf(view.find("byteStride"), 0);
    return out;
  }

  static int componentSize(int componentType) {
    switch (componentType) {
    case 5120:
    case 5121: return 1;
    case 5122:
    case 5123: return 2;
    case 5125:
    case 5126: return 4;
    default: return 0;
    }
  }

  Elements elements(int index) {
    Json const &accessor = element("accessors", index);
    if (accessor.find("sparse")) {
      fail("accessor " + std::to_string(index) + " is sparse, which is not supported");
    }
    Elements out;
    out.count = sizeOf(accessor.find("count"), 0);
    out.componentType = integer(accessor.find("componentType"), 0);
    out.normalized = flag(accessor.find("normalized"), false);
    std::string const type = accessor.find("type") ? accessor.find("type")->text : "";
    out.components = type == "SCALAR" ? 1 : type == "VEC2" ? 2 : type == "VEC3" ? 3 : type == "VEC4" ? 4 : 0;
    int const size = componentSize(out.componentType);
    if (out.components == 0 || size == 0) {
      fail("accessor " + std::to_string(index) + " has a type that is not supported");
    }
    if (out.count > (std::size_t{1} << 28)) {
      fail("accessor " + std::to_string(index) + " has too many elements");
    }
    Json const *viewIndex = accessor.find("bufferView");
    if (!viewIndex) {
      return out; // all zeros
    }
    BufferView const view = bufferView(integer(viewIndex, -1));
    std::vector<uint8_t> const &bytes = bufferBytes(view.buffer);
    std::size_t const elementSize = static_cast<std::size_t>(out.components) * static_cast<std::size_t>(size);
    out.stride = view.stride != 0 ? view.stride : elementSize;
    std::size_t const start = view.offset + sizeOf(accessor.find("byteOffset"), 0);
    std::size_t const needed = out.count == 0 ? 0 : (out.count - 1) * out.stride + elementSize;
    if (start > bytes.size() || needed > bytes.size() - start || view.offset + view.length > bytes.size() ||
        sizeOf(accessor.find("byteOffset"), 0) + needed > view.length) {
      fail("accessor " + std::to_string(index) + " reaches past the end of its data");
    }
    out.data = bytes.data() + start;
    return out;
  }

  static float component(uint8_t const *at, int componentType, bool normalized) {
    switch (componentType) {
    case 5120: {
      int8_t v;
      std::memcpy(&v, at, 1);
      return normalized ? std::max(static_cast<float>(v) / 127.0f, -1.0f) : static_cast<float>(v);
    }
    case 5121: return normalized ? static_cast<float>(*at) / 255.0f : static_cast<float>(*at);
    case 5122: {
      int16_t v;
      std::memcpy(&v, at, 2);
      return normalized ? std::max(static_cast<float>(v) / 32767.0f, -1.0f) : static_cast<float>(v);
    }
    case 5123: {
      uint16_t v;
      std::memcpy(&v, at, 2);
      return normalized ? static_cast<float>(v) / 65535.0f : static_cast<float>(v);
    }
    case 5125: {
      uint32_t v;
      std::memcpy(&v, at, 4);
      return static_cast<float>(v);
    }
    default: {
      float v;
      std::memcpy(&v, at, 4);
      return v;
    }
    }
  }

  // The numbers of an accessor, `components` of each element (missing ones are zero).
  std::vector<float> readFloats(int index, int components) {
    Elements const found = elements(index);
    std::vector<float> out(found.count * static_cast<std::size_t>(components), 0.0f);
    if (!found.data) {
      return out;
    }
    int const size = componentSize(found.componentType);
    for (std::size_t i = 0; i < found.count; ++i) {
      for (int c = 0; c < std::min(components, found.components); ++c) {
        out[i * static_cast<std::size_t>(components) + static_cast<std::size_t>(c)] =
            component(found.data + i * found.stride + static_cast<std::size_t>(c * size), found.componentType, found.normalized);
      }
    }
    return out;
  }

  std::vector<uint32_t> readIndices(int index) {
    Elements const found = elements(index);
    if (found.components != 1 || (found.componentType != 5121 && found.componentType != 5123 && found.componentType != 5125)) {
      fail("the indices of a mesh have to be unsigned bytes, shorts or ints");
    }
    std::vector<uint32_t> out(found.count, 0u);
    if (!found.data) {
      return out;
    }
    int const size = componentSize(found.componentType);
    for (std::size_t i = 0; i < found.count; ++i) {
      uint8_t const *at = found.data + i * found.stride;
      uint32_t value = 0;
      std::memcpy(&value, at, static_cast<std::size_t>(size)); // (little endian)
      out[i] = value;
    }
    return out;
  }

  // ---- Materials and pictures. ----

  int imageIndex(Json const *textureInfo, bool &present) {
    present = false;
    if (!textureInfo) {
      return -1;
    }
    int const texture = integer(textureInfo->find("index"), -1);
    if (texture < 0) {
      return -1;
    }
    Json const &entry = element("textures", texture);
    int const source = integer(entry.find("source"), -1);
    if (source < 0) {
      return -1; // (a picture format that is not supported: the factor alone is used)
    }
    present = true;
    if (auto found = imageOf.find(source); found != imageOf.end()) {
      return found->second;
    }
    Json const &image = element("images", source);
    std::vector<uint8_t> bytes;
    if (Json const *uri = image.find("uri")) {
      bytes = readUri(uri->text);
    } else if (Json const *viewIndex = image.find("bufferView")) {
      BufferView const view = bufferView(integer(viewIndex, -1));
      std::vector<uint8_t> const &all = bufferBytes(view.buffer);
      if (view.offset > all.size() || view.length > all.size() - view.offset) {
        fail("a picture reaches past the end of its data");
      }
      bytes.assign(all.begin() + static_cast<std::ptrdiff_t>(view.offset), all.begin() + static_cast<std::ptrdiff_t>(view.offset + view.length));
    } else {
      fail("picture " + std::to_string(source) + " has no data");
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    std::unique_ptr<stbi_uc, void (*)(void *)> pixels(
        stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 4), stbi_image_free);
    if (!pixels || width <= 0 || height <= 0 || width > 16384 || height > 16384) {
      fail("picture " + std::to_string(source) + " could not be read (PNG and JPEG are supported, up to 16384 pixels)");
    }
    ModelImage decoded;
    decoded.width = static_cast<uint32_t>(width);
    decoded.height = static_cast<uint32_t>(height);
    decoded.rgba.assign(pixels.get(), pixels.get() + std::size_t{decoded.width} * decoded.height * 4);
    model.images.push_back(std::move(decoded));
    int const mine = static_cast<int>(model.images.size()) - 1;
    imageOf[source] = mine;
    return mine;
  }

  uint32_t materialIndex(int gltfIndex) {
    if (auto found = materialOf.find(gltfIndex); found != materialOf.end()) {
      return found->second;
    }
    ModelMaterial material;
    if (gltfIndex >= 0) {
      Json const &source = element("materials", gltfIndex);
      if (Json const *name = source.find("name")) {
        material.name = name->text;
      }
      bool present = false;
      if (Json const *pbr = source.find("pbrMetallicRoughness")) {
        if (Json const *color = pbr->find("baseColorFactor"); color && color->items.size() == 4) {
          for (std::size_t i = 0; i < 4; ++i) {
            material.baseColor[static_cast<int>(i)] = real(&color->items[i], 1.0f);
          }
        }
        material.metallic = std::clamp(real(pbr->find("metallicFactor"), 1.0f), 0.0f, 1.0f);
        material.roughness = std::clamp(real(pbr->find("roughnessFactor"), 1.0f), 0.0f, 1.0f);
        material.baseColorImage = imageIndex(pbr->find("baseColorTexture"), present);
        material.metallicRoughnessImage = imageIndex(pbr->find("metallicRoughnessTexture"), present);
      }
      if (Json const *normal = source.find("normalTexture")) {
        material.normalImage = imageIndex(normal, present);
        material.normalScale = real(normal->find("scale"), 1.0f);
      }
      if (Json const *occlusion = source.find("occlusionTexture")) {
        material.occlusionImage = imageIndex(occlusion, present);
        material.occlusionStrength = std::clamp(real(occlusion->find("strength"), 1.0f), 0.0f, 1.0f);
      }
      material.emissiveImage = imageIndex(source.find("emissiveTexture"), present);
      if (Json const *emissive = source.find("emissiveFactor"); emissive && emissive->items.size() == 3) {
        for (std::size_t i = 0; i < 3; ++i) {
          material.emissive[static_cast<int>(i)] = std::max(real(&emissive->items[i], 0.0f), 0.0f);
        }
      }
      if (Json const *extensions = source.find("extensions")) {
        if (Json const *strength = extensions->find("KHR_materials_emissive_strength")) {
          material.emissive *= std::max(real(strength->find("emissiveStrength"), 1.0f), 0.0f);
        }
      }
      std::string const mode = source.find("alphaMode") ? source.find("alphaMode")->text : "OPAQUE";
      material.alphaMask = mode == "MASK" || mode == "BLEND";
      material.alphaCutoff = mode == "BLEND" ? 0.5f : real(source.find("alphaCutoff"), 0.5f);
      material.doubleSided = flag(source.find("doubleSided"), false);
    } else {
      material.name = "default";
    }
    model.materials.push_back(std::move(material));
    indicesOfMaterial.emplace_back();
    uint32_t const mine = static_cast<uint32_t>(model.materials.size() - 1);
    materialOf[gltfIndex] = mine;
    return mine;
  }

  // ---- The scene. ----

  static glm::mat4 nodeMatrix(Json const &node) {
    if (Json const *matrix = node.find("matrix"); matrix && matrix->items.size() == 16) {
      glm::mat4 out(1.0f);
      for (int i = 0; i < 16; ++i) {
        out[i / 4][i % 4] = real(&matrix->items[static_cast<std::size_t>(i)], i % 5 == 0 ? 1.0f : 0.0f);
      }
      return out;
    }
    glm::vec3 translation(0.0f);
    glm::vec3 scale(1.0f);
    glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
    if (Json const *t = node.find("translation"); t && t->items.size() == 3) {
      translation = {real(&t->items[0], 0.0f), real(&t->items[1], 0.0f), real(&t->items[2], 0.0f)};
    }
    if (Json const *s = node.find("scale"); s && s->items.size() == 3) {
      scale = {real(&s->items[0], 1.0f), real(&s->items[1], 1.0f), real(&s->items[2], 1.0f)};
    }
    if (Json const *r = node.find("rotation"); r && r->items.size() == 4) {
      rotation = glm::quat(real(&r->items[3], 1.0f), real(&r->items[0], 0.0f), real(&r->items[1], 0.0f), real(&r->items[2], 0.0f));
      if (glm::dot(rotation, rotation) > 1e-12f) {
        rotation = glm::normalize(rotation);
      } else {
        rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
      }
    }
    return glm::translate(glm::mat4(1.0f), translation) * glm::mat4_cast(rotation) * glm::scale(glm::mat4(1.0f), scale);
  }

  void visit(int nodeIndex, glm::mat4 const &parent, int depth) {
    if (depth > 64) {
      fail("the glTF nodes are nested too deeply (or loop)");
    }
    Json const &node = element("nodes", nodeIndex);
    glm::mat4 const world = parent * nodeMatrix(node);
    if (int const mesh = integer(node.find("mesh"), -1); mesh >= 0) {
      addMesh(element("meshes", mesh), world);
    }
    if (Json const *children = node.find("children")) {
      for (Json const &child : children->items) {
        visit(integer(&child, -1), world, depth + 1);
      }
    }
  }

  // glTF's Y up (and -Z forward) to the game's Z up: (x, y, z) -> (x, -z, y), a turn of a quarter about X.
  static glm::vec3 toGame(glm::vec3 const &v) { return {v.x, -v.z, v.y}; }

  void grow(glm::vec3 const &p) {
    if (!boundsStarted) {
      model.boundsMin = model.boundsMax = p;
      boundsStarted = true;
    } else {
      model.boundsMin = glm::min(model.boundsMin, p);
      model.boundsMax = glm::max(model.boundsMax, p);
    }
  }

  void addMesh(Json const &mesh, glm::mat4 const &world) {
    Json const *primitives = mesh.find("primitives");
    if (!primitives) {
      return;
    }
    glm::mat3 const linear(world);
    glm::mat3 const normalMatrix = std::abs(glm::determinant(linear)) > 1e-12f ? glm::inverseTranspose(linear) : glm::mat3(1.0f);
    bool const mirrored = glm::determinant(linear) < 0.0f;
    for (Json const &primitive : primitives->items) {
      int const mode = integer(primitive.find("mode"), 4);
      if (mode < 4 || mode > 6) {
        continue; // (points and lines)
      }
      Json const *attributes = primitive.find("attributes");
      if (!attributes || !attributes->find("POSITION")) {
        continue;
      }
      std::vector<float> const positions = readFloats(integer(attributes->find("POSITION"), -1), 3);
      std::size_t const count = positions.size() / 3;
      bool const hasNormals = attributes->find("NORMAL") != nullptr;
      std::vector<float> normals;
      if (hasNormals) {
        normals = readFloats(integer(attributes->find("NORMAL"), -1), 3);
        if (normals.size() != positions.size()) {
          fail("a mesh has a different number of normals than positions");
        }
      }
      std::vector<float> uvs;
      if (attributes->find("TEXCOORD_0")) {
        uvs = readFloats(integer(attributes->find("TEXCOORD_0"), -1), 2);
        if (uvs.size() / 2 != count) {
          fail("a mesh has a different number of texture coordinates than positions");
        }
      }

      std::vector<uint32_t> listed;
      if (Json const *indexAccessor = primitive.find("indices")) {
        listed = readIndices(integer(indexAccessor, -1));
      } else {
        listed.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
          listed[i] = static_cast<uint32_t>(i);
        }
      }
      for (uint32_t index : listed) {
        if (index >= count) {
          fail("a mesh has an index past its last vertex");
        }
      }
      std::vector<uint32_t> triangles;
      if (mode == 4) {
        triangles = std::move(listed);
        triangles.resize(triangles.size() / 3 * 3);
      } else {
        for (std::size_t i = 0; i + 2 < listed.size(); ++i) {
          if (mode == 5) {
            bool const odd = (i & 1) != 0;
            triangles.insert(triangles.end(), {listed[odd ? i + 1 : i], listed[odd ? i : i + 1], listed[i + 2]});
          } else {
            triangles.insert(triangles.end(), {listed[0], listed[i + 1], listed[i + 2]});
          }
        }
      }
      if (triangles.empty()) {
        continue;
      }
      if (mirrored) {
        for (std::size_t i = 0; i < triangles.size(); i += 3) {
          std::swap(triangles[i + 1], triangles[i + 2]);
        }
      }

      uint32_t const material = materialIndex(integer(primitive.find("material"), -1));
      std::vector<uint32_t> &out = indicesOfMaterial[material];
      auto convertedPosition = [&](uint32_t i) { return toGame(glm::vec3(world * glm::vec4(positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2], 1.0f))); };
      auto texCoord = [&](uint32_t i) { return uvs.empty() ? glm::vec2(0.0f) : glm::vec2(uvs[i * 2], uvs[i * 2 + 1]); };
      uint32_t const base = static_cast<uint32_t>(model.vertices.size());
      if (hasNormals) {
        for (uint32_t i = 0; i < count; ++i) {
          glm::vec3 normal = normalMatrix * glm::vec3(normals[i * 3], normals[i * 3 + 1], normals[i * 3 + 2]);
          normal = glm::dot(normal, normal) > 1e-20f ? toGame(glm::normalize(normal)) : glm::vec3(0.0f, 0.0f, 1.0f);
          glm::vec3 const position = convertedPosition(i);
          grow(position);
          model.vertices.push_back({position, normal, texCoord(i)});
        }
        for (uint32_t index : triangles) {
          out.push_back(base + index);
        }
      } else {
        // No normals: every triangle is flat, and has vertices of its own.
        for (std::size_t t = 0; t < triangles.size(); t += 3) {
          std::array<glm::vec3, 3> corner = {convertedPosition(triangles[t]), convertedPosition(triangles[t + 1]), convertedPosition(triangles[t + 2])};
          glm::vec3 normal = glm::cross(corner[1] - corner[0], corner[2] - corner[0]);
          normal = glm::dot(normal, normal) > 1e-20f ? glm::normalize(normal) : glm::vec3(0.0f, 0.0f, 1.0f);
          for (std::size_t c = 0; c < 3; ++c) {
            grow(corner[c]);
            out.push_back(static_cast<uint32_t>(model.vertices.size()));
            model.vertices.push_back({corner[c], normal, texCoord(triangles[t + c])});
          }
        }
      }
    }
  }

  void finish() {
    for (std::size_t material = 0; material < indicesOfMaterial.size(); ++material) {
      std::vector<uint32_t> const &list = indicesOfMaterial[material];
      if (list.empty()) {
        continue;
      }
      model.primitives.push_back({static_cast<uint32_t>(model.indices.size()), static_cast<uint32_t>(list.size()), static_cast<uint32_t>(material)});
      model.indices.insert(model.indices.end(), list.begin(), list.end());
    }
    if (model.primitives.empty()) {
      fail("the glTF file has no triangles to draw");
    }
  }
};

} // namespace

ModelData loadGltf(std::filesystem::path const &file) {
  try {
    return GltfReader(file).read();
  } catch (std::bad_alloc const &) {
    throw std::runtime_error(file.filename().string() + ": too big to load");
  } catch (std::runtime_error const &error) {
    throw std::runtime_error(file.filename().string() + ": " + error.what());
  }
}
