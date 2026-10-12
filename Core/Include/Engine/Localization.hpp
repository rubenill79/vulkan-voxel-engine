#pragma once

#include <string>
#include <utility>
#include <vector>

/**
 * @brief The languages the game's text can be shown in.
 */
enum class Language {
  English = 0,
  Spanish = 1,
};

/**
 * @brief Translating the game's text: the program's own strings are English, and `tr()` gives what is shown in the language that is chosen.
 *
 * A table of the English texts and their translations is registered once for each language (addTable()); a text that is not in the table is shown as it is, in English, so a
 * missing translation is never an error (`GAME_LOG_MISSING_TR=1` prints the ones that were asked for and not found, once each). The key is the exact English text, with
 * its format specifiers (`%d`, `%s`...): the translation has to have the same ones, in the same order, since the text is given to printf-like functions afterwards.
 */
namespace Localization {

/** @brief A row of a table: the English text and its translation (both must outlive the program: string literals). */
using Entry = std::pair<char const *, char const *>;

/** @brief Choose the language of everything `tr()` returns from now on. */
void setLanguage(Language language);

/** @brief Get the language that is chosen. */
Language getLanguage();

/** @brief Get the language the user's system is set to, as far as the game has one (English otherwise). */
Language systemLanguage();

/**
 * @brief Register the translations of a language (they add to the ones that are there).
 * @param language The language they are for.
 * @param entries English text and translation. The strings must stay valid for the whole run.
 */
void addTable(Language language, std::vector<Entry> const &entries);

/** @brief The translation of an English text in the language that is chosen: the text itself in English, or without one. */
char const *translate(char const *english);

/**
 * @brief Translate a list of items for ImGui::Combo(): English texts each ended by a '\0' and the list by an empty one ("Soft\0Blocky\0"). The result has the same shape.
 * @param items The list.
 * @return The translated list (its c_str() is what Combo() takes).
 */
std::string translateItems(char const *items);

/** @brief Get the language's own name, as it is written in that language ("English", "Español"), for a list to choose from. */
char const *languageName(Language language);

/** @brief The code a language has in the settings file ("en", "es"). */
char const *languageCode(Language language);

/** @brief Find a language by its code; the fallback if there is none. */
Language languageFromCode(std::string const &code, Language fallback);

} // namespace Localization

/** @brief Shorthand for Localization::translate(), for the text of the user interface. */
inline char const *tr(char const *english) { return Localization::translate(english); }

/**
 * @brief A window's title for ImGui, translated, with an id that is the same in every language ("Inventario###inventory"): ImGui keeps a window's place and size by its id,
 *        so they are kept when the language is changed.
 */
inline std::string trWindow(char const *english, char const *id) { return std::string(Localization::translate(english)) + "###" + id; }
