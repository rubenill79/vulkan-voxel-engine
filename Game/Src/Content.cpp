#include "Content.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string_view>

#include <stb_image.h>

#include "Blocks.hpp"

namespace {

std::string lower(std::string text) {
  std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

std::string trim(std::string_view text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
    text.remove_prefix(1);
  }
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
    text.remove_suffix(1);
  }
  return std::string(text);
}

std::optional<bool> parseBool(std::string const &text) {
  std::string const value = lower(text);
  if (value == "true" || value == "yes" || value == "1") {
    return true;
  }
  if (value == "false" || value == "no" || value == "0") {
    return false;
  }
  return std::nullopt;
}

std::optional<int> parseInt(std::string const &text) {
  int value = 0;
  auto const end = text.data() + text.size();
  auto const result = std::from_chars(text.data(), end, value);
  if (result.ec != std::errc() || result.ptr != end) {
    return std::nullopt;
  }
  return value;
}

std::optional<float> parseFloat(std::string const &text) {
  float value = 0.0f;
  auto const end = text.data() + text.size();
  auto const result = std::from_chars(text.data(), end, value);
  if (result.ec != std::errc() || result.ptr != end || !std::isfinite(value)) {
    return std::nullopt;
  }
  return value;
}

// The terms of one side of a recipe: "2 ore_chunk + coal" (a term is an item's name, and a count before it if it is not 1); empty text has none.
std::optional<std::vector<RecipeTerm>> parseTerms(std::string const &text) {
  std::vector<RecipeTerm> terms;
  if (trim(text).empty()) {
    return terms;
  }
  std::size_t start = 0;
  while (true) {
    std::size_t const plus = text.find('+', start);
    std::istringstream words(text.substr(start, plus == std::string::npos ? std::string::npos : plus - start));
    std::string first;
    std::string second;
    std::string rest;
    if (!(words >> first)) {
      return std::nullopt;
    }
    RecipeTerm term;
    if (words >> second) {
      std::optional<int> count = parseInt(first);
      if ((words >> rest) || !count || *count < 1 || *count > 1000) {
        return std::nullopt;
      }
      term.count = static_cast<unsigned>(*count);
      term.item = lower(second);
    } else {
      term.item = lower(first);
    }
    terms.push_back(std::move(term));
    if (plus == std::string::npos) {
      return terms;
    }
    start = plus + 1;
  }
}

// What a machine digs: "iron_ore -> ore_chunk, copper_ore -> copper_chunk" (a block, an arrow, an item; each at most once).
std::optional<std::vector<MineTerm>> parseMines(std::string const &text) {
  std::vector<MineTerm> terms;
  std::size_t start = 0;
  while (true) {
    std::size_t const comma = text.find(',', start);
    std::string const part = text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    std::size_t const arrow = part.find("->");
    if (arrow == std::string::npos) {
      return std::nullopt;
    }
    std::istringstream blockWords(part.substr(0, arrow));
    std::istringstream itemWords(part.substr(arrow + 2));
    std::string block;
    std::string item;
    std::string rest;
    if (!(blockWords >> block) || (blockWords >> rest) || !(itemWords >> item) || (itemWords >> rest)) {
      return std::nullopt;
    }
    MineTerm term{lower(block), lower(item)};
    if (std::ranges::any_of(terms, [&](MineTerm const &other) { return other.block == term.block; })) {
      return std::nullopt;
    }
    terms.push_back(std::move(term));
    if (comma == std::string::npos) {
      return terms;
    }
    start = comma + 1;
  }
}

// The parts of a machine that move: terms separated by ';', each `spin <model> <axis x y z> <degrees a second>` or `slide <model> <axis x y z> <blocks each way> <times a second>`,
// with `at <x y z>` after it for where the part's origin is in the machine's own space.
std::optional<std::vector<PartAnimation>> parseAnimations(std::string const &text) {
  std::vector<PartAnimation> parts;
  std::size_t start = 0;
  while (true) {
    std::size_t const semicolon = text.find(';', start);
    std::istringstream words(text.substr(start, semicolon == std::string::npos ? std::string::npos : semicolon - start));
    std::string kind;
    PartAnimation part;
    if (!(words >> kind >> part.model)) {
      return std::nullopt;
    }
    kind = lower(kind);
    part.model = lower(part.model);
    if (kind == "spin") {
      part.kind = PartAnimation::Kind::Spin;
      if (!(words >> part.axis.x >> part.axis.y >> part.axis.z >> part.rate)) {
        return std::nullopt;
      }
    } else if (kind == "slide") {
      part.kind = PartAnimation::Kind::Slide;
      if (!(words >> part.axis.x >> part.axis.y >> part.axis.z >> part.amount >> part.frequency)) {
        return std::nullopt;
      }
    } else {
      return std::nullopt;
    }
    std::string at;
    if (words >> at) {
      if (lower(at) != "at" || !(words >> part.offset.x >> part.offset.y >> part.offset.z)) {
        return std::nullopt;
      }
      std::string rest;
      if (words >> rest) {
        return std::nullopt;
      }
    }
    float const length = glm::length(part.axis);
    if (!(length > 1e-4f) || !std::isfinite(length) || !std::isfinite(part.rate) || !std::isfinite(part.amount) || !std::isfinite(part.frequency)) {
      return std::nullopt;
    }
    part.axis /= length;
    parts.push_back(std::move(part));
    if (semicolon == std::string::npos) {
      return parts;
    }
    start = semicolon + 1;
  }
}

// The sides of a model that have ports: "back left" (each at most once).
std::optional<std::vector<Side>> parseSides(std::string const &text) {
  std::vector<Side> sides;
  std::istringstream words(text);
  std::string word;
  while (words >> word) {
    word = lower(word);
    Side side;
    if (word == "back") {
      side = Side::Back;
    } else if (word == "front") {
      side = Side::Front;
    } else if (word == "left") {
      side = Side::Left;
    } else if (word == "right") {
      side = Side::Right;
    } else {
      return std::nullopt;
    }
    if (std::ranges::find(sides, side) != sides.end()) {
      return std::nullopt;
    }
    sides.push_back(side);
  }
  if (sides.empty()) {
    return std::nullopt;
  }
  return sides;
}

// "smoke 0 0 1.3 rate 7 size 0.25; steam 0.3 0 0.9": what a machine lets out, from where (in its own space), and optionally how many a second and how big.
std::optional<std::vector<EmitterSpec>> parseEmitters(std::string const &text) {
  std::vector<EmitterSpec> emitters;
  std::size_t start = 0;
  while (true) {
    std::size_t const semicolon = text.find(';', start);
    std::istringstream words(text.substr(start, semicolon == std::string::npos ? std::string::npos : semicolon - start));
    std::string kind;
    EmitterSpec emitter;
    if (!(words >> kind >> emitter.offset.x >> emitter.offset.y >> emitter.offset.z)) {
      return std::nullopt;
    }
    kind = lower(kind);
    if (kind == "smoke") {
      emitter.kind = ParticleKind::Smoke;
    } else if (kind == "steam") {
      emitter.kind = ParticleKind::Steam;
    } else if (kind == "sparks") {
      emitter.kind = ParticleKind::Sparks;
    } else {
      return std::nullopt;
    }
    if (!std::isfinite(emitter.offset.x) || !std::isfinite(emitter.offset.y) || !std::isfinite(emitter.offset.z) || glm::length(emitter.offset) > 64.0f) {
      return std::nullopt;
    }
    std::string word;
    while (words >> word) {
      float number = 0.0f;
      if (!(words >> number) || !std::isfinite(number)) {
        return std::nullopt;
      }
      word = lower(word);
      if (word == "rate" && number >= 0.5f && number <= 40.0f) {
        emitter.rate = number;
      } else if (word == "size" && number > 0.0f && number <= 2.0f) {
        emitter.size = number;
      } else {
        return std::nullopt;
      }
    }
    emitters.push_back(emitter);
    if (emitters.size() > 8) {
      return std::nullopt;
    }
    if (semicolon == std::string::npos) {
      return emitters;
    }
    start = semicolon + 1;
  }
}

std::optional<glm::vec3> parseColor(std::string const &text) {
  std::istringstream in(text);
  glm::vec3 color;
  if (!(in >> color.x >> color.y >> color.z)) {
    return std::nullopt;
  }
  std::string rest;
  if (in >> rest) {
    return std::nullopt;
  }
  return color;
}

// One section of blocks.ini as it was read.
struct Section {
  std::string name;
  int line = 0;
  std::map<std::string, std::pair<std::string, int>> values; // key -> (value, line)
};

// A file of sections of `key = value` lines (see loadContent()). A file that is not there has none. `label` is the file's name in the problems.
std::vector<Section> readSections(std::filesystem::path const &path, std::string const &label, std::vector<std::string> &problems) {
  std::vector<Section> sections;
  std::ifstream file(path);
  if (!file) {
    return sections;
  }
  auto problem = [&](std::string const &where, std::string const &what) { problems.push_back(where + ": " + what); };
  std::string text;
  int lineNumber = 0;
  while (std::getline(file, text)) {
    ++lineNumber;
    // (A # after a space ends the line's text: a comment.)
    for (std::size_t i = 1; i < text.size(); ++i) {
      if (text[i] == '#' && std::isspace(static_cast<unsigned char>(text[i - 1]))) {
        text.resize(i);
        break;
      }
    }
    std::string const line = trim(text);
    std::string const where = label + ":" + std::to_string(lineNumber);
    if (line.empty() || line[0] == '#' || line[0] == ';') {
      continue;
    }
    if (line.front() == '[') {
      if (line.back() != ']') {
        problem(where, "a section's name has to end with ]");
        sections.push_back(Section{"", lineNumber, {}}); // (its lines are skipped)
        continue;
      }
      sections.push_back(Section{trim(std::string_view(line).substr(1, line.size() - 2)), lineNumber, {}});
      continue;
    }
    std::size_t const equals = line.find('=');
    if (equals == std::string::npos || sections.empty()) {
      problem(where, sections.empty() ? "a line before the first [section]" : "a line has to be key = value");
      continue;
    }
    sections.back().values[lower(trim(std::string_view(line).substr(0, equals)))] = {trim(std::string_view(line).substr(equals + 1)),
                                                                                   lineNumber};
  }
  return sections;
}

} // namespace

uint32_t Content::tileCount() const {
  return static_cast<uint32_t>(tiles.size() / (std::size_t{TILE_SIZE} * TILE_SIZE * 4));
}

Content loadContent(std::filesystem::path const &directory) {
  Content content;
  auto problem = [&](std::string const &where, std::string const &what) { content.problems.push_back(where + ": " + what); };

  // The tiles: every PNG in `tiles`, in the order of their names, so that a tile keeps its layer for as long as the files are the same.
  std::map<std::string, uint32_t> tileLayers; // lower case name -> layer
  std::error_code error;
  std::vector<std::filesystem::path> files;
  if (std::filesystem::is_directory(directory / "tiles", error)) {
    for (auto const &entry : std::filesystem::directory_iterator(directory / "tiles", error)) {
      if (entry.is_regular_file() && lower(entry.path().extension().string()) == ".png") {
        files.push_back(entry.path());
      }
    }
  }
  std::ranges::sort(files);
  for (std::filesystem::path const &tileFile : files) {
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc *pixels = stbi_load(tileFile.string().c_str(), &width, &height, &channels, 4);
    std::string const label = "tiles/" + tileFile.filename().string();
    if (!pixels) {
      problem(label, "could not be read as a picture");
      continue;
    }
    if (width != static_cast<int>(TILE_SIZE) || height != static_cast<int>(TILE_SIZE)) {
      problem(label, "is " + std::to_string(width) + "x" + std::to_string(height) + " pixels, a tile has to be " + std::to_string(TILE_SIZE) +
                         "x" + std::to_string(TILE_SIZE));
    } else {
      tileLayers[lower(tileFile.stem().string())] = TILE_COUNT + content.tileCount();
      content.tiles.insert(content.tiles.end(), pixels, pixels + std::size_t{TILE_SIZE} * TILE_SIZE * 4);
      content.tileMaterials.emplace_back();
    }
    stbi_image_free(pixels);
  }
  auto findTile = [&](std::string name) -> std::optional<uint32_t> {
    name = lower(trim(name));
    if (name.ends_with(".png")) {
      name.resize(name.size() - 4);
    }
    if (auto it = tileLayers.find(name); it != tileLayers.end()) {
      return it->second;
    }
    return builtInTile(name);
  };

  // blocks.ini: sections of `key = value` lines.
  std::vector<Section> const sections = readSections(directory / "blocks.ini", "blocks.ini", content.problems);

  std::set<int> usedIds;
  // Which material settings of a tile some block has already given (roughness, metallic, relief), and which block: a second block may not say otherwise.
  struct GivenMaterial {
    std::array<std::optional<float>, 3> values;
    std::array<std::string, 3> by;
  };
  std::map<uint32_t, GivenMaterial> givenMaterials;
  for (Section const &section : sections) {
    if (section.name.empty()) {
      continue;
    }
    std::string const where = "blocks.ini:[" + section.name + "]";
    auto value = [&](std::string const &key) -> std::optional<std::string> {
      auto it = section.values.find(key);
      return it == section.values.end() ? std::nullopt : std::optional<std::string>(it->second.first);
    };
    bool ok = true;
    auto fail = [&](std::string const &what) {
      problem(where, what);
      ok = false;
    };
    static std::set<std::string> const KNOWN = {"id",    "name",  "tile",     "top",       "side",        "bottom", "tint",
                                                "translucent", "fluid", "reflective", "glossy", "plant", "sways", "placeable", "height", "landtint",
                                                "roughness", "metallic", "relief"};
    for (auto const &[key, found] : section.values) {
      if (!KNOWN.contains(key)) {
        fail("line " + std::to_string(found.second) + ": there is no setting called \"" + key + "\"");
      }
    }
    ContentBlock block;
    block.name = value("name").value_or(section.name);
    // The number.
    if (auto id = value("id")) {
      std::optional<int> number = parseInt(*id);
      if (!number || *number < FIRST_CONTENT_BLOCK || *number > 255) {
        fail("id has to be a whole number from " + std::to_string(FIRST_CONTENT_BLOCK) + " to 255 (the lower ones are the game's own)");
      } else if (!usedIds.insert(*number).second) {
        fail("id " + *id + " is used by another block");
      } else {
        block.id = static_cast<BlockId>(*number);
      }
    } else {
      fail("it has no id");
    }
    // The tiles.
    auto tileOf = [&](std::string const &key) -> std::optional<uint32_t> {
      auto name = value(key);
      if (!name) {
        return std::nullopt;
      }
      std::optional<uint32_t> tile = findTile(*name);
      if (!tile) {
        fail(key + ": there is no tile called \"" + *name + "\" (a PNG in the tiles folder, or one of the game's own)");
      }
      return tile;
    };
    std::optional<uint32_t> all = tileOf("tile");
    std::optional<uint32_t> top = tileOf("top");
    std::optional<uint32_t> side = tileOf("side");
    std::optional<uint32_t> bottom = tileOf("bottom");
    top = top ? top : all;
    side = side ? side : (all ? all : top);
    bottom = bottom ? bottom : (all ? all : (value("side") ? side : top));
    if (!top && ok) {
      fail("it needs a tile (tile = ..., or top = ...)");
    }
    if (top) {
      block.type.topTile = *top;
      block.type.sideTile = side ? *side : *top;
      block.type.bottomTile = bottom ? *bottom : *top;
    }
    // The rest.
    auto flag = [&](std::string const &key, bool &out) {
      if (auto flagText = value(key)) {
        if (std::optional<bool> parsed = parseBool(*flagText)) {
          out = *parsed;
        } else {
          fail(key + " has to be true or false");
        }
      }
    };
    flag("translucent", block.type.translucent);
    flag("fluid", block.type.fluid);
    flag("reflective", block.type.reflective);
    flag("glossy", block.type.glossy);
    flag("plant", block.type.plant);
    flag("sways", block.type.sways);
    flag("placeable", block.placeable);
    if (auto tintText = value("tint")) {
      if (std::optional<glm::vec3> color = parseColor(*tintText)) {
        block.type.tint = *color;
      } else {
        fail("tint has to be three numbers, like 1 0.8 0.6");
      }
    }
    if (auto heightText = value("height")) {
      std::optional<int> sixteenths = parseInt(*heightText);
      if (!sixteenths || *sixteenths < 1 || *sixteenths > 16) {
        fail("height has to be a whole number from 1 to 16 (sixteenths of a block)");
      } else {
        block.type.height = static_cast<uint8_t>(*sixteenths);
      }
    }
    if (auto landText = value("landtint")) {
      std::string const kind = lower(*landText);
      if (kind == "none") {
        block.type.landTint = 0;
      } else if (kind == "grass") {
        block.type.landTint = LAND_TINT_GRASS;
      } else if (kind == "sand") {
        block.type.landTint = LAND_TINT_SAND;
      } else if (kind == "foliage") {
        block.type.landTint = LAND_TINT_FOLIAGE;
      } else if (kind == "water") {
        block.type.landTint = LAND_TINT_WATER;
      } else {
        fail("landTint has to be none, grass, sand, foliage or water");
      }
    }
    // The material of the tiles it uses.
    std::array<std::optional<float>, 3> material;
    {
      static constexpr char const *KEYS[3] = {"roughness", "metallic", "relief"};
      static constexpr float HIGHEST[3] = {1.0f, 1.0f, 3.0f};
      for (std::size_t i = 0; i < 3; ++i) {
        if (auto text = value(KEYS[i])) {
          std::optional<float> number = parseFloat(*text);
          if (!number || *number < 0.0f || *number > HIGHEST[i]) {
            fail(std::string(KEYS[i]) + " has to be a number from 0 to " + (i == 2 ? "3" : "1"));
          } else {
            material[i] = *number;
          }
        }
      }
    }
    if (ok && top && (material[0] || material[1] || material[2])) {
      static constexpr char const *KEYS[3] = {"roughness", "metallic", "relief"};
      std::set<uint32_t> layers = {block.type.topTile, block.type.sideTile, block.type.bottomTile};
      bool ownTile = false;
      for (uint32_t layer : layers) {
        if (layer < TILE_COUNT) {
          ownTile = true;
          continue;
        }
        GivenMaterial &given = givenMaterials[layer];
        TileMaterial &target = content.tileMaterials[layer - TILE_COUNT];
        float *const fields[3] = {&target.roughness, &target.metallic, &target.bump};
        for (std::size_t i = 0; i < 3; ++i) {
          if (!material[i]) {
            continue;
          }
          if (given.values[i] && std::abs(*given.values[i] - *material[i]) > 1e-6f) {
            problem(where, std::string(KEYS[i]) + " is left as " + std::to_string(*given.values[i]) + ", which block " + given.by[i] + " gave the tile it shares");
            continue;
          }
          given.values[i] = *material[i];
          given.by[i] = section.name;
          *fields[i] = *material[i];
        }
      }
      if (ownTile) {
        problem(where, "roughness, metallic and relief are ignored for the faces that use one of the game's own tiles (their materials are the game's): use a tile of your own");
      }
    }
    if (ok) {
      content.blocks.push_back(std::move(block));
    }
  }

  // The models: every .glb and .gltf in `models`, in the order of their names, set up by the sections of models.ini named after them.
  std::vector<std::filesystem::path> modelFiles;
  if (std::filesystem::is_directory(directory / "models", error)) {
    for (auto const &entry : std::filesystem::directory_iterator(directory / "models", error)) {
      std::string const extension = lower(entry.path().extension().string());
      if (entry.is_regular_file() && (extension == ".glb" || extension == ".gltf")) {
        modelFiles.push_back(entry.path());
      }
    }
  }
  std::ranges::sort(modelFiles);
  std::vector<Section> const modelSections = readSections(directory / "models.ini", "models.ini", content.problems);
  std::set<std::string> modelIds;
  for (std::filesystem::path const &modelFile : modelFiles) {
    ContentModel model;
    model.id = lower(modelFile.stem().string());
    if (!modelIds.insert(model.id).second) {
      problem("models/" + modelFile.filename().string(), "there is another model with this name (a .glb and a .gltf?)");
      continue;
    }
    model.name = modelFile.stem().string();
    std::ranges::replace(model.name, '_', ' ');
    if (!model.name.empty()) {
      model.name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(model.name[0])));
    }
    bool ok = true;
    ModelLight light;
    bool lit = false;        // `light` was given
    std::string lightDetail; // the first of light_intensity, light_radius and light_offset that was given
    for (Section const &section : modelSections) {
      if (lower(section.name) != model.id) {
        continue;
      }
      std::string const where = "models.ini:[" + section.name + "]";
      for (auto const &[key, found] : section.values) {
        if (key == "light") {
          std::optional<glm::vec3> color = parseColor(found.first);
          if (!color || glm::any(glm::lessThan(*color, glm::vec3(0.0f))) || glm::any(glm::greaterThan(*color, glm::vec3(1.0f)))) {
            problem(where, "light has to be three numbers from 0 to 1, like 1 0.8 0.5 (the color of the light)");
            ok = false;
          } else {
            light.color = *color;
            lit = true;
          }
        } else if (key == "light_intensity" || key == "light_radius") {
          std::optional<float> number = parseFloat(found.first);
          float const high = key == "light_radius" ? 200.0f : 100.0f;
          if (!number || *number <= 0.0f || *number > high) {
            problem(where, key + " has to be a number from 0 to " + std::to_string(static_cast<int>(high)));
            ok = false;
          } else {
            (key == "light_radius" ? light.radius : light.intensity) = *number;
            lightDetail = lightDetail.empty() ? key : lightDetail;
          }
        } else if (key == "light_offset") {
          std::optional<glm::vec3> offset = parseColor(found.first); // (three numbers)
          if (!offset || glm::any(glm::greaterThan(glm::abs(*offset), glm::vec3(100.0f)))) {
            problem(where, "light_offset has to be three numbers, like 0 0 1.25 (where the light is, in the model's own space)");
            ok = false;
          } else {
            light.offset = *offset;
            lightDetail = lightDetail.empty() ? key : lightDetail;
          }
        } else if (key == "name") {
          model.name = found.first;
        } else if (key == "scale") {
          std::optional<float> scale = parseFloat(found.first);
          if (scale && *scale >= 0.001f && *scale <= 1000.0f) {
            model.scale = *scale;
          } else {
            problem(where, "scale has to be a number from 0.001 to 1000");
            ok = false;
          }
        } else if (key == "placeable") {
          if (std::optional<bool> flag = parseBool(found.first)) {
            model.placeable = *flag;
          } else {
            problem(where, "placeable has to be true or false");
            ok = false;
          }
        } else if (key == "depot") {
          if (std::optional<bool> flag = parseBool(found.first)) {
            model.machine.depot = *flag;
          } else {
            problem(where, "depot has to be true or false");
            ok = false;
          }
        } else if (key == "role") {
          std::string const role = lower(found.first);
          if (role == "none") {
            model.machine.role = Role::None;
          } else if (role == "belt") {
            model.machine.role = Role::Belt;
          } else if (role == "machine") {
            model.machine.role = Role::Machine;
          } else if (role == "chest") {
            model.machine.role = Role::Chest;
          } else if (role == "item") {
            model.machine.role = Role::Item;
          } else if (role == "pole") {
            model.machine.role = Role::Pole;
          } else {
            problem(where, "role has to be none, belt, machine, chest, item or pole");
            ok = false;
          }
        } else if (key == "power" || key == "generates" || key == "reach") {
          std::optional<float> number = parseFloat(found.first);
          if (!number || *number <= 0.0f || *number > 100000.0f) {
            problem(where, key + " has to be a number above 0");
            ok = false;
          } else {
            (key == "power" ? model.machine.power : key == "generates" ? model.machine.generates : model.machine.reach) = *number;
          }
        } else if (key == "animate") {
          std::optional<std::vector<PartAnimation>> parts = parseAnimations(found.first);
          if (!parts) {
            problem(where, "animate has to be like \"spin gear_part 0 0 1 90 at 0 0 0.7; slide piston 0 0 1 0.1 1\" (spin or slide, the part's model, the axis, the speed: degrees a second, or blocks each way and times a second; at x y z for where it is)");
            ok = false;
          } else {
            model.machine.animations = std::move(*parts);
          }
        } else if (key == "emit") {
          std::optional<std::vector<EmitterSpec>> emitters = parseEmitters(found.first);
          if (!emitters) {
            problem(where, "emit has to be like \"smoke 0 0 1.3 rate 7 size 0.25; steam 0.3 0 0.9\" (smoke, steam or sparks, where it comes out in the machine's own space, and optionally rate: how many a second, 0.5 to 40, and size: the radius they start with, to 2 blocks; at most 8)");
            ok = false;
          } else {
            model.machine.emitters = std::move(*emitters);
          }
        } else if (key == "out_height") {
          std::optional<float> number = parseFloat(found.first);
          if (!number || *number <= 0.0f || *number > 100.0f) {
            problem(where, "out_height has to be a number above 0 (how high the output ports are above the model's origin)");
            ok = false;
          } else {
            model.machine.outputHeight = *number;
          }
        } else if (key == "speed" || key == "time" || key == "port_height" || key == "rate" || key == "burn") {
          std::optional<float> number = parseFloat(found.first);
          if (!number || *number <= 0.0f || *number > 1000.0f) {
            problem(where, key + " has to be a number above 0");
            ok = false;
          } else {
            (key == "speed"  ? model.machine.speed
             : key == "time" ? model.machine.recipe.time
             : key == "rate" ? model.machine.rate
             : key == "burn" ? model.machine.burn
                             : model.machine.portHeight) = *number;
          }
        } else if (key == "fuel") {
          std::istringstream words(found.first);
          std::string item;
          std::string rest;
          if (!(words >> item) || (words >> rest)) {
            problem(where, "fuel has to be the name of one item (like fuel = coal_chunk)");
            ok = false;
          } else {
            model.machine.fuel = lower(item);
          }
        } else if (key == "cost") {
          std::optional<std::vector<RecipeTerm>> terms = parseTerms(found.first);
          if (!terms || terms->empty()) {
            problem(where, "cost has to be like \"2 ingot + copper_ingot\" (the items it takes to place it, a count before a name when it is not 1)");
            ok = false;
          } else {
            model.machine.cost = std::move(*terms);
          }
        } else if (key == "mines") {
          std::optional<std::vector<MineTerm>> terms = parseMines(found.first);
          if (!terms) {
            problem(where, "mines has to be like \"iron_ore -> ore_chunk, copper_ore -> copper_chunk\" (a block, an arrow and an item, each block once)");
            ok = false;
          } else {
            model.machine.mines = std::move(*terms);
          }
        } else if (key == "yield" || key == "dig_depth" || key == "dig_radius") {
          std::optional<int> number = parseInt(found.first);
          int const low = key == "dig_radius" ? 0 : 1;
          int const high = key == "yield" ? 1000 : key == "dig_depth" ? 64 : 8;
          if (!number || *number < low || *number > high) {
            problem(where, key + " has to be a whole number from " + std::to_string(low) + " to " + std::to_string(high));
            ok = false;
          } else if (key == "yield") {
            model.machine.yield = static_cast<unsigned>(*number);
          } else {
            (key == "dig_depth" ? model.machine.digDepth : model.machine.digRadius) = *number;
          }
        } else if (key == "recipe") {
          std::size_t const arrow = found.first.find("->");
          std::optional<std::vector<RecipeTerm>> inputs;
          std::optional<std::vector<RecipeTerm>> outputs;
          if (arrow != std::string::npos) {
            inputs = parseTerms(found.first.substr(0, arrow));
            outputs = parseTerms(found.first.substr(arrow + 2));
          }
          if (!inputs || !outputs || outputs->empty()) {
            problem(where, "recipe has to be like \"2 ore_chunk + coal -> 1 ingot\" (the items it takes, an arrow, and the items it makes; nothing before the arrow for a machine that needs nothing)");
            ok = false;
          } else {
            model.machine.recipe.inputs = std::move(*inputs);
            model.machine.recipe.outputs = std::move(*outputs);
          }
        } else if (key == "takes_back" || key == "takes_front" || key == "takes_left" || key == "takes_right" || key == "gives_back" || key == "gives_front" ||
                   key == "gives_left" || key == "gives_right") {
          bool const gives = key.starts_with("gives_");
          std::istringstream words(found.first);
          std::vector<std::string> items;
          std::string word;
          while (words >> word) {
            items.push_back(lower(word));
          }
          if (items.empty()) {
            problem(where, key + (gives ? " has to name the items that output lets out (like gives_left = copper_ingot)" : " has to name the items that input takes (like takes_back = gear)"));
            ok = false;
          } else {
            std::string const side_name = key.substr(6);
            std::size_t const side = side_name == "back" ? 0 : side_name == "front" ? 1 : side_name == "left" ? 2 : 3;
            (gives ? model.machine.gives : model.machine.takes)[side] = std::move(items);
          }
        } else if (key == "in" || key == "out") {
          std::optional<std::vector<Side>> sides = parseSides(found.first);
          if (!sides) {
            problem(where, key + " has to be some of back, front, left and right, each once (the sides of the model that have a port)");
            ok = false;
          } else {
            (key == "in" ? model.machine.inputs : model.machine.outputs) = std::move(*sides);
          }
        } else {
          problem(where, "line " + std::to_string(found.second) + ": there is no setting called \"" + key + "\"");
          ok = false;
        }
      }
    }
    if (model.machine.role == Role::Item) {
      model.placeable = false; // (an item is only ever on a belt)
    }
    if (ok && !lightDetail.empty() && !lit) {
      problem("models.ini:[" + model.id + "]", lightDetail + " needs light (light = 1 0.8 0.5, the color of the light)");
      ok = false;
    }
    if (lit) {
      model.light = light;
    }
    // What the role needs, and what it cannot use (when a line was wrong that was already said: no more about what is missing because of it).
    bool const recipe = !model.machine.recipe.inputs.empty() || !model.machine.recipe.outputs.empty();
    if (!ok) {
      // (nothing more)
    } else if (model.machine.role == Role::Machine && model.machine.recipe.outputs.empty() && model.machine.mines.empty() && model.machine.generates <= 0.0f) {
      problem("models.ini:[" + model.id + "]", "a machine needs a recipe (recipe = 2 ore_chunk -> 1 ingot), something to dig (mines = iron_ore -> ore_chunk), or power to give (generates = 60)");
      ok = false;
    } else if (model.machine.role != Role::Machine && (recipe || !model.machine.mines.empty())) {
      problem("models.ini:[" + model.id + "]", "only a model with role = machine has a recipe or digs");
      ok = false;
    } else if (!model.machine.mines.empty() && recipe) {
      problem("models.ini:[" + model.id + "]", "a machine has a recipe or digs, not both");
      ok = false;
    }
    if (!model.machine.inputs.empty() && model.machine.role != Role::Belt && model.machine.role != Role::Machine && model.machine.role != Role::Chest) {
      problem("models.ini:[" + model.id + "]", "only a belt, a machine or a chest has inputs");
      ok = false;
    }
    if (!model.machine.outputs.empty() && model.machine.role != Role::Belt && model.machine.role != Role::Machine && model.machine.role != Role::Chest) {
      problem("models.ini:[" + model.id + "]", "only a belt, a machine or a chest has outputs");
      ok = false;
    }
    for (std::size_t side = 0; side < model.machine.takes.size(); ++side) {
      if (model.machine.takes[side].empty()) {
        continue;
      }
      std::vector<Side> const inputs = model.machine.inputSides();
      if (std::ranges::find(inputs, static_cast<Side>(side)) == inputs.end()) {
        char const *names[] = {"back", "front", "left", "right"};
        problem("models.ini:[" + model.id + "]", std::string("takes_") + names[side] + ": there is no input on that side");
        ok = false;
      }
    }
    for (std::size_t side = 0; side < model.machine.gives.size(); ++side) {
      if (model.machine.gives[side].empty()) {
        continue;
      }
      std::vector<Side> const outputs = model.machine.outputSides();
      if (std::ranges::find(outputs, static_cast<Side>(side)) == outputs.end()) {
        char const *names[] = {"back", "front", "left", "right"};
        problem("models.ini:[" + model.id + "]", std::string("gives_") + names[side] + ": there is no output on that side");
        ok = false;
      }
    }
    if (model.machine.role != Role::Machine && (model.machine.power > 0.0f || model.machine.generates > 0.0f)) {
      problem("models.ini:[" + model.id + "]", "only a model with role = machine draws or gives power");
      ok = false;
    }
    if (model.machine.generates > 0.0f && (model.machine.power > 0.0f || model.machine.fuel.empty())) {
      problem("models.ini:[" + model.id + "]", "a generator burns fuel (fuel = coal_chunk) and does not draw power");
      ok = false;
    }
    if (model.machine.reach > 0.0f && !model.machine.takesPartInPower()) {
      problem("models.ini:[" + model.id + "]", "reach is for a pole, a generator or a machine that draws power");
      ok = false;
    }
    if (!model.machine.animations.empty() && model.machine.role != Role::Machine) {
      problem("models.ini:[" + model.id + "]", "only a model with role = machine has parts that move while it works");
      ok = false;
    }
    if (!model.machine.emitters.empty() && model.machine.role != Role::Machine) {
      problem("models.ini:[" + model.id + "]", "only a model with role = machine lets smoke, steam or sparks out while it works");
      ok = false;
    }
    if (!model.machine.fuel.empty() && model.machine.role != Role::Machine) {
      problem("models.ini:[" + model.id + "]", "only a model with role = machine burns fuel");
      ok = false;
    }
    if (model.machine.role == Role::Item && !model.machine.cost.empty()) {
      problem("models.ini:[" + model.id + "]", "an item is not placed: it has no cost");
      ok = false;
    }
    if (!ok) {
      continue;
    }
    try {
      model.data = loadGltf(modelFile);
    } catch (std::exception const &failure) {
      problem("models", failure.what());
      continue;
    }
    content.models.push_back(std::move(model));
  }
  // The parts that move have to be models that are there (the others are left out, with a line).
  for (ContentModel &model : content.models) {
    std::erase_if(model.machine.animations, [&](PartAnimation const &part) {
      bool const missing = part.model == model.id || !modelIds.contains(part.model);
      if (missing) {
        problem("models.ini:[" + model.id + "]", "animate: there is no other model file called " + part.model);
      }
      return missing;
    });
  }
  for (Section const &section : modelSections) {
    if (!section.name.empty() && !modelIds.contains(lower(section.name))) {
      problem("models.ini:[" + section.name + "]", "there is no model file called " + section.name + ".glb (or .gltf) in the models folder");
    }
  }

  // The objectives: a section each, in the order of the file (see Objectives). The items are checked against the models once they are all known.
  std::set<std::string> goalIds;
  for (Section const &section : readSections(directory / "goals.ini", "goals.ini", content.problems)) {
    if (section.name.empty()) {
      continue;
    }
    std::string const where = "goals.ini:[" + section.name + "]";
    ContentGoal goal;
    goal.id = lower(section.name);
    goal.title = section.name;
    bool ok = goalIds.insert(goal.id).second;
    if (!ok) {
      problem(where, "there is another objective with this name");
    }
    for (auto const &[key, found] : section.values) {
      if (key == "title") {
        goal.title = found.first;
      } else if (key == "text") {
        goal.text = found.first;
      } else if (key == "deliver" || key == "reward") {
        std::optional<std::vector<RecipeTerm>> terms = parseTerms(found.first);
        if (!terms || terms->empty()) {
          problem(where, key + " has to be like \"10 ingot + 5 gear\" (items and how many, a count before a name when it is not 1)");
          ok = false;
        } else {
          (key == "deliver" ? goal.deliver : goal.reward) = std::move(*terms);
        }
      } else {
        problem(where, "unknown key '" + key + "' (title, text, deliver and reward are the ones there are)");
      }
    }
    if (goal.deliver.empty()) {
      problem(where, "an objective has to ask for something (deliver = 10 ingot)");
      ok = false;
    }
    // The items have to be models that are items.
    auto isItem = [&](std::string const &id) {
      return std::ranges::any_of(content.models, [&](ContentModel const &model) { return model.id == id && model.machine.role == Role::Item; });
    };
    for (std::vector<RecipeTerm> const *terms : {&goal.deliver, &goal.reward}) {
      for (RecipeTerm const &term : *terms) {
        if (!isItem(term.item)) {
          problem(where, "'" + term.item + "' is not an item (a model with role = item)");
          ok = false;
        }
      }
    }
    if (ok) {
      content.goals.push_back(std::move(goal));
    }
  }
  return content;
}

void addContentTypes(std::vector<BlockType> &types, Content const &content) {
  for (ContentBlock const &block : content.blocks) {
    if (types.size() <= block.id) {
      types.resize(std::size_t{block.id} + 1);
    }
    types[block.id] = block.type;
  }
}
