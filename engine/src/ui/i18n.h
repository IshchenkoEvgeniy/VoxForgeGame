#pragma once

#include "core/types.h"

#include <string>
#include <string_view>
#include <unordered_map>

// Interface languages (ADR-034): strings are written in English in the code and translated by
// table lookup; a string without a translation is shown in English. Command names, parameters and
// logs stay English (they are the API).
namespace vf::ui {

enum class Language : u8 { Russian, English };

const char* language_code(Language lang); // "ru", "en"
bool language_from_code(std::string_view code, Language* out);

class Translator {
  public:
    Translator();
    void set_language(Language lang) { m_lang = lang; }
    Language language() const { return m_lang; }
    // The text in the current language. `english` must be a string literal (the result may be it).
    const char* tr(const char* english) const;
    static usize entry_count(); // entries of the Russian table
    // Checks the table: no duplicate or empty entries, the same printf placeholders in both
    // languages. Returns false with a description of the first problem.
    static bool check_table(std::string* problem);

  private:
    Language m_lang = Language::Russian;
    std::unordered_map<std::string_view, const char*> m_ru;
};

} // namespace vf::ui
