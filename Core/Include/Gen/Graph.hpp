#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "Gen/Rules.hpp"
#include "Serialization/Type.hpp"

/**
 * @file
 * A generation graph as data (Docs/adr/014-generation-graph.md, section A): terrain described as named nodes that a person or a mod writes, a
 * described value like any other, so that documents, undo, the inspector, live reload and the editor layer (ADR 013) work on it with no code of
 * their own. This file is only the document. What a node means is the op table (`Ops.hpp`); the checking and the compiling are `Program.hpp`;
 * running it is `Evaluate.hpp`.
 */
namespace gen {

/**
 * @brief One node of a graph: an operation of the op table, with its inputs and its parameters by name.
 *
 * `inputs` maps a port of the op (`"x"`, `"in"`, `"a"`) to the name of the node that feeds it; `params` maps a parameter of the op (`"octaves"`,
 * `"by"`) to its value. Both are checked against the op table when the graph is compiled, not when it is read: a file with an unknown port is a
 * sentence from `compile`, naming the node and the port.
 */
struct Node {
  std::string name;
  std::string op;
  std::map<std::string, std::string> inputs;
  std::map<std::string, double> params;
};
ENGINE_TYPE(Node, "gen.Node", 1, ENGINE_FIELD(name), ENGINE_FIELD(op), ENGINE_FIELD(inputs), ENGINE_FIELD(params))

/**
 * @brief A generator document: the nodes, in any order (a name may point forward), and, when the generator makes blocks, the column rules that say
 * which fields are the ground and the caves (`Rules.hpp`). A graph without rules is only fields: what the preview and `compile` use.
 */
struct GraphFile {
  std::vector<Node> nodes;
  std::optional<ColumnRules> columns;
};
ENGINE_TYPE(GraphFile, "gen.Graph", 1, ENGINE_FIELD(nodes), ENGINE_FIELD(columns))

} // namespace gen
