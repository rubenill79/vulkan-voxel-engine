#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/AssetResources.hpp"
#include "Assets/Importer.hpp"
#include "Serialization/Type.hpp"
#include "Stars/Catalogue.hpp"

/**
 * @file
 * A catalogue as an asset (Docs/adr/021-stars-and-the-night-sky.md, section A): the cooked form, the importer of a CSV in the shape of the HYG database and the decoder that turns the
 * cooked bytes into a `Catalogue`.
 *
 * **The cooked form** is a described struct in the engine's binary format: a count and one blob of **16 bytes a star**, little-endian: the direction as three `float`s, the magnitude as
 * `(m + 8) * 2000` and the colour index as `(bv + 2) * 10000`, each in 16 bits. The stars are in the catalogue's order.
 */
namespace stars {

/** @brief The cooked form, as it is written with the binary format. */
struct CookedCatalogue {
  std::uint32_t count = 0;
  /** `count` times 16 bytes: x, y, z as `float`, the magnitude and the colour index as `uint16`. */
  std::vector<std::uint8_t> stars;
};
ENGINE_TYPE(CookedCatalogue, "stars.Catalogue", 1, ENGINE_FIELD(count), ENGINE_FIELD(stars))

inline constexpr std::size_t bytesPerStar = 16;

/** @brief The cooked magnitude and colour index of a value (rounded to the nearest step, clamped to the range), and back. */
std::uint16_t packMagnitude(float magnitude) noexcept;
float unpackMagnitude(std::uint16_t packed) noexcept;
std::uint16_t packColourIndex(float colourIndex) noexcept;
float unpackColourIndex(std::uint16_t packed) noexcept;

/**
 * @brief The cooked bytes of a catalogue (the binary format): the stars are sorted first, so the same stars in any order give the same bytes. A star whose direction is not finite, whose
 * magnitude is outside `minMagnitude` to `maxMagnitude` or whose colour index is outside its range is refused with its place in the catalogue; so is a catalogue over `maxStars`.
 */
std::expected<std::vector<std::uint8_t>, std::string> encodeCatalogue(Catalogue catalogue);

/**
 * @brief The catalogue in cooked bytes. Every size is checked against the others before anything is allocated, and a direction that is not a unit vector within 1e-4, a count over
 * `maxStars` and stars that are not in the order of the format (the magnitude's steps never fall) are refused with a sentence that names `path`.
 */
std::expected<Catalogue, std::string> decodeCatalogue(std::span<std::uint8_t const> bytes, std::string_view path);

/** @brief The decoder that goes with `StarCsvImporter`, for `assets::AssetResources<Catalogue>`. */
assets::Decoder<Catalogue> catalogueDecoder();

/** @brief What reading a CSV found. */
struct CsvResult {
  Catalogue catalogue;
  /** Rows that were read and kept, and the rows left out for each reason (a row may have more than one, and is counted for the first). */
  std::uint32_t rows = 0;
  std::uint32_t skippedPosition = 0;
  std::uint32_t skippedMagnitude = 0;
  std::uint32_t skippedDistance = 0;
  /** Stars whose colour index was missing and was taken as the sun's, 0.65. */
  std::uint32_t defaultedColour = 0;
};

/**
 * @brief Read a catalogue from a CSV whose first line names its columns, in the shape of the HYG database, whatever other columns it has and in whatever order.
 *
 * The position is `rarad` (radians) or else `ra` (hours), and `decrad` or else `dec` (degrees); the magnitude is `mag`; the colour index is `ci` or else `bv` (empty is taken as 0.65); a
 * `dist` column, when there is one, leaves out the row with a distance of 0 or under (HYG's first row is the Sun). A row whose position or magnitude is missing, not a number or out of
 * range, or whose magnitude is outside the cooked form's, is left out and counted. A refusal is a sentence with the line and the column: a file with no header, a missing required
 * column, a header with a column named twice, a line over 4,096 bytes, a row with fewer fields than the header's last used column, or more rows than `maxStars`. Fields may be in double
 * quotes; both line ends and a byte order mark are read. The catalogue is sorted.
 */
std::expected<CsvResult, std::string> parseCsvCatalogue(std::string_view text, std::string_view path);

/** @brief The importer of `.stars.csv`: `parseCsvCatalogue`, then `encodeCatalogue`. The skipped rows are counted on the log, once, as a warning. */
class StarCsvImporter final : public assets::Importer {
public:
  std::string_view name() const noexcept override { return "stars.csv"; }
  std::uint32_t version() const noexcept override { return 1; }
  std::vector<std::string> suffixes() const override { return {".stars.csv"}; }
  std::expected<assets::Bytes, std::string> import(assets::ImportContext &context) const override;
};

} // namespace stars
