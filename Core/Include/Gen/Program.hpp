#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Gen/Graph.hpp"
#include "Gen/Ops.hpp"

/**
 * @file
 * Checking a graph and compiling it (Docs/adr/014-generation-graph.md, sections B and D). `compile` turns the document into a **program**, plain
 * data: for each output that was asked for, the steps that make it in an order in which every input comes before its user. A graph from a file or a
 * mod is untrusted: **no graph, however wrong, reaches an `ENGINE_CHECK` or runs for long**; each refusal is a sentence that names the node and the
 * field (`$.nodes[3] ("rise").inputs.in: ...`, the path the file's reader would give), and `compile` reports every problem it finds, the first 20
 * and a count of the rest.
 */
namespace gen {

/** @brief What a graph may be. The numbers are proposals (ADR 014, section D), like the VFS's limits for a mod. */
struct Limits {
  /** Most nodes in a file. Past it nothing else is looked at. */
  std::size_t maxNodes = 4'096;
  /** Longest chain of nodes, each feeding the next. */
  std::size_t maxDepth = 64;
  /** Longest a node's name may be, in bytes. */
  std::size_t maxNameBytes = 128;
  /** The most one output may cost for one sample, in the units of the op table (about a nanosecond of one core each). */
  std::uint64_t maxCostPerSample = 100'000;
};

/** @brief What `compile` found wrong. */
struct Diagnostics {
  /** The first problems, in the order they were found. */
  std::vector<std::string> problems;
  /** How many more there were. */
  std::size_t omitted = 0;

  /** @brief All of it as lines of text (and a last line that counts the omitted ones). */
  std::string text() const;
};

/**
 * @brief A name or a value from a file as it is written in a message: at most 48 bytes (never cutting a UTF-8 sequence, and `...` after a cut) and
 * every control character shown as `?`, so that a name of a million bytes or with a line end in it cannot make a message that is a page long or two lines.
 */
std::string clip(std::string_view text);

/** @brief The steps that make one output. The result is the last step's register; register `r` is the result of step `r`. */
struct Entry {
  /** The name of the node this entry makes. */
  std::string name;
  std::vector<Step> steps;
  /** The cost of one sample of this entry, in the table's units. */
  std::uint64_t cost = 0;
};

/** @brief A compiled graph: one entry for each output that was asked for, in that order. */
struct Program {
  std::vector<Entry> entries;

  /** @brief The index of the entry named `name`, or `entries.size()`. */
  std::size_t find(std::string_view name) const noexcept {
    for (std::size_t i = 0; i < entries.size(); ++i) {
      if (entries[i].name == name) {
        return i;
      }
    }
    return entries.size();
  }
};

/**
 * @brief Check `graph` and make a program of the nodes named in `outputs` (each must be a node that gives an `F32` field).
 *
 * Every node of the file is checked, whether or not an output needs it: the node limit, the name (not empty, not over `Limits::maxNameBytes`,
 * unique), the op (it is in the table), each port (connected, to a node that exists, of the type the port wants, and no port the op does not have),
 * each parameter (in the table, finite, in its range, a whole number where it must be, present where it is required), that no chain of nodes comes
 * back to itself or is deeper than `Limits::maxDepth`; then the outputs (they exist and are fields) and the cost of each (`Limits::maxCostPerSample`).
 * A node that no output reaches is checked and then left out. Nothing is returned when anything is wrong.
 *
 * It does no folding and no reordering of arithmetic: what the document says is what runs.
 */
std::expected<Program, Diagnostics> compile(GraphFile const &graph, std::span<std::string const> outputs, Limits const &limits = {});

} // namespace gen
