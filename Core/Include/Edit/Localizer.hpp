#pragma once

#include <string>
#include <string_view>

/**
 * @file
 * The seam for localized text in the editor (Docs/adr/013-inspector-and-undo.md, section D). A field's tooltip is a *key*
 * (`FieldDesc::tooltipKey`), never the text; the inspector asks a `Localizer` for the text. Until phase 3's localization
 * record there is no table, and the key is shown as it is.
 */
namespace edit {

class Localizer {
public:
  virtual ~Localizer() = default;
  /** @brief The text for a key, or the key itself when there is none. */
  virtual std::string text(std::string_view key) const = 0;
};

/** @brief No table: every key is its own text. */
class IdentityLocalizer final : public Localizer {
public:
  std::string text(std::string_view key) const override { return std::string(key); }
};

} // namespace edit
