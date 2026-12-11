#pragma once

#include <QString>

namespace Sez7 {

// UI localization. Russian is the primary language; English is the source
// language of the tr() strings. Translations are embedded in the binary
// (no external .qm files), so the RPM stays self-contained.
namespace I18n {

// Current UI language: "ru" (default) or "en".
// The SEZ7_LANG environment variable overrides the stored setting (testing).
QString language();

// Install the translator and the default locale on qApp. Call once after
// QApplication construction and again after a language change, before
// rebuilding the UI.
void install();

bool isRussian();

// CLDR Russian plural form index for n: 0 = one, 1 = few, 2 = many.
int pluralForm(int n);

} // namespace I18n
} // namespace Sez7