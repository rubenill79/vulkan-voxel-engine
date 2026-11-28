#include "Stars/CatalogueFile.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <numbers>
#include <optional>

#include "Logging/Log.hpp"
#include "Serialization/Binary.hpp"

namespace stars {

static_assert(std::endian::native == std::endian::little, "the cooked catalogue is little-endian and is read and written by copying bytes");

namespace {

logging::Channel const starChannel{"assets.stars"};

constexpr float magnitudeSteps = 2000.0f;
constexpr float colourSteps = 10000.0f;
constexpr std::size_t maxLineBytes = 4096;
constexpr std::size_t maxFileBytes = std::size_t{64} << 20;
constexpr double defaultColourIndex = 0.65;

void putFloat(std::uint8_t *at, float value) { std::memcpy(at, &value, sizeof value); }
float getFloat(std::uint8_t const *at) {
  float value = 0.0f;
  std::memcpy(&value, at, sizeof value);
  return value;
}
void putShort(std::uint8_t *at, std::uint16_t value) { std::memcpy(at, &value, sizeof value); }
std::uint16_t getShort(std::uint8_t const *at) {
  std::uint16_t value = 0;
  std::memcpy(&value, at, sizeof value);
  return value;
}

} // namespace

std::uint16_t packMagnitude(float magnitude) noexcept {
  float const clamped = std::clamp(magnitude, minMagnitude, maxMagnitude);
  return static_cast<std::uint16_t>(std::lround((clamped - minMagnitude) * magnitudeSteps));
}

float unpackMagnitude(std::uint16_t packed) noexcept { return static_cast<float>(packed) / magnitudeSteps + minMagnitude; }

std::uint16_t packColourIndex(float colourIndex) noexcept {
  float const clamped = std::clamp(colourIndex, minColourIndex, maxColourIndex);
  return static_cast<std::uint16_t>(std::lround((clamped - minColourIndex) * colourSteps));
}

float unpackColourIndex(std::uint16_t packed) noexcept { return static_cast<float>(packed) / colourSteps + minColourIndex; }

std::expected<std::vector<std::uint8_t>, std::string> encodeCatalogue(Catalogue catalogue) {
  if (catalogue.stars.size() > maxStars) {
    return std::unexpected(std::format("a catalogue of {} stars is more than the {} the cooked form holds", catalogue.stars.size(), maxStars));
  }
  for (std::size_t i = 0; i < catalogue.stars.size(); ++i) {
    Star const &star = catalogue.stars[i];
    if (!std::isfinite(star.direction.x) || !std::isfinite(star.direction.y) || !std::isfinite(star.direction.z)) {
      return std::unexpected(std::format("star {} has a direction that is not finite", i));
    }
    if (!(star.magnitude >= minMagnitude && star.magnitude <= maxMagnitude)) {
      return std::unexpected(std::format("star {} has a magnitude of {}, not from {} to {}", i, star.magnitude, minMagnitude, maxMagnitude));
    }
    if (!(star.colourIndex >= minColourIndex && star.colourIndex <= maxColourIndex)) {
      return std::unexpected(std::format("star {} has a colour index of {}, not from {} to {}", i, star.colourIndex, minColourIndex, maxColourIndex));
    }
  }
  sortCatalogue(catalogue);
  CookedCatalogue cooked;
  cooked.count = static_cast<std::uint32_t>(catalogue.stars.size());
  cooked.stars.resize(catalogue.stars.size() * bytesPerStar);
  for (std::size_t i = 0; i < catalogue.stars.size(); ++i) {
    Star const &star = catalogue.stars[i];
    std::uint8_t *const at = cooked.stars.data() + i * bytesPerStar;
    putFloat(at, star.direction.x);
    putFloat(at + 4, star.direction.y);
    putFloat(at + 8, star.direction.z);
    putShort(at + 12, packMagnitude(star.magnitude));
    putShort(at + 14, packColourIndex(star.colourIndex));
  }
  std::expected<std::vector<std::uint8_t>, serialization::Issue> encoded = serialization::toBinary(cooked);
  if (!encoded) {
    return std::unexpected(serialization::formatBinary(encoded.error(), "catalogue"));
  }
  return std::move(*encoded);
}

std::expected<Catalogue, std::string> decodeCatalogue(std::span<std::uint8_t const> bytes, std::string_view path) {
  CookedCatalogue cooked;
  std::expected<serialization::ReadReport, serialization::Issue> const loaded = serialization::loadBinary(bytes, cooked, serialization::BinaryLimits::trusted());
  if (!loaded) {
    return std::unexpected(serialization::formatBinary(loaded.error(), path));
  }
  if (cooked.count > maxStars) {
    return std::unexpected(std::format("{}: a catalogue of {} stars is more than the {} the cooked form holds", path, cooked.count, maxStars));
  }
  if (cooked.stars.size() != static_cast<std::size_t>(cooked.count) * bytesPerStar) {
    return std::unexpected(std::format("{}: the catalogue says {} stars but holds {} bytes, which is {} stars of {} bytes", path, cooked.count, cooked.stars.size(),
                                       static_cast<double>(cooked.stars.size()) / static_cast<double>(bytesPerStar), bytesPerStar));
  }
  Catalogue catalogue;
  catalogue.stars.resize(cooked.count);
  std::uint16_t previous = 0;
  for (std::uint32_t i = 0; i < cooked.count; ++i) {
    std::uint8_t const *const at = cooked.stars.data() + static_cast<std::size_t>(i) * bytesPerStar;
    Star &star = catalogue.stars[i];
    star.direction = glm::vec3(getFloat(at), getFloat(at + 4), getFloat(at + 8));
    float const length2 = star.direction.x * star.direction.x + star.direction.y * star.direction.y + star.direction.z * star.direction.z;
    if (!(std::abs(length2 - 1.0f) <= 2.0e-4f)) {
      return std::unexpected(std::format("{}: star {} has a direction of length {}, not a unit vector", path, i, std::sqrt(length2)));
    }
    std::uint16_t const magnitude = getShort(at + 12);
    if (magnitude < previous) {
      return std::unexpected(std::format("{}: star {} is brighter than the star before it: the catalogue is not in order", path, i));
    }
    previous = magnitude;
    star.magnitude = unpackMagnitude(magnitude);
    star.colourIndex = unpackColourIndex(getShort(at + 14));
  }
  return catalogue;
}

assets::Decoder<Catalogue> catalogueDecoder() {
  return [](std::span<std::byte const> cooked, std::string_view path) -> std::expected<Catalogue, std::string> {
    return decodeCatalogue({reinterpret_cast<std::uint8_t const *>(cooked.data()), cooked.size()}, path);
  };
}

// ---- The CSV ----

namespace {

/** The fields of one line, with quotes taken off (a doubled quote inside a quoted field is one). */
std::vector<std::string_view> splitFields(std::string_view line, std::vector<std::string> &storage) {
  std::vector<std::string_view> fields;
  storage.clear();
  storage.reserve(64);
  std::size_t at = 0;
  // Quoted fields are copied into `storage` (their quotes unescaped); the others are views into the line.
  struct Piece {
    bool quoted;
    std::size_t begin;
    std::size_t length;
  };
  std::vector<Piece> pieces;
  while (true) {
    if (at < line.size() && line[at] == '"') {
      std::string field;
      ++at;
      while (at < line.size()) {
        if (line[at] == '"') {
          if (at + 1 < line.size() && line[at + 1] == '"') {
            field.push_back('"');
            at += 2;
            continue;
          }
          ++at;
          break;
        }
        field.push_back(line[at]);
        ++at;
      }
      storage.push_back(std::move(field));
      pieces.push_back({true, storage.size() - 1, 0});
      // Anything between the closing quote and the comma is ignored.
      while (at < line.size() && line[at] != ',') {
        ++at;
      }
    } else {
      std::size_t const begin = at;
      while (at < line.size() && line[at] != ',') {
        ++at;
      }
      pieces.push_back({false, begin, at - begin});
    }
    if (at >= line.size()) {
      break;
    }
    ++at; // the comma
  }
  for (Piece const &piece : pieces) {
    fields.push_back(piece.quoted ? std::string_view(storage[piece.begin]) : line.substr(piece.begin, piece.length));
  }
  return fields;
}

std::string_view trim(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
    text.remove_prefix(1);
  }
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
    text.remove_suffix(1);
  }
  return text;
}

std::string lower(std::string_view text) {
  std::string out(text);
  for (char &c : out) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return out;
}

/** A number from the whole of `text`: empty, trailing characters and a value that is not finite are all "no". */
std::optional<double> parseNumber(std::string_view text) {
  text = trim(text);
  if (text.empty()) {
    return std::nullopt;
  }
  double value = 0.0;
  auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size() || !std::isfinite(value)) {
    return std::nullopt;
  }
  return value;
}

} // namespace

std::expected<CsvResult, std::string> parseCsvCatalogue(std::string_view text, std::string_view path) {
  if (text.size() > maxFileBytes) {
    return std::unexpected(std::format("{}: the file is {} bytes, more than the {} a catalogue may be", path, text.size(), maxFileBytes));
  }
  if (text.starts_with("\xEF\xBB\xBF")) {
    text.remove_prefix(3);
  }
  CsvResult result;
  std::vector<std::string> storage;

  std::size_t line = 0;
  std::size_t at = 0;
  std::optional<std::size_t> columnRa;
  std::optional<std::size_t> columnRaRadians;
  std::optional<std::size_t> columnDec;
  std::optional<std::size_t> columnDecRadians;
  std::optional<std::size_t> columnMag;
  std::optional<std::size_t> columnColour;
  std::optional<std::size_t> columnBv;
  std::optional<std::size_t> columnDistance;
  std::size_t used = 0;
  bool haveHeader = false;

  while (at < text.size()) {
    std::size_t end = text.find('\n', at);
    if (end == std::string_view::npos) {
      end = text.size();
    }
    std::string_view row = text.substr(at, end - at);
    at = end + 1;
    ++line;
    if (row.size() > maxLineBytes) {
      return std::unexpected(std::format("{}:{}: the line is {} bytes, more than the {} a line of a catalogue may be", path, line, row.size(), maxLineBytes));
    }
    // A carriage return before the line end is whitespace to `trim` and to every field's parse, so a CRLF file needs no case of its own.
    if (trim(row).empty()) {
      continue;
    }
    std::vector<std::string_view> const fields = splitFields(row, storage);
    if (!haveHeader) {
      haveHeader = true;
      std::vector<std::pair<std::string, std::size_t>> seen;
      for (std::size_t i = 0; i < fields.size(); ++i) {
        std::string const name = lower(trim(fields[i]));
        if (name.empty()) {
          continue;
        }
        for (auto const &[other, index] : seen) {
          if (other == name) {
            return std::unexpected(std::format("{}:{}: the column \"{}\" is named twice (fields {} and {})", path, line, name, index + 1, i + 1));
          }
        }
        seen.emplace_back(name, i);
        if (name == "ra") {
          columnRa = i;
        } else if (name == "rarad") {
          columnRaRadians = i;
        } else if (name == "dec") {
          columnDec = i;
        } else if (name == "decrad") {
          columnDecRadians = i;
        } else if (name == "mag") {
          columnMag = i;
        } else if (name == "ci") {
          columnColour = i;
        } else if (name == "bv") {
          columnBv = i;
        } else if (name == "dist") {
          columnDistance = i;
        }
      }
      if (!columnRa && !columnRaRadians) {
        return std::unexpected(std::format("{}:{}: the header has no \"ra\" (hours) or \"rarad\" (radians) column", path, line));
      }
      if (!columnDec && !columnDecRadians) {
        return std::unexpected(std::format("{}:{}: the header has no \"dec\" (degrees) or \"decrad\" (radians) column", path, line));
      }
      if (!columnMag) {
        return std::unexpected(std::format("{}:{}: the header has no \"mag\" column", path, line));
      }
      std::size_t const colourColumn = columnColour ? *columnColour : (columnBv ? *columnBv : 0);
      for (std::optional<std::size_t> const column : {columnRa, columnRaRadians, columnDec, columnDecRadians, columnMag, columnDistance}) {
        if (column) {
          used = std::max(used, *column + 1);
        }
      }
      if (columnColour || columnBv) {
        used = std::max(used, colourColumn + 1);
      }
      continue;
    }

    if (fields.size() < used) {
      return std::unexpected(std::format("{}:{}: the row has {} fields, and the header's columns need {}", path, line, fields.size(), used));
    }
    // Position.
    std::optional<double> rightAscension;
    bool inRadians = false;
    if (columnRaRadians) {
      rightAscension = parseNumber(fields[*columnRaRadians]);
      inRadians = true;
    } else {
      rightAscension = parseNumber(fields[*columnRa]);
    }
    std::optional<double> declination = columnDecRadians ? parseNumber(fields[*columnDecRadians]) : parseNumber(fields[*columnDec]);
    bool const decInRadians = columnDecRadians.has_value();
    if (!rightAscension || !declination) {
      ++result.skippedPosition;
      continue;
    }
    double const raLimit = inRadians ? 2.0 * std::numbers::pi : 24.0;
    double const decLimit = decInRadians ? 0.5 * std::numbers::pi : 90.0;
    if (!(*rightAscension >= 0.0 && *rightAscension <= raLimit) || !(std::abs(*declination) <= decLimit)) {
      ++result.skippedPosition;
      continue;
    }
    // A distance of zero or less is the Sun's row (HYG has it first, with a magnitude of -26.7): it is left out for that, not for its magnitude.
    if (columnDistance) {
      std::optional<double> const distance = parseNumber(fields[*columnDistance]);
      if (distance && !(*distance > 0.0)) {
        ++result.skippedDistance;
        continue;
      }
    }
    // Magnitude.
    std::optional<double> const magnitude = parseNumber(fields[*columnMag]);
    if (!magnitude || !(*magnitude >= minMagnitude && *magnitude <= maxMagnitude)) {
      ++result.skippedMagnitude;
      continue;
    }
    // Colour: missing is the sun's.
    double colour = defaultColourIndex;
    bool defaulted = true;
    if (columnColour || columnBv) {
      std::optional<double> const value = parseNumber(fields[columnColour ? *columnColour : *columnBv]);
      if (value && *value >= minColourIndex && *value <= maxColourIndex) {
        colour = *value;
        defaulted = false;
      }
    }
    if (result.catalogue.stars.size() >= maxStars) {
      return std::unexpected(std::format("{}:{}: the catalogue has more than the {} stars the cooked form holds", path, line, maxStars));
    }
    Star star;
    star.direction = inRadians ? directionOfRadians(*rightAscension, decInRadians ? *declination : *declination * (std::numbers::pi / 180.0))
                               : directionOfEquatorial(*rightAscension, decInRadians ? *declination * (180.0 / std::numbers::pi) : *declination);
    star.magnitude = static_cast<float>(*magnitude);
    star.colourIndex = static_cast<float>(colour);
    result.catalogue.stars.push_back(star);
    ++result.rows;
    if (defaulted) {
      ++result.defaultedColour;
    }
  }
  if (!haveHeader) {
    return std::unexpected(std::format("{}: the file is empty: a catalogue's first line names its columns", path));
  }
  sortCatalogue(result.catalogue);
  return result;
}

std::expected<assets::Bytes, std::string> StarCsvImporter::import(assets::ImportContext &context) const {
  std::string_view const text(reinterpret_cast<char const *>(context.source().data()), context.source().size());
  std::expected<CsvResult, std::string> parsed = parseCsvCatalogue(text, context.path());
  if (!parsed) {
    return std::unexpected(std::move(parsed.error()));
  }
  std::uint32_t const skipped = parsed->skippedPosition + parsed->skippedMagnitude + parsed->skippedDistance;
  if (skipped != 0 || parsed->defaultedColour != 0) {
    logging::warning(starChannel, "{}: {} stars kept; left out {} with no usable position, {} with no usable magnitude and {} with no distance; {} had no colour index and took the sun's",
                     context.path(), parsed->rows, parsed->skippedPosition, parsed->skippedMagnitude, parsed->skippedDistance, parsed->defaultedColour);
  }
  std::expected<std::vector<std::uint8_t>, std::string> encoded = encodeCatalogue(std::move(parsed->catalogue));
  if (!encoded) {
    return std::unexpected(std::format("{}: {}", context.path(), encoded.error()));
  }
  assets::Bytes result(&context.memory());
  result.resize(encoded->size());
  std::memcpy(result.data(), encoded->data(), encoded->size());
  return result;
}

} // namespace stars
