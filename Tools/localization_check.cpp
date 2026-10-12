// Checks the translating of the game's text (Core/Src/Localization.cpp and the Spanish table of Game/Src/Translations.cpp) without a window or a GPU: the lookup, the
// "Label##id" texts, the lists for a combo box, the settings file's language codes. Exit status 0 when everything is as expected.
#include <cstdio>
#include <cstring>
#include <string>

#include "Engine/Localization.hpp"
#include "Translations.hpp"

namespace {

int failures = 0;

void check(bool condition, std::string const &what) {
  std::printf("%s  %s\n", condition ? "ok  " : "FAIL", what.c_str());
  if (!condition) {
    ++failures;
  }
}

} // namespace

int main() {
  registerTranslations();

  Localization::setLanguage(Language::English);
  char const *english = "Left click";
  check(tr(english) == english, "English: the very same text comes back");

  Localization::setLanguage(Language::Spanish);
  check(std::strcmp(tr("Left click"), "Clic izquierdo") == 0, "Spanish: a text in the table is translated");
  char const *unknown = "A text nobody translated";
  check(tr(unknown) == unknown, "Spanish: a text that is not in the table comes back as it is");
  check(tr(nullptr) == nullptr, "a null text stays null");
  check(std::strcmp(tr(""), "") == 0, "an empty text stays empty");

  check(std::strcmp(tr("Left click##anything"), "Clic izquierdo##anything") == 0, "a label with an id: the label is translated, the id kept");
  check(std::strcmp(tr("On##dynamicResolution"), "Activada##dynamicResolution") == 0, "a label with an id that has a row of its own uses it, the id kept");
  check(std::strcmp(tr("On##somethingElse"), "Activadas##somethingElse") == 0, "the same label with another id uses the label's row");
  check(std::strcmp(trWindow("Inventory", "inventory").c_str(), "Inventario###inventory") == 0, "a window's title has an id that does not depend on the language");
  check(tr("Left click##anything") == tr("Left click##anything"), "the composed text is made once");

  std::string const items = Localization::translateItems("Soft\0Blocky\0");
  // "Suave\0En bloques\0\0": the items, each ended by a zero, and the list ended by an empty one.
  check(items == std::string("Suave\0En bloques\0\0", 18), "a list for a combo box is translated item by item, keeping its shape");
  check(Localization::translateItems("\0").size() == 1, "an empty list stays an empty list");

  // The format specifiers of a translation are the English text's, in order (what the generator and Tools/check_translations.py check for the whole table).
  char text[128];
  std::snprintf(text, sizeof(text), tr("%s: break %s"), "Left click", "grass");
  check(std::string(text).find("grass") != std::string::npos, "a translated format text can be given to snprintf");

  check(Localization::languageFromCode("es", Language::English) == Language::Spanish, "code es is Spanish");
  check(Localization::languageFromCode("en", Language::Spanish) == Language::English, "code en is English");
  check(Localization::languageFromCode("xx", Language::Spanish) == Language::Spanish, "an unknown code gives the fallback");
  check(std::strcmp(Localization::languageCode(Language::Spanish), "es") == 0, "Spanish has the code es");
  check(std::strcmp(Localization::languageName(Language::Spanish), "Espa\xC3\xB1ol") == 0, "Spanish is named in Spanish");

  Localization::setLanguage(Language::English);
  check(std::strcmp(tr("Left click"), "Left click") == 0, "going back to English");

  std::printf("%s\n", failures == 0 ? "all ok" : "FAILED");
  return failures == 0 ? 0 : 1;
}
