#include "Engine/Localization.hpp"

#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

constexpr std::size_t LANGUAGE_COUNT = 2;

struct State {
  Language language = Language::English;
  // For each language, English text -> translation. The keys are the program's string literals (or the tables' own), which live for the whole run.
  std::array<std::unordered_map<std::string_view, char const *>, LANGUAGE_COUNT> tables;
  // "Label##id" texts (an id that ImGui keeps out of the label): the translated label with the id put back, made once for each.
  std::unordered_map<std::string, std::string> composed;
  std::unordered_set<std::string> reportedMissing;
  bool logMissing = std::getenv("GAME_LOG_MISSING_TR") != nullptr;
};

State &state() {
  static State instance;
  return instance;
}

} // namespace

namespace Localization {

void setLanguage(Language language) { state().language = language; }

Language getLanguage() { return state().language; }

Language systemLanguage() {
#ifdef _WIN32
  // The language of Windows' own text (the primary language part of the id: 0x0A is Spanish, whatever the country).
  LANGID const id = GetUserDefaultUILanguage();
  if ((id & 0x3FF) == 0x0A) {
    return Language::Spanish;
  }
#endif
  return Language::English;
}

void addTable(Language language, std::vector<Entry> const &entries) {
  auto &table = state().tables[static_cast<std::size_t>(language)];
  for (Entry const &entry : entries) {
    table[std::string_view(entry.first)] = entry.second;
  }
}

char const *translate(char const *english) {
  State &s = state();
  if (s.language == Language::English || english == nullptr || *english == '\0') {
    return english;
  }
  auto const &table = s.tables[static_cast<std::size_t>(s.language)];
  auto found = table.find(std::string_view(english));
  if (found != table.end()) {
    return found->second;
  }
  // "Label##id": the label is what is translated, the id stays as it is.
  if (char const *hashes = std::strstr(english, "##")) {
    if (auto cached = s.composed.find(english); cached != s.composed.end()) {
      return cached->second.c_str();
    }
    auto label = table.find(std::string_view(english, static_cast<std::size_t>(hashes - english)));
    if (label != table.end()) {
      auto inserted = s.composed.emplace(english, std::string(label->second) + hashes);
      return inserted.first->second.c_str();
    }
  }
  if (s.logMissing && s.reportedMissing.insert(english).second) {
    std::cerr << "Missing translation: \"" << english << "\"" << std::endl;
  }
  return english;
}

std::string translateItems(char const *items) {
  std::string result;
  while (items != nullptr && *items != '\0') {
    result += translate(items);
    result.push_back('\0');
    items += std::strlen(items) + 1;
  }
  result.push_back('\0');
  return result;
}

char const *languageName(Language language) {
  switch (language) {
  case Language::Spanish:
    return "Espa\xC3\xB1ol"; // (UTF-8: n with a tilde)
  default:
    return "English";
  }
}

char const *languageCode(Language language) {
  switch (language) {
  case Language::Spanish:
    return "es";
  default:
    return "en";
  }
}

Language languageFromCode(std::string const &code, Language fallback) {
  if (code == "es") {
    return Language::Spanish;
  }
  if (code == "en") {
    return Language::English;
  }
  return fallback;
}

} // namespace Localization
