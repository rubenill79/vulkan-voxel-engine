#include "App/AssetsCommand.hpp"

#include <algorithm>
#include <expected>
#include <format>
#include <string_view>
#include <vector>

#include "Memory/Category.hpp"

namespace app {

namespace {

/** How many assets `list` shows: a game has tens of thousands, and a console is not where to read them all. */
constexpr std::size_t maxListed = 200;

cvar::CommandResult failure(std::string text) { return cvar::CommandResult{false, std::move(text)}; }

cvar::CommandResult success(std::string text) { return cvar::CommandResult{true, std::move(text)}; }

std::string firstLine(std::string_view text) {
  std::size_t const end = text.find('\n');
  return std::string(text.substr(0, end));
}

std::string statusText(assets::AssetDatabase const &database) {
  assets::DatabaseStats const stats = database.stats();
  std::string text = std::format("{} assets: {} ready, {} pending, {} importing, {} failed\n", stats.assets, stats.ready,
                                 stats.pending, stats.importing, stats.failed);
  text += std::format("imports: {} run, {} found unchanged, {} failed, {} dropped as stale, {} cooked files repaired\n",
                      stats.imported, stats.unchanged, stats.failures, stats.stale, stats.repaired);
  if (stats.awaitingInstall > 0) {
    text += std::format("install: {} finished imports wait for a later frame (assets.install_budget_us)\n",
                        stats.awaitingInstall);
  }
  if (stats.manifestWriting) {
    text += "manifest: being written by a background job\n";
  }
  text += std::format("cache: {}", database.cacheDirectory().string());
  return text;
}

} // namespace

cvar::CommandResult assetsCommand(std::span<std::string const> arguments, assets::AssetDatabase &database, vfs::Vfs &files) {
  std::string_view const word = arguments.empty() ? std::string_view("status") : std::string_view(arguments[0]);
  std::size_t const extra = arguments.empty() ? 0 : arguments.size() - 1;
  auto const usage = [&](std::string_view problem) { return failure(std::format("{}: {}", problem, assetsUsage)); };

  if (word == "status") {
    if (extra != 0) {
      return usage("status takes no arguments");
    }
    return success(statusText(database));
  }
  if (word == "list") {
    if (extra > 1) {
      return usage("list takes at most a prefix");
    }
    std::vector<assets::AssetInfo> const found = database.list(extra == 1 ? std::string_view(arguments[1]) : std::string_view());
    if (found.empty()) {
      return success("no assets");
    }
    std::string text;
    std::size_t const shown = std::min(found.size(), maxListed);
    for (std::size_t i = 0; i < shown; ++i) {
      assets::AssetInfo const &info = found[i];
      text += std::format("{:<9} v{:<3} {:>10}  {}", assets::statusName(info.status), info.version,
                          info.hasCooked ? memory::formatBytes(info.cookedSize) : std::string("-"), info.path);
      if (info.status == assets::Status::Failed) {
        text += "  " + firstLine(info.error);
      }
      text += "\n";
    }
    text += found.size() > shown ? std::format("... and {} more of {}", found.size() - shown, found.size())
                                 : std::format("{} assets", found.size());
    return success(std::move(text));
  }
  if (word == "import") {
    if (extra > 1) {
      return usage("import takes at most a path");
    }
    if (extra == 1) {
      if (!database.request(arguments[1])) {
        return failure(std::format("there is no asset at '{}'", arguments[1]));
      }
      return success(std::format("queued {}", arguments[1]));
    }
    return success(std::format("queued {} imports", database.requestAll(jobs::Priority::Normal)));
  }
  if (extra != 0) {
    return usage(std::format("{} takes no arguments", word));
  }
  if (word == "wait") {
    database.waitIdle();
    return success(statusText(database));
  }
  if (word == "rescan") {
    vfs::Report const report = files.rescan();
    assets::ApplySummary const applied = database.apply(report);
    std::string text = std::format("{} file changes: {} assets added, {} removed, {} changed, {} queued", report.changes.size(),
                                   applied.added, applied.removed, applied.changed, applied.queued);
    for (vfs::LayerError const &error : report.errors) {
      text += std::format("\nerror: layer {}: {}", error.layer, error.error.message);
    }
    return success(std::move(text));
  }
  if (word == "save") {
    std::expected<void, assets::Error> const saved = database.saveManifest();
    if (!saved) {
      return failure(saved.error().message);
    }
    return success(std::format("saved the manifest in {}", database.cacheDirectory().string()));
  }
  if (word == "gc") {
    std::expected<assets::GarbageReport, assets::Error> const report = database.collectGarbage();
    if (!report) {
      return failure(report.error().message);
    }
    return success(std::format("removed {} cooked files ({}) and {} temporary files, kept {} ({})", report->removedFiles,
                               memory::formatBytes(report->removedBytes), report->temporaries, report->keptFiles,
                               memory::formatBytes(report->keptBytes)));
  }
  return usage(std::format("unknown assets command '{}'", word));
}

} // namespace app
