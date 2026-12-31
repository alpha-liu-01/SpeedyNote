#pragma once

// ============================================================================
// Languages - those that the app has translations for
// ============================================================================

#include <QList>
#include <QString>

namespace Languages {

struct LanguageEntry {
    QString code;         // "en", "es", "fr", "zh", "de", ...
    QString displayName;  // "English", "Español (Spanish)", "中文 (Chinese Simplified)", ...
    bool installed;       // false => saved-but-missing, label gets "(not installed)" suffix
};

/// English first, then in the order of their names. @p savedOverrideCode is among them
/// even if there is no translation for it.
QList<LanguageEntry> discoverAvailableLanguages(const QString& savedOverrideCode);
/// What a language is called, in itself and in English
QString buildDisplayName(const QString& code);

} // namespace Languages
