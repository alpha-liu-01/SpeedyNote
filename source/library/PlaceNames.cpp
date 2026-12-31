// ============================================================================
// PlaceNames - Implementation
// ============================================================================

#include "PlaceNames.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace {

/// Most disks allow 255, and ".Physics 12.snb.part" has to fit as well.
constexpr int kMostBytes = 180;
/// Of the folder of a notebook on Windows. Inside are up to 80 more, and 260 is the limit.
constexpr int kMostOnWindows = 180;

QString cut(QString name, int bytes)
{
    while (name.toUtf8().size() > bytes) {
        name.chop(name.size() > 1 && name.back().isLowSurrogate() ? 2 : 1);
    }
    return name;
}

QString baseName(const QString& bundlePath)
{
    QString name = QFileInfo(bundlePath).fileName();
    if (name.endsWith(QLatin1String(".snb"), Qt::CaseInsensitive)) {
        name.chop(4);
    }
    return name;
}

} // namespace

QString PlaceNames::toFile(const QString& given)
{
    static const QRegularExpression notAllowed(QStringLiteral(R"([/\\:*?"<>|\x00-\x1f\x7f])"));
    static const QRegularExpression reserved(QStringLiteral(R"(^(con|prn|aux|nul|com[0-9]|lpt[0-9])(\..*)?$)"),
                                             QRegularExpression::CaseInsensitiveOption);
    QString name = given.normalized(QString::NormalizationForm_C);
    name.replace(notAllowed, QStringLiteral("_"));
    name = cut(name.trimmed(), kMostBytes);
    while (!name.isEmpty() && (name.front() == QLatin1Char('.') || name.front().isSpace())) {
        name.remove(0, 1);
    }
    while (!name.isEmpty() && (name.back() == QLatin1Char('.') || name.back().isSpace())) {
        name.chop(1);
    }
    if (reserved.match(name).hasMatch()) {
        name.insert(int(name.indexOf(QLatin1Char('.')) < 0 ? name.size() : name.indexOf(QLatin1Char('.'))), QLatin1Char('_'));
    }
    return name;
}

QString PlaceNames::shown(const QString& name, const QString& bundlePath)
{
    const QString file = baseName(bundlePath).normalized(QString::NormalizationForm_C);
    const QString own = toFile(name);
    if (own.isEmpty() || file == own) {
        return own.isEmpty() ? file : name.trimmed();
    }
    // Shortened to make room for the number, or for a long path
    static const QRegularExpression number(QStringLiteral("^(.*) ([0-9]+)$"));
    if (const auto match = number.match(file); match.hasMatch() && match.captured(1) == own) {
        return name.trimmed() + QLatin1Char(' ') + match.captured(2);
    }
    return file;
}

QString PlaceNames::key(const QString& name) { return name.normalized(QString::NormalizationForm_C).toCaseFolded(); }

bool PlaceNames::isSamePath(const QString& one, const QString& other)
{
    if (one.isEmpty() || other.isEmpty()) {
        return one.isEmpty() && other.isEmpty();
    }
#ifdef Q_OS_WIN
    constexpr Qt::CaseSensitivity capitals = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity capitals = Qt::CaseSensitive;
#endif
    const QFileInfo a(one), b(other);
    if (QDir::cleanPath(a.absoluteFilePath()).compare(QDir::cleanPath(b.absoluteFilePath()), capitals) == 0) {
        return true;
    }
    const QString place = a.canonicalFilePath();  // empty if nothing is there
    return !place.isEmpty() && place.compare(b.canonicalFilePath(), capitals) == 0;
}

QString PlaceNames::sortable(const QString& name)
{
    constexpr qsizetype kDigits = 9;
    const QString folded = name.toCaseFolded();
    QString out;
    out.reserve(folded.size() + kDigits);
    for (qsizetype i = 0; i < folded.size();) {
        qsizetype end = i;
        while (end < folded.size() && folded[end].isDigit()) {
            ++end;
        }
        if (end == i) {
            out += folded[i++];
        } else {
            out += QStringView(folded).sliced(i, end - i).toString().rightJustified(kDigits, QLatin1Char('0'));
            i = end;
        }
    }
    return out;
}

QString PlaceNames::existing(const QString& folder, const QString& fileName)
{
    const QString wanted = key(fileName);
    const QStringList names = QDir(folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QString& name : names) {
        if (key(name) == wanted) {
            return name;
        }
    }
    return {};
}

QString PlaceNames::freePath(const QString& folder, const QString& name, const QString& suffix, const QStringList& taken)
{
    QSet<QString> used;
    const QStringList names = QDir(folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QString& there : names) {
        used.insert(key(there));
    }
    const QString place = QDir::cleanPath(folder);
    for (const QString& path : taken) {
        if (QFileInfo(path).path() == place) {
            used.insert(key(QFileInfo(path).fileName()));
        }
    }
    QString base = toFile(name);
#ifdef Q_OS_WIN
    base = base.left(qMax(20, kMostOnWindows - int(place.size()) - 10)).trimmed();
#endif
    QString file = base + suffix;
    for (int i = 2; used.contains(key(file)); ++i) {
        file = base + QLatin1Char(' ') + QString::number(i) + suffix;
    }
    return place + QLatin1Char('/') + file;
}

bool PlaceNames::isTooLong(const QString& bundlePath)
{
#ifdef Q_OS_WIN
    return QDir::cleanPath(bundlePath).size() > kMostOnWindows;
#else
    return QFileInfo(bundlePath).fileName().toUtf8().size() > 250 || bundlePath.toUtf8().size() > 3500;
#endif
}

bool PlaceNames::isHidden(const QString& name)
{
    return name.startsWith(QLatin1Char('.'));
}

bool PlaceNames::isHiddenIn(const QString& folder, const QString& path)
{
    const QStringList parts = path.mid(folder.size()).split(QLatin1Char('/'));
    return std::any_of(parts.cbegin(), parts.cend(), isHidden);
}
