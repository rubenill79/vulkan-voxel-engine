#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "Edit/Document.hpp"
#include "Gen/Generator.hpp"
#include "Gen/Graph.hpp"
#include "Gen/Preview.hpp"
#include "Gen/Tile.hpp"
#include "Jobs/Budget.hpp"
#include "Jobs/JobSystem.hpp"

/**
 * @file
 * A generator document's tile, kept up to date (Docs/adr/014-generation-graph.md, sections E and the verification list's step 5): the glue between an
 * `edit::Document` of a `GraphFile` and the `TileService`. Once a frame the owner calls `update` with the document and the tile it wants; when the document's
 * revision or the tile has changed it compiles the document and asks for a new tile, and **when the document does not compile (or the tile is not one) it
 * keeps what it had**: no request is made, nothing is cancelled, the last tile goes on being the one that is shown, and `problem()` says what is wrong, in the
 * words of the compiler, for the window to show. Pure: no graphics, so what the editor does with a parameter is tested headless.
 */
namespace gen {

/**
 * @brief What a request makes of a tile once the samples are in, on the job that finished them: it is given the generator the tile was made with (for
 * `shownHeight` and the ramp's range), so the owner need not know which compile a request came from.
 */
using PreviewFinish = std::function<TileProduct(Generator const &generator, TileSamples const &samples, jobs::JobGroup const &group)>;

struct TilePreviewOptions {
  TileServiceOptions service;
  Limits limits;
};

class TilePreview {
public:
  /** @brief What `update` did. */
  enum class Outcome {
    /** The same revision and tile as the last call: nothing was read. */
    Unchanged,
    /** The document compiled: a new request was made and the previous one cancelled. */
    Requested,
    /** The document or the tile was refused: `problem()` says why and the last tile stands. */
    Refused,
  };

  TilePreview(jobs::JobSystem &jobs, Palette palette, TilePreviewOptions options = {});

  TilePreview(TilePreview const &) = delete;
  TilePreview &operator=(TilePreview const &) = delete;

  /**
   * @brief Follow `document` (a `GraphFile`) and `tile`. Reads and compiles only when the document's revision or the tile differs from the last call's (a
   * refused one counts as seen, so a broken file is compiled once and not once a frame). `finish` is kept for this request only.
   */
  Outcome update(edit::Document const &document, TileRequest const &tile, PreviewFinish finish = {});

  /** @brief Forget the revision seen, for a program that replaced the document with another: the next `update` reads it whatever its revision. */
  void forget() noexcept { seen_ = false; }

  /** @brief The service's: the newest finished tile, if any, within the budget. */
  std::optional<TileResult> collect(jobs::Budget budget = jobs::Budget::unlimited()) { return service_.collect(budget); }
  void waitIdle() { service_.waitIdle(); }

  /** @brief Why the last `update` refused, or empty when it did not (an `Unchanged` leaves it as it was). */
  std::string const &problem() const noexcept { return problem_; }
  /** @brief The generator of the last request made: what the tile on show was made with, as long as the owner holds it. Null before the first. */
  std::shared_ptr<Generator const> const &generator() const noexcept { return generator_; }
  /** @brief How many updates were refused. */
  std::uint64_t refusals() const noexcept { return refusals_; }

  TileService &service() noexcept { return service_; }
  TileService const &service() const noexcept { return service_; }

private:
  Palette palette_;
  Limits limits_;
  TileService service_;
  bool seen_ = false;
  std::uint64_t seenRevision_ = 0;
  TileRequest seenTile_;
  std::string problem_;
  std::shared_ptr<Generator const> generator_;
  std::uint64_t refusals_ = 0;
};

} // namespace gen
