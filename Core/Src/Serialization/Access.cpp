#include "Serialization/Access.hpp"

#include <charconv>
#include <format>
#include <limits>
#include <utility>

#include "Assert/Assert.hpp"

namespace serialization {

namespace {

bool isDigit(char c) noexcept { return c >= '0' && c <= '9'; }

bool isNameCharacter(char c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || isDigit(c) || c == '_';
}

bool isControl(char c) noexcept {
  auto const byte = static_cast<unsigned char>(c);
  return byte < 0x20 || byte == 0x7F;
}

/** @brief A byte of a path's text as a person reads it in a message. */
std::string describeByte(char c) {
  auto const byte = static_cast<unsigned char>(c);
  if (byte > 0x20 && byte < 0x7F) {
    return std::format("'{}'", c);
  }
  return std::format("the byte 0x{:02X}", byte);
}

std::string_view describe(Kind kind) noexcept {
  switch (kind) {
  case Kind::Bool:
    return "a bool";
  case Kind::Int:
  case Kind::UInt:
    return "an integer";
  case Kind::Float:
    return "a real number";
  case Kind::String:
    return "a string";
  case Kind::Enum:
    return "an enum";
  case Kind::Struct:
    return "a struct";
  case Kind::Sequence:
    return "a sequence";
  case Kind::FixedArray:
    return "a fixed array";
  case Kind::Optional:
    return "an optional";
  case Kind::Map:
    return "a map";
  case Kind::Entity:
    return "an entity reference";
  case Kind::Asset:
    return "an asset path";
  case Kind::Blob:
    return "a blob";
  }
  return "something";
}

std::unexpected<Issue> textProblem(std::size_t offset, std::string message) {
  Issue issue;
  issue.offset = offset;
  issue.message = std::move(message);
  return std::unexpected(std::move(issue));
}

/** @brief A path from walking one place alone (`$.who`) put under the place's own path (`$.entities[3].who`). */
std::string joinPath(std::string const &prefix, std::string const &inner) {
  return inner.size() > 1 ? prefix + inner.substr(1) : prefix;
}

void addError(ReadReport &report, Issue issue, std::size_t maxIssues) {
  report.errors += 1;
  if (report.issues.size() < maxIssues) {
    report.issues.push_back(std::move(issue));
  }
}

/** @brief A place inside an object: its type, and where it is. */
struct Place {
  TypeDesc const *type;
  void const *object;
};

/**
 * @brief Follow `path` from the root; the error's path is the place that could not be reached, from `$`.
 *
 * An optional that holds a value is looked through, not a step of its own, except at the end of the path, where the place
 * is the optional itself.
 */
std::expected<Place, Issue> navigate(TypeDesc const &root, void const *object, Path const &path) {
  std::string at = "$";
  auto fail = [&at](std::string message) -> std::unexpected<Issue> {
    Issue issue;
    issue.path = at;
    issue.message = std::move(message);
    return std::unexpected(std::move(issue));
  };
  if (path.size() > maxPathSteps) {
    return fail(std::format("a path has at most {} steps, this one has {}", maxPathSteps, path.size()));
  }
  Place place{&root, object};
  for (PathStep const &step : path) {
    if (step.isIndex) {
      appendPathIndex(at, step.index);
    } else {
      appendPathKey(at, step.key);
    }
    while (place.type->kind == Kind::Optional) {
      OptionalOps const &ops = *place.type->optional;
      if (!ops.has(place.object)) {
        return fail("this is inside an optional that holds nothing");
      }
      place = {&place.type->element(), ops.get(place.object)};
    }
    switch (place.type->kind) {
    case Kind::Struct: {
      if (step.isIndex) {
        return fail("a struct is addressed by a field name, not by an index");
      }
      StructDesc const &desc = place.type->structure();
      FieldDesc const *found = nullptr;
      for (FieldDesc const &field : desc.fields) {
        if (field.name == step.key) {
          found = &field;
          break;
        }
      }
      if (found == nullptr) {
        for (FieldDesc const &field : desc.fields) {
          for (std::string_view const alias : field.aliases) {
            if (!alias.empty() && alias == step.key) {
              return fail(std::format("{} has no field \"{}\": that is a former name of \"{}\"", desc.name,
                                      step.key.substr(0, 40), field.name));
            }
          }
        }
        return fail(std::format("{} has no field \"{}\"", desc.name, step.key.substr(0, 40)));
      }
      place = {&found->type(), static_cast<char const *>(place.object) + found->offset};
      break;
    }
    case Kind::Sequence: {
      if (!step.isIndex) {
        return fail("a sequence is addressed by an index, not by a name");
      }
      SequenceOps const &ops = *place.type->sequence;
      std::size_t const count = ops.size(place.object);
      if (step.index >= count) {
        return fail(std::format("the sequence has {} elements, so there is no element {}", count, step.index));
      }
      place = {&place.type->element(), ops.at(place.object, step.index)};
      break;
    }
    case Kind::FixedArray: {
      if (!step.isIndex) {
        return fail("a fixed array is addressed by an index, not by a name");
      }
      if (step.index >= place.type->count) {
        return fail(std::format("the array has {} elements, so there is no element {}", place.type->count,
                                step.index));
      }
      TypeDesc const &element = place.type->element();
      place = {&element, static_cast<char const *>(place.object) + step.index * element.size};
      break;
    }
    case Kind::Map: {
      if (step.isIndex) {
        return fail("a map is addressed by a key, not by an index");
      }
      void const *entry = place.type->map->find(place.object, step.key);
      if (entry == nullptr) {
        return fail(std::format("the map has no entry \"{}\"", step.key.substr(0, 40)));
      }
      place = {&place.type->element(), entry};
      break;
    }
    default:
      return fail(std::format("cannot step into {}", describe(place.type->kind)));
    }
  }
  return place;
}

} // namespace

std::expected<Path, Issue> parsePath(std::string_view text) {
  if (text.empty() || text[0] != '$') {
    return textProblem(0, "a path starts with $");
  }
  Path path;
  std::size_t i = 1;
  while (i < text.size()) {
    if (path.size() >= maxPathSteps) {
      return textProblem(i, std::format("a path has at most {} steps", maxPathSteps));
    }
    char const c = text[i];
    if (c == '.') {
      std::size_t const start = ++i;
      while (i < text.size() && isNameCharacter(text[i])) {
        ++i;
      }
      if (i == start) {
        return textProblem(start, "expected a field name after '.'");
      }
      if (isDigit(text[start])) {
        return textProblem(start, "a name after '.' cannot start with a digit: write [\"...\"] for such a name");
      }
      path.push_back(PathStep::name(std::string(text.substr(start, i - start))));
    } else if (c == '[') {
      ++i;
      if (i >= text.size()) {
        return textProblem(i, "expected an index or a quoted name after '['");
      }
      if (text[i] == '"') {
        ++i;
        std::string key;
        for (;;) {
          if (i >= text.size()) {
            return textProblem(i, "the quoted name is not closed");
          }
          char const d = text[i];
          if (d == '"') {
            ++i;
            break;
          }
          if (d == '\\') {
            if (i + 1 >= text.size() || (text[i + 1] != '"' && text[i + 1] != '\\')) {
              return textProblem(i, "only \\\" and \\\\ can follow a backslash in a name");
            }
            key += text[i + 1];
            i += 2;
            continue;
          }
          if (isControl(d)) {
            return textProblem(i, "a control character has no spelling in a path's name");
          }
          key += d;
          ++i;
        }
        path.push_back(PathStep::name(std::move(key)));
      } else {
        std::size_t const start = i;
        while (i < text.size() && isDigit(text[i])) {
          ++i;
        }
        if (i == start) {
          return textProblem(start, "expected an index or a quoted name after '['");
        }
        std::size_t index = 0;
        auto const parsed = std::from_chars(text.data() + start, text.data() + i, index);
        if (parsed.ec != std::errc{}) {
          return textProblem(start, "this index is too large");
        }
        path.push_back(PathStep::at(index));
      }
      if (i >= text.size() || text[i] != ']') {
        return textProblem(i, "expected ']'");
      }
      ++i;
    } else {
      return textProblem(i, std::format("expected '.' or '[', found {}", describeByte(c)));
    }
  }
  return path;
}

std::string formatPath(Path const &path) {
  std::string text = "$";
  for (PathStep const &step : path) {
    if (step.isIndex) {
      appendPathIndex(text, step.index);
    } else {
      appendPathKey(text, step.key);
    }
  }
  return text;
}

std::expected<Value, Issue> getValue(TypeDesc const &type, void const *object, Path const &path,
                                     WriteOptions const &options) {
  std::expected<Place, Issue> const place = navigate(type, object, path);
  if (!place) {
    return std::unexpected(place.error());
  }
  std::expected<Value, Issue> written = writeObject(*place->type, place->object, options);
  if (!written) {
    written.error().path = joinPath(formatPath(path), written.error().path);
  }
  return written;
}

std::expected<Value, Issue> getValue(TypeDesc const &type, void const *object, std::string_view path,
                                     WriteOptions const &options) {
  std::expected<Path, Issue> const steps = parsePath(path);
  if (!steps) {
    return std::unexpected(steps.error());
  }
  return getValue(type, object, *steps, options);
}

SetResult setValue(TypeDesc const &type, void *object, Path const &path, Value const &value,
                   ReadOptions const &options) {
  SetResult result;
  std::expected<Place, Issue> const place = navigate(type, object, path);
  if (!place) {
    addError(result.report, place.error(), options.maxIssues);
    return result;
  }
  std::string const prefix = formatPath(path);

  // What the place holds now is written first: it is what undo needs, and what puts the place back if the read fails
  // half way (a struct takes its fields one by one).
  WriteOptions writing;
  writing.maxDepth = options.maxDepth;
  writing.references = options.references;
  std::expected<Value, Issue> old = writeObject(*place->type, place->object, writing);
  if (!old) {
    Issue issue = std::move(old.error());
    issue.path = joinPath(prefix, issue.path);
    issue.message = "the place cannot be written as it is now, so this edit could not be undone: " + issue.message;
    addError(result.report, std::move(issue), options.maxIssues);
    return result;
  }

  // The object came in as non-const, and `navigate` only reads through it: the cast gives back what it took off.
  void *const target = const_cast<void *>(place->object);
  result.report = readObject(*place->type, target, value, options);
  for (Issue &issue : result.report.issues) {
    issue.path = joinPath(prefix, issue.path);
  }
  if (!result.report.ok()) {
    ReadOptions restoring = options;
    restoring.maxBytes = std::numeric_limits<std::size_t>::max();
    restoring.maxIssues = 1;
    ReadReport const back = readObject(*place->type, target, *old, restoring);
    ENGINE_CHECK(back.ok(), "putting back what a failed edit had overwritten must not fail");
    return result;
  }
  result.previous = std::move(*old);
  result.applied = true;
  return result;
}

SetResult setValue(TypeDesc const &type, void *object, std::string_view path, Value const &value,
                   ReadOptions const &options) {
  std::expected<Path, Issue> const steps = parsePath(path);
  if (!steps) {
    SetResult result;
    addError(result.report, steps.error(), options.maxIssues);
    return result;
  }
  return setValue(type, object, *steps, value, options);
}

} // namespace serialization
