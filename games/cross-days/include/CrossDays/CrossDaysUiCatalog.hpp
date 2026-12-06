#pragma once

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace CrossDays {

// Native UI localization catalog (REQ-001).
// Strictly separated from narrative translation (CrossDaysLocalization / REQ-004):
// defaults to English ("en") while narrative defaults to canonical Japanese,
// with architectural extensibility for "es" and "pt-BR".
class CrossDaysUiCatalog final {
public:
  CrossDaysUiCatalog();

  void SetLocale(std::string localeCode);
  const std::string &Locale() const noexcept { return locale_; }

  // Returns localized UI string for key in active locale, falling back to "en"
  // and finally to the raw key if unknown.
  std::string Text(std::string_view key) const;
  bool HasKey(std::string_view key) const;
  std::vector<std::string> SupportedLocales() const;

private:
  std::string locale_ = "en";
  std::unordered_map<std::string, std::unordered_map<std::string, std::string>>
      tables_;
};

} // namespace CrossDays
