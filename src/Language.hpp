#pragma once
#include <QString>

namespace mango::i18n {
    // Loads the translation of the interface. choice is "auto" (the language of the system) or a code: en, ru, uk, de.
    // Call it before the first window is created: installTranslator() posts LanguageChange to existing widgets,
    // and the strings that they already got from tr() would not be updated.
    void install(const QString &choice);
    QString choice(); // the value of ui/language this run started with
} // namespace mango::i18n