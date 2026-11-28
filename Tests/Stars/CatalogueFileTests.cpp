#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <memory>
#include <memory_resource>
#include <span>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>

#include "Assets/AssetDatabase.hpp"
#include "Assets/AssetResources.hpp"
#include "Assets/Importer.hpp"
#include "Logging/Log.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Resources/ResourceCache.hpp"
#include "Serialization/Binary.hpp"
#include "Stars/CatalogueFile.hpp"
#include "Stars/Procedural.hpp"
#include "Support/AssetFixtures.hpp"
#include "Support/MemoryFiles.hpp"

// The catalogue as an asset (Docs/adr/021-stars-and-the-night-sky.md, section A): the cooked form and its refusals, the CSV in the shape of the HYG database, the importer, and the whole
// chain from an edit of the file to a reloaded catalogue.

namespace {

using stars::Catalogue;
using stars::Star;
using support::contains;

std::pmr::memory_resource &heap() { return *std::pmr::get_default_resource(); }

Star star(float magnitude, float colour, glm::vec3 direction) { return Star{direction, magnitude, colour}; }

Catalogue smallCatalogue() {
  Catalogue catalogue;
  catalogue.stars = {star(2.5f, 0.3f, glm::normalize(glm::vec3(1, 2, 3))), star(-1.46f, 0.009f, glm::normalize(glm::vec3(-1, 0.5f, 0.2f))), star(6.0f, 1.8f, {0, 0, 1}),
                     star(0.03f, 0.0f, {0, 1, 0}), star(11.25f, -0.2f, glm::normalize(glm::vec3(0.1f, -1, 0.4f)))};
  return catalogue;
}

std::span<std::uint8_t const> asSpan(std::vector<std::uint8_t> const &bytes) { return {bytes.data(), bytes.size()}; }

/** Cooked bytes made by hand from a `CookedCatalogue`, so that a test can make what the encoder never would. */
std::vector<std::uint8_t> cook(stars::CookedCatalogue const &cooked) {
  auto const bytes = serialization::toBinary(cooked);
  REQUIRE(bytes.has_value());
  return *bytes;
}

void put(std::vector<std::uint8_t> &stars, std::size_t index, glm::vec3 direction, std::uint16_t magnitude, std::uint16_t colour) {
  if (stars.size() < (index + 1) * stars::bytesPerStar) {
    stars.resize((index + 1) * stars::bytesPerStar);
  }
  std::uint8_t *at = stars.data() + index * stars::bytesPerStar;
  std::memcpy(at, &direction.x, 4);
  std::memcpy(at + 4, &direction.y, 4);
  std::memcpy(at + 8, &direction.z, 4);
  std::memcpy(at + 12, &magnitude, 2);
  std::memcpy(at + 14, &colour, 2);
}

// The first rows of the HYG database's shape, in its column order, with a few made-up rows to be left out.
constexpr char const *hyg =
    "id,hip,hd,hr,gl,bf,proper,ra,dec,dist,pmra,pmdec,rv,mag,absmag,spect,ci,x,y,z\n"
    "0,,,,,,Sol,0.000000,0.000000,0.0000,0,0,0,-26.7,4.85,G2V,0.656,0,0,0\n"
    "1,32349,48915,2491,Gl 244A,9Alp CMa,Sirius,6.752481,-16.716116,2.6371,-546.01,-1223.07,-5.5,-1.44,1.454,A1Vm,0.009,-0.50,2.47,-0.76\n"
    "2,11767,8890,424,,1Alp UMi,Polaris,2.529731,89.264109,132.6260,44.22,-11.74,-17,1.98,-3.6,F7:Ib-IIv SB,0.636,0.1,0.1,132.6\n"
    "3,27989,39801,2061,Gl 224,58Alp Ori,Betelgeuse,5.919529,7.407063,152.6717,27.33,10.86,21,0.45,-5.14,M2Ib,1.85,0.2,0.3,0.4\n"
    "4,1,2,3,,,,12.0,10.0,50.0,0,0,0,9.5,1,K0,,1,1,1\n"
    "5,1,2,3,,,,,,50.0,0,0,0,5.5,1,K0,0.5,1,1,1\n"
    "6,1,2,3,,,,13.5,-10.0,50.0,0,0,0,notanumber,1,K0,0.5,1,1,1\n"
    "7,1,2,3,,,,25.0,10.0,50.0,0,0,0,5.0,1,K0,0.5,1,1,1\n";

} // namespace

TEST_CASE("catalogue_a_cooked_magnitude_and_colour_round_trip_within_their_steps_and_clamp_at_the_ends") {
  for (float m = stars::minMagnitude; m <= stars::maxMagnitude; m += 0.37f) {
    CHECK(std::abs(stars::unpackMagnitude(stars::packMagnitude(m)) - m) <= 0.5f / 2000.0f + 1.0e-6f);
  }
  for (float c = stars::minColourIndex; c <= stars::maxColourIndex; c += 0.0731f) {
    CHECK(std::abs(stars::unpackColourIndex(stars::packColourIndex(c)) - c) <= 0.5f / 10000.0f + 1.0e-6f);
  }
  CHECK(stars::packMagnitude(stars::minMagnitude) == 0);
  CHECK(stars::packMagnitude(-100.0f) == 0);
  CHECK(stars::packMagnitude(100.0f) == stars::packMagnitude(stars::maxMagnitude));
  CHECK(stars::packMagnitude(0.0f) == 16000);
  CHECK(stars::packMagnitude(-1.0f) == 14000);
  CHECK(stars::packColourIndex(stars::minColourIndex) == 0);
  CHECK(stars::packColourIndex(9.0f) == stars::packColourIndex(stars::maxColourIndex));
  CHECK(stars::packColourIndex(0.0f) == 20000);
  CHECK(stars::packColourIndex(0.65f) == 26500);
  // The largest values still fit in 16 bits.
  CHECK(stars::packMagnitude(stars::maxMagnitude) == 64000);
  CHECK(stars::packColourIndex(stars::maxColourIndex) == 65000);
}

TEST_CASE("catalogue_a_catalogue_is_written_and_read_back_in_order_with_its_values_within_a_step") {
  Catalogue const original = smallCatalogue();
  auto const bytes = stars::encodeCatalogue(original);
  REQUIRE(bytes.has_value());
  auto const decoded = stars::decodeCatalogue(asSpan(*bytes), "sky.stars.csv");
  REQUIRE(decoded.has_value());
  REQUIRE(decoded->stars.size() == original.stars.size());
  Catalogue sorted = original;
  stars::sortCatalogue(sorted);
  CHECK(stars::isSorted(*decoded));
  for (std::size_t i = 0; i < sorted.stars.size(); ++i) {
    CHECK(decoded->stars[i].direction == sorted.stars[i].direction);
    CHECK(std::abs(decoded->stars[i].magnitude - sorted.stars[i].magnitude) <= 0.5f / 2000.0f + 1.0e-6f);
    CHECK(std::abs(decoded->stars[i].colourIndex - sorted.stars[i].colourIndex) <= 0.5f / 10000.0f + 1.0e-6f);
  }
  // The cooked form is a described struct: a count and 16 bytes a star.
  stars::CookedCatalogue cooked;
  auto const loaded = serialization::loadBinary(asSpan(*bytes), cooked, serialization::BinaryLimits::trusted());
  REQUIRE(loaded.has_value());
  CHECK(cooked.count == 5);
  CHECK(cooked.stars.size() == 5 * stars::bytesPerStar);
  // An empty catalogue is a catalogue.
  auto const empty = stars::encodeCatalogue({});
  REQUIRE(empty.has_value());
  auto const none = stars::decodeCatalogue(asSpan(*empty), "none");
  REQUIRE(none.has_value());
  CHECK(none->stars.empty());
}

TEST_CASE("catalogue_the_same_stars_in_any_order_give_the_same_bytes_and_a_pinned_hash") {
  Catalogue original = smallCatalogue();
  auto const reference = stars::encodeCatalogue(original);
  REQUIRE(reference.has_value());
  std::mt19937 shuffler(77);
  for (int i = 0; i < 6; ++i) {
    std::shuffle(original.stars.begin(), original.stars.end(), shuffler);
    auto const again = stars::encodeCatalogue(original);
    REQUIRE(again.has_value());
    CHECK(*again == *reference);
  }
  math::Hasher64 hasher;
  for (std::uint8_t byte : *reference) {
    hasher.add(byte);
  }
  // A golden of this code's own output: the cooked format of a small catalogue. It changes only when the format does, with a reason.
  CHECK(hasher.digest() == 0xbace2454c8b4ecacull);
}

TEST_CASE("catalogue_the_encoder_refuses_what_the_cooked_form_cannot_hold_and_says_which_star") {
  Catalogue catalogue = smallCatalogue();
  catalogue.stars[2].direction.y = std::numeric_limits<float>::quiet_NaN();
  auto bad = stars::encodeCatalogue(catalogue);
  REQUIRE(!bad.has_value());
  CHECK(contains(bad.error(), "star 2"));
  CHECK(contains(bad.error(), "direction"));

  catalogue = smallCatalogue();
  catalogue.stars[4].magnitude = 30.0f;
  bad = stars::encodeCatalogue(catalogue);
  REQUIRE(!bad.has_value());
  CHECK(contains(bad.error(), "star 4"));
  CHECK(contains(bad.error(), "magnitude"));
  catalogue.stars[4].magnitude = -8.5f;
  CHECK(!stars::encodeCatalogue(catalogue).has_value());
  catalogue.stars[4].magnitude = std::numeric_limits<float>::quiet_NaN();
  CHECK(!stars::encodeCatalogue(catalogue).has_value());
  // The ends of the range are inside it.
  catalogue.stars[4].magnitude = stars::maxMagnitude;
  CHECK(stars::encodeCatalogue(catalogue).has_value());
  catalogue.stars[4].magnitude = stars::minMagnitude;
  CHECK(stars::encodeCatalogue(catalogue).has_value());

  catalogue = smallCatalogue();
  catalogue.stars[1].colourIndex = 5.0f;
  bad = stars::encodeCatalogue(catalogue);
  REQUIRE(!bad.has_value());
  CHECK(contains(bad.error(), "colour index"));
  catalogue.stars[1].colourIndex = -2.5f;
  CHECK(!stars::encodeCatalogue(catalogue).has_value());
  catalogue.stars[1].colourIndex = stars::maxColourIndex;
  CHECK(stars::encodeCatalogue(catalogue).has_value());
  catalogue.stars[1].colourIndex = stars::minColourIndex;
  CHECK(stars::encodeCatalogue(catalogue).has_value());

  // The first star is looked at too, in each of the three ways.
  catalogue = smallCatalogue();
  catalogue.stars[0].direction.x = std::numeric_limits<float>::infinity();
  bad = stars::encodeCatalogue(catalogue);
  REQUIRE(!bad.has_value());
  CHECK(contains(bad.error(), "star 0"));
  catalogue = smallCatalogue();
  catalogue.stars[0].magnitude = 40.0f;
  bad = stars::encodeCatalogue(catalogue);
  REQUIRE(!bad.has_value());
  CHECK(contains(bad.error(), "star 0"));
  catalogue = smallCatalogue();
  catalogue.stars[0].colourIndex = 9.0f;
  bad = stars::encodeCatalogue(catalogue);
  REQUIRE(!bad.has_value());
  CHECK(contains(bad.error(), "star 0"));

  Catalogue huge;
  huge.stars.resize(static_cast<std::size_t>(stars::maxStars) + 1);
  bad = stars::encodeCatalogue(std::move(huge));
  REQUIRE(!bad.has_value());
  CHECK(contains(bad.error(), "more than"));
}

TEST_CASE("catalogue_the_decoder_checks_every_size_and_every_direction_before_it_trusts_the_stars") {
  // A count that does not match the bytes.
  stars::CookedCatalogue cooked;
  cooked.count = 3;
  put(cooked.stars, 0, {0, 0, 1}, 100, 100);
  put(cooked.stars, 1, {0, 0, 1}, 200, 100);
  auto result = stars::decodeCatalogue(asSpan(cook(cooked)), "bad.stars.csv");
  REQUIRE(!result.has_value());
  CHECK(contains(result.error(), "bad.stars.csv"));
  CHECK(contains(result.error(), "3 stars"));
  // What the bytes hold, in stars: 32 bytes of 16 are 2 of them.
  CHECK(contains(result.error(), "which is 2 stars of 16 bytes"));

  // Bytes that are not a whole number of stars.
  cooked.count = 2;
  cooked.stars.push_back(7);
  result = stars::decodeCatalogue(asSpan(cook(cooked)), "x");
  REQUIRE(!result.has_value());
  CHECK(contains(result.error(), "which is 2.0625 stars"));

  // A direction that is not a unit vector, and one that is not a number.
  cooked = {};
  cooked.count = 2;
  put(cooked.stars, 0, {0, 0, 1}, 100, 100);
  put(cooked.stars, 1, {0, 0, 1.01f}, 200, 100);
  result = stars::decodeCatalogue(asSpan(cook(cooked)), "x");
  REQUIRE(!result.has_value());
  CHECK(contains(result.error(), "star 1"));
  CHECK(contains(result.error(), "unit vector"));
  put(cooked.stars, 1, {std::numeric_limits<float>::quiet_NaN(), 0, 1}, 200, 100);
  CHECK(!stars::decodeCatalogue(asSpan(cook(cooked)), "x").has_value());
  // 1.0001 is within the tolerance; 1.002 is not.
  put(cooked.stars, 1, {0, 0, 1.00005f}, 200, 100);
  CHECK(stars::decodeCatalogue(asSpan(cook(cooked)), "x").has_value());
  put(cooked.stars, 1, {0, 0, 1.002f}, 200, 100);
  CHECK(!stars::decodeCatalogue(asSpan(cook(cooked)), "x").has_value());

  // Stars out of order: a brighter one after a fainter.
  cooked = {};
  cooked.count = 2;
  put(cooked.stars, 0, {0, 0, 1}, 300, 100);
  put(cooked.stars, 1, {0, 0, 1}, 299, 100);
  result = stars::decodeCatalogue(asSpan(cook(cooked)), "x");
  REQUIRE(!result.has_value());
  CHECK(contains(result.error(), "star 1"));
  CHECK(contains(result.error(), "order"));
  // Equal magnitudes are in order.
  put(cooked.stars, 1, {0, 0, 1}, 300, 100);
  CHECK(stars::decodeCatalogue(asSpan(cook(cooked)), "x").has_value());

  // The brightest magnitude the format holds is a number like any other: a first star at the bottom of the range is in order.
  cooked = {};
  cooked.count = 2;
  put(cooked.stars, 0, {0, 0, 1}, 0, 100);
  put(cooked.stars, 1, {0, 0, 1}, 0, 100);
  CHECK(stars::decodeCatalogue(asSpan(cook(cooked)), "x").has_value());

  // A count over the most.
  cooked = {};
  cooked.count = stars::maxStars + 1;
  result = stars::decodeCatalogue(asSpan(cook(cooked)), "x");
  REQUIRE(!result.has_value());
  CHECK(contains(result.error(), "more than"));
  cooked.count = 0;
  CHECK(stars::decodeCatalogue(asSpan(cook(cooked)), "x").has_value());
  // Exactly the most is not over it: a count of `maxStars` with no bytes gets past the count's gate and is refused by the size's (a different sentence, so no 4-million-star file is needed).
  cooked.count = stars::maxStars;
  result = stars::decodeCatalogue(asSpan(cook(cooked)), "x");
  REQUIRE(!result.has_value());
  CHECK(contains(result.error(), "holds 0 bytes"));
  CHECK_FALSE(contains(result.error(), "more than"));

  // Bytes that are not the format at all, and the format cut short.
  std::vector<std::uint8_t> const junk{1, 2, 3, 4, 5};
  auto const refused = stars::decodeCatalogue(asSpan(junk), "junk.bin");
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "junk.bin"));
  auto good = stars::encodeCatalogue(smallCatalogue());
  REQUIRE(good.has_value());
  for (std::size_t cut = 0; cut < good->size(); cut += 7) {
    std::vector<std::uint8_t> const shorter(good->begin(), good->begin() + static_cast<std::ptrdiff_t>(cut));
    CHECK(!stars::decodeCatalogue(asSpan(shorter), "short").has_value());
  }
}

TEST_CASE("catalogue_a_flipped_byte_never_gives_an_unsorted_or_non_unit_catalogue") {
  auto const good = stars::encodeCatalogue(stars::generateSky([] {
    stars::ProceduralSky sky;
    sky.count = 40;
    return sky;
  }()));
  REQUIRE(good.has_value());
  math::Stream random(3, 3);
  int accepted = 0;
  for (int trial = 0; trial < 600; ++trial) {
    std::vector<std::uint8_t> damaged = *good;
    std::size_t const at = random.below(static_cast<std::uint64_t>(damaged.size()));
    damaged[at] = static_cast<std::uint8_t>(damaged[at] ^ (1u << random.below(8u)));
    auto const decoded = stars::decodeCatalogue(asSpan(damaged), "flip");
    if (decoded.has_value()) {
      ++accepted;
      CHECK(stars::isSorted(*decoded));
      for (Star const &s : decoded->stars) {
        float const length2 = glm::dot(s.direction, s.direction);
        CHECK(std::abs(length2 - 1.0f) <= 2.0e-4f);
      }
    }
  }
  // Most flips are refused or land in a colour index (which nothing checks); the point is the two checks above.
  CHECK(accepted < 600);
}

// ---- The CSV ----

TEST_CASE("csv_a_hyg_shaped_file_gives_its_stars_in_order_and_counts_what_it_left_out") {
  auto const parsed = stars::parseCsvCatalogue(hyg, "hyg.stars.csv");
  REQUIRE(parsed.has_value());
  // Sirius, Polaris and Betelgeuse, and row 4 (no colour: the sun's); the Sun (distance 0), the row with no position, the one with a magnitude that is no number and the one at 25 hours are out.
  CHECK(parsed->rows == 4);
  CHECK(parsed->skippedDistance == 1);
  CHECK(parsed->skippedPosition == 2);
  CHECK(parsed->skippedMagnitude == 1);
  CHECK(parsed->defaultedColour == 1);
  Catalogue const &catalogue = parsed->catalogue;
  REQUIRE(catalogue.stars.size() == 4);
  CHECK(stars::isSorted(catalogue));
  CHECK(catalogue.stars[0].magnitude == doctest::Approx(-1.44f));
  CHECK(catalogue.stars[0].colourIndex == doctest::Approx(0.009f));
  CHECK(catalogue.stars[0].direction == stars::directionOfEquatorial(6.752481, -16.716116));
  CHECK(catalogue.stars[1].magnitude == doctest::Approx(0.45f));
  CHECK(catalogue.stars[1].colourIndex == doctest::Approx(1.85f));
  CHECK(catalogue.stars[2].magnitude == doctest::Approx(1.98f));
  // Polaris is a quarter of a degree from the pole.
  CHECK(catalogue.stars[2].direction.z > 0.9999f);
  CHECK(catalogue.stars[3].magnitude == doctest::Approx(9.5f));
  CHECK(catalogue.stars[3].colourIndex == doctest::Approx(0.65f));
}

TEST_CASE("csv_columns_in_any_order_radians_quotes_both_line_ends_and_a_byte_order_mark_are_read") {
  std::string const text =
      "\xEF\xBB\xBF"
      "\"name\",\"MAG\",\"RaRad\",\"DecRad\",\"bv\"\r\n"
      "\"Alpha, the first\",1.5,0.0,0.0,0.3\r\n"
      "\"Say \"\"hi\"\"\",3.25,1.5707963267948966,0.0,\"1.1\"\r\n"
      "plain,-0.5,3.141592653589793,0.7853981633974483,\r\n"
      "\r\n";
  auto const parsed = stars::parseCsvCatalogue(text, "odd.stars.csv");
  REQUIRE(parsed.has_value());
  REQUIRE(parsed->catalogue.stars.size() == 3);
  CHECK(parsed->defaultedColour == 1);
  Star const &first = parsed->catalogue.stars[0];
  CHECK(first.magnitude == -0.5f);
  CHECK(first.direction.x == doctest::Approx(-std::sqrt(0.5f)).epsilon(1.0e-6));
  CHECK(first.direction.z == doctest::Approx(std::sqrt(0.5f)).epsilon(1.0e-6));
  CHECK(first.colourIndex == doctest::Approx(0.65f));
  Star const &second = parsed->catalogue.stars[1];
  CHECK(second.magnitude == 1.5f);
  CHECK(second.direction.x == doctest::Approx(1.0f));
  CHECK(second.colourIndex == doctest::Approx(0.3f));
  Star const &third = parsed->catalogue.stars[2];
  CHECK(third.direction.y == doctest::Approx(1.0f));
  CHECK(third.colourIndex == doctest::Approx(1.1f));

  // Hours and degrees through the other columns give the same direction as radians.
  auto const mixed = stars::parseCsvCatalogue("dec,ra,mag\n45,3,1.0\n", "mixed");
  REQUIRE(mixed.has_value());
  CHECK(mixed->catalogue.stars[0].direction == stars::directionOfEquatorial(3.0, 45.0));
  // Radians for right ascension and degrees for declination, and the other way round.
  auto const halfRadians = stars::parseCsvCatalogue("rarad,dec,mag\n0.7853981633974483,45,1.0\n", "half");
  REQUIRE(halfRadians.has_value());
  CHECK(halfRadians->catalogue.stars[0].direction.x == doctest::Approx(0.5f).epsilon(1.0e-6));
  auto const otherHalf = stars::parseCsvCatalogue("ra,decrad,mag\n3,0.7853981633974483,1.0\n", "half");
  REQUIRE(otherHalf.has_value());
  CHECK(otherHalf->catalogue.stars[0].direction.x == doctest::Approx(0.5f).epsilon(1.0e-6));
  CHECK(otherHalf->catalogue.stars[0].direction.z == doctest::Approx(std::sqrt(0.5f)).epsilon(1.0e-6));
}

TEST_CASE("csv_the_ci_column_is_preferred_to_bv_and_a_header_with_no_colour_is_fine") {
  auto const both = stars::parseCsvCatalogue("ra,dec,mag,bv,ci\n1,2,3,0.1,0.9\n", "both");
  REQUIRE(both.has_value());
  CHECK(both->catalogue.stars[0].colourIndex == doctest::Approx(0.9f));
  auto const none = stars::parseCsvCatalogue("ra,dec,mag\n1,2,3\n", "none");
  REQUIRE(none.has_value());
  CHECK(none->catalogue.stars[0].colourIndex == doctest::Approx(0.65f));
  CHECK(none->defaultedColour == 1);
  // A colour that is out of the cooked form's range is the sun's too.
  auto const wild = stars::parseCsvCatalogue("ra,dec,mag,ci\n1,2,3,17\n", "wild");
  REQUIRE(wild.has_value());
  CHECK(wild->catalogue.stars[0].colourIndex == doctest::Approx(0.65f));
  CHECK(wild->defaultedColour == 1);
}

TEST_CASE("csv_the_ends_of_every_range_are_inside_and_the_next_value_is_a_skipped_row") {
  auto const edge = stars::parseCsvCatalogue("ra,dec,mag\n0,-90,-8\n24,90,24\n", "edge");
  REQUIRE(edge.has_value());
  CHECK(edge->rows == 2);
  auto const past = stars::parseCsvCatalogue("ra,dec,mag\n-0.1,0,1\n24.1,0,1\n1,-90.1,1\n1,90.1,1\n1,1,-8.1\n1,1,24.1\n1,1,inf\n1,1,nan\n1,nan,1\n", "past");
  REQUIRE(past.has_value());
  CHECK(past->rows == 0);
  CHECK(past->skippedPosition == 5);
  CHECK(past->skippedMagnitude == 4);
  // Radians: the ranges are 0 to 2 pi and +-pi/2.
  auto const radians = stars::parseCsvCatalogue("rarad,decrad,mag\n6.283185307179586,1.5707963267948966,1\n6.3,0,1\n1,1.6,1\n", "radians");
  REQUIRE(radians.has_value());
  CHECK(radians->rows == 1);
  CHECK(radians->skippedPosition == 2);
  // A number must be the whole of its field.
  auto const trailing = stars::parseCsvCatalogue("ra,dec,mag\n1,2,3x\n1x,2,3\n 1 , 2 , 3 \n", "trailing");
  REQUIRE(trailing.has_value());
  CHECK(trailing->rows == 1);
}

TEST_CASE("csv_a_distance_of_zero_or_less_leaves_a_row_out_and_one_that_is_missing_does_not") {
  auto const parsed = stars::parseCsvCatalogue("ra,dec,mag,dist\n1,1,1,0\n1,2,2,-1\n1,3,3,\n1,4,4,0.1\n1,5,5,abc\n", "dist");
  REQUIRE(parsed.has_value());
  CHECK(parsed->skippedDistance == 2);
  CHECK(parsed->rows == 3);
}

TEST_CASE("csv_every_refusal_is_a_sentence_with_the_file_and_the_line") {
  auto refused = stars::parseCsvCatalogue("", "empty.stars.csv");
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "empty.stars.csv"));
  CHECK(contains(refused.error(), "empty"));
  refused = stars::parseCsvCatalogue("\n\n  \n", "blank");
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "empty"));

  refused = stars::parseCsvCatalogue("ra,dec\n1,2\n", "a.csv");
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "a.csv:1"));
  CHECK(contains(refused.error(), "\"mag\""));
  refused = stars::parseCsvCatalogue("dec,mag\n1,2\n", "a.csv");
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "\"ra\""));
  refused = stars::parseCsvCatalogue("ra,mag\n1,2\n", "a.csv");
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "\"dec\""));
  // The header is the first line that is not blank, so its number is that line's.
  refused = stars::parseCsvCatalogue("\n\nra,mag\n", "a.csv");
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "a.csv:3"));

  refused = stars::parseCsvCatalogue("ra,dec,mag,RA\n", "dup.csv");
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "named twice"));
  CHECK(contains(refused.error(), "fields 1 and 4"));

  refused = stars::parseCsvCatalogue("ra,dec,mag\n1,2,3\n1,2\n", "short.csv");
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "short.csv:3"));
  CHECK(contains(refused.error(), "2 fields"));

  std::string const longLine = "ra,dec,mag\n1,2,3," + std::string(5000, 'x') + "\n";
  refused = stars::parseCsvCatalogue(longLine, "long.csv");
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "long.csv:2"));
  CHECK(contains(refused.error(), "4096"));
  // A line of exactly the most is fine.
  std::string const exact = "ra,dec,mag,note\n1,2,3," + std::string(4096 - std::string("1,2,3,").size(), 'x') + "\n";
  CHECK(stars::parseCsvCatalogue(exact, "exact.csv").has_value());
  std::string const over = "ra,dec,mag,note\n1,2,3," + std::string(4096 - std::string("1,2,3,").size() + 1, 'x') + "\n";
  CHECK(!stars::parseCsvCatalogue(over, "over.csv").has_value());
}

TEST_CASE("csv_a_file_over_the_most_is_refused_before_it_is_read_and_one_of_exactly_the_most_is_not") {
  // 64 MiB of spaces is one line: a file of exactly the most gets past the size's gate and is stopped by the line's (a different sentence), one byte more is stopped by the size's.
  std::string big(std::size_t{64} * 1024 * 1024, ' ');
  auto const atTheMost = stars::parseCsvCatalogue(big, "big.csv");
  REQUIRE(!atTheMost.has_value());
  CHECK(contains(atTheMost.error(), "the line is"));
  CHECK_FALSE(contains(atTheMost.error(), "the file is"));
  big.push_back(' ');
  auto const refused = stars::parseCsvCatalogue(big, "big.csv");
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "big.csv"));
  CHECK(contains(refused.error(), "the file is"));
  CHECK_FALSE(contains(refused.error(), "the line is"));
}

TEST_CASE("csv_a_header_alone_is_an_empty_catalogue_and_a_hostile_file_never_crashes") {
  auto const header = stars::parseCsvCatalogue("ra,dec,mag", "h");
  REQUIRE(header.has_value());
  CHECK(header->catalogue.stars.empty());
  math::Stream random(8, 8);
  std::string const alphabet = "0123456789.-+e,\"\r\n abxyz";
  for (int trial = 0; trial < 300; ++trial) {
    std::string text = "ra,dec,mag,ci\n";
    std::size_t const length = random.below(400u);
    for (std::size_t i = 0; i < length; ++i) {
      text.push_back(alphabet[random.below(static_cast<std::uint64_t>(alphabet.size()))]);
    }
    auto const parsed = stars::parseCsvCatalogue(text, "fuzz");
    if (parsed.has_value()) {
      CHECK(stars::isSorted(parsed->catalogue));
      CHECK(parsed->rows == parsed->catalogue.stars.size());
    }
  }
}

// ---- The importer and the chain ----

TEST_CASE("csv_the_importer_cooks_what_the_parser_reads_and_counts_the_skipped_rows_in_one_warning") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  support::MemoryFiles files;
  assets::ImportContext context(files.files, heap(), "sky/hyg.stars.csv", support::bytesOf(hyg));
  stars::StarCsvImporter const importer;
  CHECK(importer.name() == "stars.csv");
  // The version is part of every cooked key: a change of it is a decision (the cooked bytes of an old catalogue must be made again), so it is pinned.
  CHECK(importer.version() == 1);
  CHECK(stars::CookedCatalogue{}.count == 0);
  CHECK(importer.suffixes() == std::vector<std::string>{".stars.csv"});
  auto const cooked = importer.import(context);
  REQUIRE(cooked.has_value());
  std::vector<std::uint8_t> const bytes(reinterpret_cast<std::uint8_t const *>(cooked->data()), reinterpret_cast<std::uint8_t const *>(cooked->data()) + cooked->size());
  auto const decoded = stars::decodeCatalogue(asSpan(bytes), "sky/hyg.stars.csv");
  REQUIRE(decoded.has_value());
  CHECK(decoded->stars.size() == 4);
  CHECK(support::warningsAbout(sink, "assets.stars", "4 stars kept") == 1);
  CHECK(support::warningsAbout(sink, "assets.stars", "1 had no colour index") == 1);

  // A file with nothing to say gives no warning.
  sink->clear();
  assets::ImportContext clean(files.files, heap(), "sky/clean.stars.csv", support::bytesOf("ra,dec,mag,ci\n1,2,3,0.4\n"));
  CHECK(importer.import(clean).has_value());
  CHECK(support::warningsAbout(sink, "assets.stars", "stars kept") == 0);

  // A refusal names the file.
  assets::ImportContext broken(files.files, heap(), "sky/broken.stars.csv", support::bytesOf("ra,dec\n"));
  auto const refused = importer.import(broken);
  REQUIRE(!refused.has_value());
  CHECK(contains(refused.error(), "sky/broken.stars.csv"));
}

TEST_CASE("csv_the_same_file_cooks_to_the_same_bytes_whatever_the_order_of_its_rows") {
  std::string forward = "ra,dec,mag,ci\n";
  std::string backward = "ra,dec,mag,ci\n";
  std::vector<std::string> rows;
  math::Stream random(12, 4);
  for (int i = 0; i < 50; ++i) {
    rows.push_back(std::format("{:.4f},{:.4f},{:.2f},{:.2f}\n", random.nextDouble() * 24.0, random.nextDouble() * 180.0 - 90.0, random.nextDouble() * 10.0 - 1.0, random.nextDouble() * 2.0));
  }
  for (std::string const &row : rows) {
    forward += row;
  }
  for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
    backward += *it;
  }
  support::MemoryFiles files;
  stars::StarCsvImporter const importer;
  assets::ImportContext a(files.files, heap(), "a.stars.csv", support::bytesOf(forward));
  assets::ImportContext b(files.files, heap(), "b.stars.csv", support::bytesOf(backward));
  auto const first = importer.import(a);
  auto const second = importer.import(b);
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  CHECK(std::equal(first->begin(), first->end(), second->begin(), second->end()));
}

TEST_CASE("csv_an_edit_of_the_file_reloads_the_catalogue_in_place_and_a_broken_edit_keeps_the_last_good_one") {
  support::Setup setup(0);
  auto database = setup.make();
  REQUIRE(database->addImporter(std::make_unique<stars::StarCsvImporter>()));
  assets::AssetResources<Catalogue> catalogues(*database, setup.bus, stars::catalogueDecoder());
  setup.files.set("sky/test.stars.csv", "ra,dec,mag,ci\n1,2,3,0.4\n4,5,-1,0.9\n");
  setup.files.files.rescan();
  database->scan();

  resources::Ref<Catalogue> ref = catalogues.acquire("sky/test.stars.csv");
  REQUIRE(ref.state() == resources::ResourceState::Ready);
  CHECK(ref->stars.size() == 2);
  std::uint64_t const firstVersion = ref.version();

  setup.files.set("sky/test.stars.csv", "ra,dec,mag,ci\n1,2,3,0.4\n4,5,-1,0.9\n6,7,0.5,1.0\n");
  database->apply(setup.files.files.rescan());
  database->waitIdle();
  setup.bus.dispatch();
  CHECK(ref->stars.size() == 3);
  CHECK(ref.version() > firstVersion);

  // A broken edit: the database says so, and the resource keeps the three stars.
  setup.files.set("sky/test.stars.csv", "ra,dec\n1,2\n");
  database->apply(setup.files.files.rescan());
  database->waitIdle();
  setup.bus.dispatch();
  CHECK(ref->stars.size() == 3);
  CHECK(database->info("sky/test.stars.csv")->status == assets::Status::Failed);
}

// ---- What the mutation pass showed the CSV tests did not look at ----

TEST_CASE("csv_a_byte_order_mark_is_three_bytes_and_a_header_that_starts_with_a_column_that_matters_needs_it_gone") {
  // The first column of the header is the one the mark sits on: it is `ra` here, so a mark left on, or one byte too many or too few taken off, loses the column.
  auto const parsed = stars::parseCsvCatalogue("\xEF\xBB\xBF"
                                               "ra,dec,mag\n1,2,3\n",
                                               "bom.csv");
  REQUIRE(parsed.has_value());
  REQUIRE(parsed->catalogue.stars.size() == 1);
  CHECK(parsed->catalogue.stars[0].direction == stars::directionOfEquatorial(1.0, 2.0));
  // Without it the same file is the same; a file that starts with a different three bytes is not a mark.
  auto const plain = stars::parseCsvCatalogue("ra,dec,mag\n1,2,3\n", "plain.csv");
  REQUIRE(plain.has_value());
  CHECK(plain->catalogue.stars == parsed->catalogue.stars);
  CHECK_FALSE(stars::parseCsvCatalogue("\xEF\xBB\xBE"
                                       "ra,dec,mag\n1,2,3\n",
                                       "other.csv")
                  .has_value());
}

TEST_CASE("csv_quoted_fields_keep_their_commas_and_doubled_quotes_and_a_quote_left_open_takes_the_rest_of_the_line") {
  // A quoted first field with a comma and a doubled quote in it: the columns that follow are where they are.
  auto const parsed = stars::parseCsvCatalogue("name,ra,dec,mag\n\"Say \"\"hi, there\"\"\",1,2,3\n\"\"\"\",4,5,6\n", "quotes.csv");
  REQUIRE(parsed.has_value());
  REQUIRE(parsed->catalogue.stars.size() == 2);
  CHECK(parsed->catalogue.stars[0].direction == stars::directionOfEquatorial(1.0, 2.0));
  CHECK(parsed->catalogue.stars[1].direction == stars::directionOfEquatorial(4.0, 5.0));
  CHECK(parsed->catalogue.stars[0].magnitude == 3.0f);
  CHECK(parsed->catalogue.stars[1].magnitude == 6.0f);

  // What a quoted name is, seen through the one place a name is shown: two columns with the same quoted name (a quote in it) are the same name.
  auto const twice = stars::parseCsvCatalogue("\"a\"\"b\",\"a\"\"b\",ra,dec,mag\n", "twice.csv");
  REQUIRE(!twice.has_value());
  CHECK(contains(twice.error(), "the column \"a\"b\" is named twice (fields 1 and 2)"));
  // Two quotes at the very end of a field that is not closed are one quote of the field, and the field is not a number.
  auto const openDoubled = stars::parseCsvCatalogue("ra,dec,mag\n1,2,\"3\"\"\n", "open.csv");
  REQUIRE(openDoubled.has_value());
  CHECK(openDoubled->rows == 0);
  CHECK(openDoubled->skippedMagnitude == 1);
  // A quote left open at the end of a line takes the rest of that line, and not the line end.
  auto const open = stars::parseCsvCatalogue("ra,dec,mag\n1,2,\"3\n", "open.csv");
  REQUIRE(open.has_value());
  CHECK(open->rows == 1);
  CHECK(open->catalogue.stars[0].magnitude == 3.0f);
  // Text between a closing quote and the comma is ignored.
  auto const trailing = stars::parseCsvCatalogue("ra,dec,mag\n1,2,\"3\"junk\n4,5,\"6\" ,\n", "trailing.csv");
  REQUIRE(trailing.has_value());
  CHECK(trailing->rows == 2);
}

TEST_CASE("csv_whitespace_around_a_field_and_a_column_name_in_capitals_are_not_a_difference") {
  // A tab and spaces at the end of a field, a tab at the start, and a carriage return at the end of a line.
  auto const parsed = stars::parseCsvCatalogue("ra,dec,mag\n1,2,3\t\n\t4 , 5 , 6 \t \r\n", "space.csv");
  REQUIRE(parsed.has_value());
  CHECK(parsed->rows == 2);
  // Capitals are lower case in a name, the last letter of the alphabet included: two columns that differ only in capitals are one name.
  auto const zed = stars::parseCsvCatalogue("ZZ,zz,ra,dec,mag\n", "zed.csv");
  REQUIRE(!zed.has_value());
  CHECK(contains(zed.error(), "named twice"));
  auto const aye = stars::parseCsvCatalogue("AA,aa,ra,dec,mag\n", "aye.csv");
  REQUIRE(!aye.has_value());
  CHECK(contains(aye.error(), "named twice"));
  // And a header in capitals is a header.
  auto const shouting = stars::parseCsvCatalogue("RA,DEC,MAG,BV\n1,2,3,0.5\n", "caps.csv");
  REQUIRE(shouting.has_value());
  CHECK(shouting->rows == 1);
  CHECK(shouting->defaultedColour == 0);
}

TEST_CASE("csv_a_row_that_stops_before_the_last_column_the_header_names_is_refused_whichever_column_that_is") {
  struct Header {
    char const *text;
    std::size_t columns;
  };
  // Each header has a column that a row of three fields does not reach; the colour and the distance columns add their place to the count of fields a row needs, and a `bv` beside a `ci` is not a column that is read, so it is not needed.
  for (Header const &header : {Header{"ra,dec,mag,ci", 4}, Header{"ra,dec,mag,bv", 4}, Header{"ra,dec,mag,dist", 4}, Header{"ra,dec,mag,ci,bv", 4}, Header{"ci,ra,dec,mag", 4}, Header{"ra,dec,bv,mag", 4}}) {
    auto const parsed = stars::parseCsvCatalogue(std::string(header.text) + "\n1,2,3\n", "short.csv");
    REQUIRE(!parsed.has_value());
    CHECK(contains(parsed.error(), "short.csv:2"));
    CHECK(contains(parsed.error(), "the row has 3 fields"));
    CHECK(contains(parsed.error(), std::format("need {}", header.columns)));
  }
}

TEST_CASE("csv_the_ends_of_the_colour_range_are_inside_it_and_a_value_past_them_is_the_suns") {
  std::string const text = std::format("ra,dec,mag,ci\n1,1,1,{}\n1,2,2,{}\n1,3,3,{}\n1,4,4,{}\n", stars::minColourIndex, stars::maxColourIndex, std::nextafter(stars::minColourIndex, -10.0f),
                                       std::nextafter(stars::maxColourIndex, 10.0f));
  auto const parsed = stars::parseCsvCatalogue(text, "colour.csv");
  REQUIRE(parsed.has_value());
  REQUIRE(parsed->catalogue.stars.size() == 4);
  CHECK(parsed->defaultedColour == 2);
  // Sorted by magnitude, which is the row's order here.
  CHECK(parsed->catalogue.stars[0].colourIndex == stars::minColourIndex);
  CHECK(parsed->catalogue.stars[1].colourIndex == stars::maxColourIndex);
  CHECK(parsed->catalogue.stars[2].colourIndex == doctest::Approx(0.65f));
  CHECK(parsed->catalogue.stars[3].colourIndex == doctest::Approx(0.65f));
}

TEST_CASE("csv_the_importer_warns_for_a_file_that_only_left_rows_out_and_for_one_that_only_defaulted_colours_and_counts_every_kind") {
  auto const warningsOf = [](std::string const &text, std::string const &needle) {
    auto const sink = std::make_shared<logging::MemorySink>();
    logging::ScopedSink const scoped(sink);
    support::MemoryFiles files;
    assets::ImportContext context(files.files, heap(), "sky/w.stars.csv", support::bytesOf(text));
    stars::StarCsvImporter const importer;
    auto const imported = importer.import(context);
    CHECK(imported.has_value());
    return support::warningsAbout(sink, "assets.stars", needle);
  };
  // A position and a magnitude left out, every colour given: warned, and each kind counted as itself (so no kind is subtracted from another).
  CHECK(warningsOf("ra,dec,mag,ci\n1,2,3,0.5\n99,2,3,0.5\n1,2,nan,0.5\n", "left out 1 with no usable position, 1 with no usable magnitude and 0 with no distance") == 1);
  // A position and a distance left out and no magnitude: the sum is two, and a difference of them would be none.
  CHECK(warningsOf("ra,dec,mag,ci,dist\n1,2,3,0.5,10\n99,2,3,0.5,10\n1,2,3,0.5,0\n", "left out 1 with no usable position, 0 with no usable magnitude and 1 with no distance") == 1);
  // A magnitude and a distance: the same.
  CHECK(warningsOf("ra,dec,mag,ci,dist\n1,2,3,0.5,10\n1,2,nan,0.5,10\n1,2,3,0.5,0\n", "left out 0 with no usable position, 1 with no usable magnitude and 1 with no distance") == 1);
  // Nothing left out and a colour missing: warned, with the count of those.
  CHECK(warningsOf("ra,dec,mag\n1,2,3\n4,5,6\n", "2 had no colour index") == 1);
}
