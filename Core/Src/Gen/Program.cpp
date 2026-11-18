#include "Gen/Program.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <string_view>

namespace gen {

namespace {

constexpr std::size_t maxReported = 20;
constexpr std::int64_t unconnected = -1;

std::string label(std::size_t index, Node const &node) { return std::format("$.nodes[{}] (\"{}\")", index, clip(node.name)); }

/** What checking found out about one node. */
struct Resolved {
  OpInfo const *op = nullptr;
  /** Each port's producer (an index into the nodes), or `unconnected`. */
  std::array<std::int64_t, maxPorts> source{unconnected, unconnected, unconnected};
  std::array<double, maxParams> params{};
};

} // namespace

std::string clip(std::string_view text) {
  constexpr std::size_t most = 48;
  bool const cut = text.size() > most;
  std::size_t end = cut ? most : text.size();
  while (cut && end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0u) == 0x80u) {
    --end;
  }
  std::string result;
  for (char const character : text.substr(0, end)) {
    result += static_cast<unsigned char>(character) < 0x20u ? '?' : character;
  }
  if (cut) {
    result += "...";
  }
  return result;
}

std::string Diagnostics::text() const {
  std::string result;
  for (std::string const &problem : problems) {
    result += problem;
    result += '\n';
  }
  if (omitted != 0) {
    result += std::format("...and {} more\n", omitted);
  }
  return result;
}

std::expected<Program, Diagnostics> compile(GraphFile const &graph, std::span<std::string const> outputs, Limits const &limits) {
  Diagnostics diagnostics;
  auto const report = [&diagnostics](std::string text) {
    if (diagnostics.problems.size() < maxReported) {
      diagnostics.problems.push_back(std::move(text));
    } else {
      ++diagnostics.omitted;
    }
  };
  auto const failed = [&diagnostics]() { return !diagnostics.problems.empty(); };

  std::vector<Node> const &nodes = graph.nodes;
  if (nodes.size() > limits.maxNodes) {
    report(std::format("$.nodes: {} nodes, over the limit of {}", nodes.size(), limits.maxNodes));
    return std::unexpected(std::move(diagnostics));
  }

  // The names. A node whose name is not usable cannot be pointed at.
  std::map<std::string_view, std::size_t> byName;
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    std::string const &name = nodes[i].name;
    if (name.empty()) {
      report(std::format("$.nodes[{}].name: is empty", i));
    } else if (name.size() > limits.maxNameBytes) {
      report(std::format("$.nodes[{}].name: is {} bytes, over the limit of {} (\"{}\")", i, name.size(), limits.maxNameBytes, clip(name)));
    } else if (auto const [found, inserted] = byName.emplace(name, i); !inserted) {
      report(std::format("{}.name: is also the name of $.nodes[{}]", label(i, nodes[i]), found->second));
    }
  }

  // The ops, the ports and the parameters of each node.
  std::vector<Resolved> resolved(nodes.size());
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    Node const &node = nodes[i];
    Resolved &result = resolved[i];
    OpInfo const *const op = findOp(node.op);
    if (op == nullptr) {
      report(std::format("{}.op: there is no op called \"{}\"", label(i, node), clip(node.op)));
      continue;
    }
    result.op = op;
    for (std::size_t p = 0; p < op->ports.size(); ++p) {
      PortInfo const &port = op->ports[p];
      auto const input = node.inputs.find(std::string(port.name));
      if (input == node.inputs.end()) {
        report(std::format("{}.inputs.{}: is not connected ({} wants a {})", label(i, node), port.name, op->name, typeName(port.type)));
        continue;
      }
      auto const producer = byName.find(input->second);
      if (producer == byName.end()) {
        report(std::format("{}.inputs.{}: there is no node named \"{}\"", label(i, node), port.name, clip(input->second)));
        continue;
      }
      result.source[p] = static_cast<std::int64_t>(producer->second);
    }
    for (auto const &[port, producer] : node.inputs) {
      bool known = false;
      for (PortInfo const &candidate : op->ports) {
        known = known || candidate.name == port;
      }
      if (!known) {
        report(std::format("{}.inputs[\"{}\"]: {} has no such port", label(i, node), clip(port), op->name));
      }
    }
    for (std::size_t q = 0; q < op->params.size(); ++q) {
      ParamInfo const &param = op->params[q];
      auto const given = node.params.find(std::string(param.name));
      if (given == node.params.end()) {
        if (param.required) {
          report(std::format("{}.params.{}: is required by {}", label(i, node), param.name, op->name));
        } else {
          result.params[q] = param.defaultValue;
        }
        continue;
      }
      double const value = given->second;
      if (!std::isfinite(value)) {
        report(std::format("{}.params.{}: is not a finite number", label(i, node), param.name));
      } else if (value < param.min || value > param.max) {
        report(std::format("{}.params.{}: is {}, not from {} to {}", label(i, node), param.name, value, param.min, param.max));
      } else if (param.integer && std::floor(value) != value) {
        report(std::format("{}.params.{}: is {}, not a whole number", label(i, node), param.name, value));
      } else {
        result.params[q] = value;
      }
    }
    for (auto const &[name, value] : node.params) {
      bool known = false;
      for (ParamInfo const &candidate : op->params) {
        known = known || candidate.name == name;
      }
      if (!known) {
        report(std::format("{}.params[\"{}\"]: {} has no such parameter", label(i, node), clip(name), op->name));
      }
    }
  }

  // The types of the ports, now that every node has its op. A producer whose op is unknown is already a problem, so it is not a second one.
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    Resolved &result = resolved[i];
    if (result.op == nullptr) {
      continue;
    }
    for (std::size_t p = 0; p < result.op->ports.size(); ++p) {
      if (result.source[p] == unconnected) {
        continue;
      }
      Resolved const &producer = resolved[static_cast<std::size_t>(result.source[p])];
      PortInfo const &port = result.op->ports[p];
      if (producer.op != nullptr && producer.op->result != port.type) {
        report(std::format("{}.inputs.{}: \"{}\" gives {} and the port wants {}", label(i, nodes[i]), port.name,
                           clip(nodes[static_cast<std::size_t>(result.source[p])].name), typeName(producer.op->result), typeName(port.type)));
      }
    }
  }

  // The order in which every input comes before its user, by Kahn's method over the connected ports. A node that is left over is in a cycle or
  // depends on one. Then the depth of each chain.
  std::vector<std::vector<std::size_t>> users(nodes.size());
  std::vector<std::size_t> waiting(nodes.size(), 0);
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    for (std::int64_t const source : resolved[i].source) {
      if (source != unconnected) {
        users[static_cast<std::size_t>(source)].push_back(i);
        ++waiting[i];
      }
    }
  }
  std::vector<std::size_t> order;
  order.reserve(nodes.size());
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    if (waiting[i] == 0) {
      order.push_back(i);
    }
  }
  for (std::size_t next = 0; next < order.size(); ++next) {
    for (std::size_t const user : users[order[next]]) {
      if (--waiting[user] == 0) {
        order.push_back(user);
      }
    }
  }
  if (order.size() != nodes.size()) {
    std::vector<char> ordered(nodes.size(), 0);
    for (std::size_t const index : order) {
      ordered[index] = 1;
    }
    for (std::size_t i = 0; i < nodes.size(); ++i) {
      if (ordered[i] == 0) {
        report(std::format("{}: is in a cycle, or depends on one", label(i, nodes[i])));
      }
    }
  } else {
    std::vector<std::size_t> depth(nodes.size(), 0);
    for (std::size_t const i : order) {
      std::size_t deepest = 0;
      for (std::int64_t const source : resolved[i].source) {
        if (source != unconnected) {
          deepest = std::max(deepest, depth[static_cast<std::size_t>(source)]);
        }
      }
      depth[i] = deepest + 1;
      if (depth[i] == limits.maxDepth + 1) {
        report(std::format("{}: is the {}th node of a chain, over the limit of {}", label(i, nodes[i]), depth[i], limits.maxDepth));
      }
    }
  }
  if (failed()) {
    return std::unexpected(std::move(diagnostics));
  }

  // The outputs.
  std::vector<std::size_t> roots;
  for (std::size_t o = 0; o < outputs.size(); ++o) {
    auto const found = byName.find(outputs[o]);
    if (found == byName.end()) {
      report(std::format("output \"{}\": there is no node of that name", clip(outputs[o])));
    } else if (resolved[found->second].op->result != ValueType::F32) {
      report(std::format("output \"{}\": the node gives {}, and an output must be a field (F32)", clip(outputs[o]), typeName(resolved[found->second].op->result)));
    } else {
      roots.push_back(found->second);
    }
  }
  if (failed()) {
    return std::unexpected(std::move(diagnostics));
  }

  // One entry for each output: the nodes it needs, in the order found above, each the result of its own step.
  Program program;
  std::vector<char> needed(nodes.size());
  std::vector<std::uint32_t> registerOf(nodes.size());
  std::vector<std::size_t> pending;
  for (std::size_t const root : roots) {
    std::fill(needed.begin(), needed.end(), char{0});
    needed[root] = 1;
    pending.assign(1, root);
    while (!pending.empty()) {
      std::size_t const node = pending.back();
      pending.pop_back();
      for (std::int64_t const source : resolved[node].source) {
        if (source != unconnected && needed[static_cast<std::size_t>(source)] == 0) {
          needed[static_cast<std::size_t>(source)] = 1;
          pending.push_back(static_cast<std::size_t>(source));
        }
      }
    }
    Entry entry;
    entry.name = nodes[root].name;
    for (std::size_t const index : order) {
      if (needed[index] == 0) {
        continue;
      }
      Resolved const &node = resolved[index];
      Step step;
      step.op = indexOf(*node.op);
      for (std::size_t p = 0; p < node.op->ports.size(); ++p) {
        step.inputs[p] = registerOf[static_cast<std::size_t>(node.source[p])];
      }
      step.params = node.params;
      registerOf[index] = static_cast<std::uint32_t>(entry.steps.size());
      entry.cost += costOf(*node.op, node.params);
      entry.steps.push_back(step);
    }
    if (entry.cost > limits.maxCostPerSample) {
      report(std::format("output \"{}\": costs {} for each sample, over the limit of {}", clip(entry.name), entry.cost, limits.maxCostPerSample));
    }
    program.entries.push_back(std::move(entry));
  }
  if (failed()) {
    return std::unexpected(std::move(diagnostics));
  }
  return program;
}

} // namespace gen
