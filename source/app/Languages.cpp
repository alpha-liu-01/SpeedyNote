// ============================================================================
// Languages - Implementation
// ============================================================================

#include "Languages.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>

using Languages::LanguageEntry;

// Small override map for cases where QLocale's defaults are unhelpful:
//  - "en": Qt < 6.7 returns "American English" from nativeLanguageName() (QTBUG-94460),
//          producing "American English (English)". We want just "English".
//  - "zh": bare "zh" doesn't disambiguate Simplified vs Traditional.
//  - "pt": bare "pt" defaults to European Portuguese names, but our translation
//          targets Brazilian Portuguese.
static QString overrideDisplayName(const QString& code) {
    static const QHash<QString, QString> overrides = {
        {QStringLiteral("en"), QStringLiteral("English")},
        {QStringLiteral("zh"), QStringLiteral("中文 (Chinese Simplified)")},
        {QStringLiteral("pt"), QStringLiteral("Português (Portuguese, Brazil)")},
    };
    return overrides.value(code);
}

QString Languages::buildDisplayName(const QString& code) {
    const QString override = overrideDisplayName(code);
    if (!override.isEmpty()) return override;

    const QLocale locale(code);
    QString native  = locale.nativeLanguageName();
    const QString english = QLocale::languageToString(locale.language());

    // QLocale returns lowercase native names for some languages (e.g. "español").
    if (!native.isEmpty()) native[0] = native[0].toUpper();

    // Fall back cascade: native+english > native > english > raw code.
    if (native.isEmpty() && english.isEmpty()) return code;
    if (native.isEmpty())                      return english;
    if (english.isEmpty() || english == native) return native;
    return QStringLiteral("%1 (%2)").arg(native, english);
}

static QStringList translationSearchPaths() {
    return {
        QCoreApplication::applicationDirPath(),
        QCoreApplication::applicationDirPath() + QStringLiteral("/translations"),
        QStringLiteral("/usr/share/speedynote/translations"),
        QStringLiteral("/usr/local/share/speedynote/translations"),
        QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                               QStringLiteral("speedynote/translations"),
                               QStandardPaths::LocateDirectory),
        QStringLiteral(":/resources/translations"),
    };
}

QList<Languages::LanguageEntry> Languages::discoverAvailableLanguages(const QString& savedOverrideCode) {
    QSet<QString> codes;
    QList<LanguageEntry> entries;

    // English is always available — it's the source language, no .qm needed.
    entries.append({QStringLiteral("en"), buildDisplayName(QStringLiteral("en")), true});
    codes.insert(QStringLiteral("en"));

    static const QRegularExpression qmRegex(
        QStringLiteral("^app_([A-Za-z]{2,3}(?:_[A-Za-z]{2,4})?)\\.qm$"));

    for (const QString& path : translationSearchPaths()) {
        if (path.isEmpty()) continue;
        QDir dir(path);
        if (!dir.exists()) continue;
        const QFileInfoList files = dir.entryInfoList(
            {QStringLiteral("app_*.qm")}, QDir::Files);
        for (const QFileInfo& fi : files) {
            const auto m = qmRegex.match(fi.fileName());
            if (!m.hasMatch()) continue;
            QString raw  = m.captured(1);
            QString code = raw.section('_', 0, 0).toLower();  // "zh_CN" -> "zh"
            if (codes.contains(code)) continue;
            codes.insert(code);
            entries.append({code, buildDisplayName(code), true});
        }
    }

    // Sort: English first, rest alphabetical by display name (locale-aware).
    if (entries.size() > 1) {
        std::sort(entries.begin() + 1, entries.end(),
            [](const LanguageEntry& a, const LanguageEntry& b) {
                return a.displayName.localeAwareCompare(b.displayName) < 0;
            });
    }

    // If the saved override points at a language we didn't find, surface it
    // anyway marked "(not installed)" so the user sees their saved choice.
    if (!savedOverrideCode.isEmpty() && !codes.contains(savedOverrideCode)) {
        entries.append({
            savedOverrideCode,
            QStringLiteral("%1 (not installed)").arg(buildDisplayName(savedOverrideCode)),
            false
        });
    }
    return entries;
}
