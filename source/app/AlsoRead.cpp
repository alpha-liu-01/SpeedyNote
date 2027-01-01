// ============================================================================
// AlsoRead - Implementation
// ============================================================================

#include "AlsoRead.h"

#include "AppState.h"
#include "Settings.h"
#include "../core/Document.h"
#include "../ocr/ReaderFiles.h"

#include <QFile>
#include <QLocale>
#include <QRegularExpression>

#include <algorithm>

AlsoRead::AlsoRead(AppState* app, std::function<QList<Document*>()> open, QObject* parent)
    : QObject(parent), m_app(app), m_open(std::move(open))
{
    Settings::instance().onChange(Option::alsoRead, this, [this] { emit changed(); });
    connect(app, &AppState::viewChanged, this, &AlsoRead::changed);
}

AlsoRead::~AlsoRead() = default;

void AlsoRead::start()
{
    for (const QString& id : Settings::get(Option::alsoRead)) {
        const ReaderFiles::File* file = ReaderFiles::find(id);
        if (file && !ReaderFiles::isThere(*file) && QFile::exists(Download::partOf(ReaderFiles::path(*file)))) {
            fetch(id);
        }
    }
}

QString AlsoRead::nameOf(const QString& id)
{
    return id == QLatin1String("korean")     ? tr("Korean")
           : id == QLatin1String("cyrillic") ? tr("Russian, Ukrainian, Bulgarian…")
           : id == QLatin1String("greek")    ? tr("Greek")
                                             : id;
}

// ===== Ticks =====

QStringList AlsoRead::ticks(bool ofNotebook) const
{
    const Document* notebook = ofNotebook ? m_app->notebook() : nullptr;
    return notebook && notebook->ocrAlso ? *notebook->ocrAlso : Settings::get(Option::alsoRead);
}

bool AlsoRead::hasOwnTicks() const { return m_app->notebook() && m_app->notebook()->ocrAlso; }

void AlsoRead::setOwnTicks(bool own)
{
    Document* notebook = m_app->notebook();
    if (!notebook || own == hasOwnTicks() || m_app->isReadOnly()) {
        return;
    }
    const QStringList before = ticks(true);
    notebook->ocrAlso = own ? std::optional<QStringList>(Settings::get(Option::alsoRead)) : std::nullopt;
    notebook->markModified();
    for (const QString& id : before) {
        dropIfUnused(id);
    }
    emit changed();
    emit usableChanged();
}

void AlsoRead::set(const QString& id, bool on, bool ofNotebook)
{
    Document* notebook = ofNotebook && hasOwnTicks() ? m_app->notebook() : nullptr;
    QStringList now = ticks(ofNotebook);
    if (now.contains(id) == on || !ReaderFiles::find(id) || (notebook && m_app->isReadOnly())) {
        return;
    }
    if (on) {
        now.append(id);
    } else {
        now.removeAll(id);
    }
    if (notebook) {
        notebook->ocrAlso = now;
        notebook->markModified();
    } else {
        Settings::set(Option::alsoRead, now);
    }
    if (!on) {
        dropIfUnused(id);
    } else if (!ReaderFiles::isThere(*ReaderFiles::find(id))) {
        fetch(id);
    }
    emit changed();
    emit usableChanged();
}

bool AlsoRead::isUsed(const QString& id) const
{
    const QList<Document*> open = m_open();
    return Settings::get(Option::alsoRead).contains(id)
        || std::any_of(open.cbegin(), open.cend(), [&id](const Document* notebook) { return notebook->ocrAlso && notebook->ocrAlso->contains(id); });
}

void AlsoRead::dropIfUnused(const QString& id)
{
    const ReaderFiles::File* file = ReaderFiles::find(id);
    if (!file || isUsed(id)) {
        return;
    }
    const Coming coming = m_coming.take(id);
    if (coming.download && coming.download->isRunning()) {
        delete coming.download;  // what has come stays, if somebody thinks again
        return;
    }
    delete coming.download;
    QFile::remove(ReaderFiles::path(*file));
    QFile::remove(Download::partOf(ReaderFiles::path(*file)));
}

// ===== Files =====

QString AlsoRead::textOf(Download::Trouble trouble)
{
    switch (trouble) {
    case Download::Trouble::None: break;
    case Download::Trouble::Network: return tr("It couldn't be fetched. Is there a connection to the internet?");
    case Download::Trouble::NoSpace: return tr("There isn't enough space on this device.");
    case Download::Trouble::Disk: return tr("The file couldn't be saved.");
    case Download::Trouble::WrongFile: return tr("What came was damaged.");
    }
    return {};
}

void AlsoRead::fetch(const QString& id)
{
    const ReaderFiles::File* file = ReaderFiles::find(id);
    if (!file || ReaderFiles::isThere(*file)) {
        return;
    }
    Coming& coming = m_coming[id];
    if (coming.download && coming.download->isRunning()) {
        return;
    }
    coming.trouble.clear();
    if (!coming.download) {
        coming.download = new Download(this);
        connect(coming.download, &Download::moved, this, [this, id](qint64 bytes) {
            m_coming[id].bytes = bytes;
            emit changed();
        });
        connect(coming.download, &Download::ended, this, [this, id](Download::Trouble trouble) {
            m_coming[id].trouble = textOf(trouble);
            emit changed();
            if (trouble == Download::Trouble::None) {
                emit usableChanged();
            }
        });
    }
    coming.download->start({ReaderFiles::places(file->name), ReaderFiles::path(*file), file->size, file->sha256});
    emit changed();
}

void AlsoRead::isBroken(const QString& id)
{
    if (const ReaderFiles::File* file = ReaderFiles::find(id)) {
        QFile::remove(ReaderFiles::path(*file));
        m_coming[id].trouble = textOf(Download::Trouble::WrongFile);
        emit changed();
    }
}

// ===== For the UI =====

QVariantList AlsoRead::rows(bool ofNotebook) const
{
    const QStringList on = ticks(ofNotebook);
    static const QHash<QString, QString> kOwn{{QStringLiteral("korean"), QStringLiteral("한국어")},
                                              {QStringLiteral("cyrillic"), QStringLiteral("Русский, Українська, Български")},
                                              {QStringLiteral("greek"), QStringLiteral("Ελληνικά")}};
    QVariantList list;
    for (const ReaderFiles::File& file : ReaderFiles::all()) {
        const Coming coming = m_coming.value(file.id);
        const bool isComing = coming.download && coming.download->isRunning();
        list.append(QVariantMap{
            {QStringLiteral("id"), file.id},
            {QStringLiteral("name"), nameOf(file.id)},
            {QStringLiteral("own"), kOwn.value(file.id)},
            {QStringLiteral("size"), QLocale().formattedDataSize(file.size, 0, QLocale::DataSizeSIFormat)},
            {QStringLiteral("on"), on.contains(file.id)},
            {QStringLiteral("state"), isComing ? QStringLiteral("coming") : ReaderFiles::isThere(file) ? QStringLiteral("here") : QStringLiteral("away")},
            {QStringLiteral("part"), file.size > 0 ? double(coming.bytes) / double(file.size) : 0.0},
            {QStringLiteral("trouble"), isComing ? QString() : coming.trouble}});
    }
    return list;
}

QString AlsoRead::summary(bool ofNotebook) const
{
    QStringList names;
    const QStringList on = ticks(ofNotebook);
    for (const ReaderFiles::File& file : ReaderFiles::all()) {
        if (on.contains(file.id)) {
            names.append(nameOf(file.id));
        }
    }
    return names.join(QStringLiteral(" · "));
}

QString AlsoRead::toOffer(const QStringList& languages)
{
    static const QHash<QString, QString> kScripts{
        {QStringLiteral("ko"), QStringLiteral("korean")},   {QStringLiteral("el"), QStringLiteral("greek")},
        {QStringLiteral("ru"), QStringLiteral("cyrillic")}, {QStringLiteral("uk"), QStringLiteral("cyrillic")},
        {QStringLiteral("be"), QStringLiteral("cyrillic")}, {QStringLiteral("bg"), QStringLiteral("cyrillic")},
        {QStringLiteral("mk"), QStringLiteral("cyrillic")}, {QStringLiteral("sr"), QStringLiteral("cyrillic")}};
    if (Settings::get(Option::offeredScript) || Settings::has(Option::alsoRead)) {
        return {};
    }
    for (const QString& language : languages) {
        if (language.startsWith(QLatin1String("sr")) && language.contains(QLatin1String("Latn"))) {
            continue;
        }
        if (const QString script = kScripts.value(language.section(QRegularExpression(QStringLiteral("[-_]")), 0, 0)); !script.isEmpty()) {
            return script;
        }
    }
    return {};
}
