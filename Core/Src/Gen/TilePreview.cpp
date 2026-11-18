#include "Gen/TilePreview.hpp"

#include <utility>

namespace gen {

TilePreview::TilePreview(jobs::JobSystem &jobs, Palette palette, TilePreviewOptions options)
    : palette_(std::move(palette)), limits_(options.limits), service_(jobs, options.service) {}

TilePreview::Outcome TilePreview::update(edit::Document const &document, TileRequest const &tile, PreviewFinish finish) {
  if (seen_ && seenRevision_ == document.revision() && seenTile_ == tile) {
    return Outcome::Unchanged;
  }
  // Seen from here on, whatever comes of it: a document that does not compile is compiled once, not once a frame.
  seen_ = true;
  seenRevision_ = document.revision();
  seenTile_ = tile;

  if (std::optional<std::string> const refused = checkTile(tile)) {
    problem_ = *refused;
    ++refusals_;
    return Outcome::Refused;
  }
  std::expected<Generator, Diagnostics> compiled = compileGenerator(document.get<GraphFile>(), palette_, limits_);
  if (!compiled) {
    problem_ = compiled.error().text();
    ++refusals_;
    return Outcome::Refused;
  }
  auto generator = std::make_shared<Generator const>(std::move(*compiled));
  TileFinish wrapped;
  if (finish) {
    wrapped = [generator, finish = std::move(finish)](TileSamples const &samples, jobs::JobGroup const &group) { return finish(*generator, samples, group); };
  }
  std::expected<std::uint64_t, std::string> const stamp = service_.request(generator, tile, std::move(wrapped));
  if (!stamp) {
    problem_ = stamp.error();
    ++refusals_;
    return Outcome::Refused;
  }
  problem_.clear();
  generator_ = std::move(generator);
  return Outcome::Requested;
}

} // namespace gen
