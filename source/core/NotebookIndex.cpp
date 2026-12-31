// ============================================================================
// NotebookIndex - Implementation
// ============================================================================

#include "NotebookIndex.h"

#include "BundleAssets.h"
#include "BundleSave.h"
#include "ContainerFile.h"
#include "DeviceStore.h"
#include "NotebookFile.h"
#include "NotebookHistory.h"
#include "NotebookLock.h"
#include "Page.h"

#include "../objects/LinkObject.h"
#include "../platform/BackgroundThread.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

namespace {

constexpr int kVersion = 2;
const QLatin1String kImages("assets/images/");

QStringList toStrings(const QJsonArray& array)
{
    QStringList list;
    for (const auto& value : array) {
        list.append(value.toString());
    }
    return list;
}

LinkOutlineEntry entryOf(const LinkObject& link)
{
    LinkOutlineEntry entry;
    entry.linkObjectId = link.id;
    entry.description = link.description;
    entry.iconColor = link.iconColor;
    entry.docPos = link.position;
    // A highlight describes itself with the text it is on, so only what the user
    // wrote counts.
    entry.hasContent = link.filledSlotCount() > 0 || link.descriptionUserEdited;
    entry.pinned = link.pinned;
    for (int i = 0; i < link.linkSlots.size(); ++i) {
        const LinkSlot& slot = link.linkSlots.at(i);
        if (slot.type == LinkSlot::Type::Markdown && !slot.markdownNoteId.isEmpty()) {
            entry.markdownSlots.append({i, slot.markdownNoteId});
        }
    }
    return entry;
}

QJsonObject linkToJson(const LinkOutlineEntry& link)
{
    QJsonObject json{{QStringLiteral("id"), link.linkObjectId},
                     {QStringLiteral("color"), link.iconColor.name(QColor::HexArgb)},
                     {QStringLiteral("x"), link.docPos.x()},
                     {QStringLiteral("y"), link.docPos.y()}};
    if (!link.description.isEmpty()) {
        json[QStringLiteral("text")] = link.description;
    }
    if (link.hasContent) {
        json[QStringLiteral("content")] = true;
    }
    if (link.pinned) {
        json[QStringLiteral("pinned")] = true;
    }
    QJsonArray notes;
    for (const LinkOutlineSlot& slot : link.markdownSlots) {
        notes.append(QJsonArray{slot.slotIndex, slot.noteId});
    }
    if (!notes.isEmpty()) {
        json[QStringLiteral("notes")] = notes;
    }
    return json;
}

LinkOutlineEntry linkFromJson(const QJsonObject& json)
{
    LinkOutlineEntry link;
    link.linkObjectId = json.value(QLatin1String("id")).toString();
    link.iconColor = QColor(json.value(QLatin1String("color")).toString());
    link.docPos = {json.value(QLatin1String("x")).toDouble(), json.value(QLatin1String("y")).toDouble()};
    link.description = json.value(QLatin1String("text")).toString();
    link.hasContent = json.value(QLatin1String("content")).toBool();
    link.pinned = json.value(QLatin1String("pinned")).toBool();
    const QJsonArray notes = json.value(QLatin1String("notes")).toArray();
    for (const auto& note : notes) {
        const QJsonArray slot = note.toArray();
        link.markdownSlots.append({slot.at(0).toInt(), slot.at(1).toString()});
    }
    return link;
}

} // namespace

// ============================================================================
// NotebookIndex
// ============================================================================

NotebookIndex::Stamp NotebookIndex::Stamp::of(const QString& path)
{
    const QFileInfo info(path);
    return info.exists() ? Stamp{info.lastModified().toMSecsSinceEpoch(), info.size()} : Stamp();
}

NotebookIndex::Content NotebookIndex::Content::of(const Page& page, bool isTile)
{
    Content content;
    content.files = page.assets();
    for (const auto& object : page.objects) {
        if (const auto* link = dynamic_cast<const LinkObject*>(object.get())) {
            content.links.append(entryOf(*link));
        }
    }
    if (isTile) {
        content.reach = TileReach::of(page);
    }
    if (page.isBookmarked) {
        content.bookmark = page.bookmarkLabel.isNull() ? QStringLiteral("") : page.bookmarkLabel;
    }
    return content;
}

NotebookIndex::Content NotebookIndex::Content::of(const QJsonObject& json, bool isTile)
{
    Content content;
    content.files = BundleAssets::of(json);
    const QJsonArray objects = json.value(QLatin1String("objects")).toArray();
    for (const auto& value : objects) {
        const QJsonObject object = value.toObject();
        if (object.value(QLatin1String("type")).toString() == QLatin1String("link")) {
            LinkObject link;
            link.loadFromJson(object);
            content.links.append(entryOf(link));
        }
    }
    if (isTile) {
        content.reach = TileReach::of(json);
    }
    if (json.value(QLatin1String("isBookmarked")).toBool()) {
        content.bookmark = json.value(QLatin1String("bookmarkLabel")).toString(QStringLiteral(""));
    }
    return content;
}

void NotebookIndex::set(const QString& key, const Stamp& stamp, const Content& content)
{
    m_stamps.insert(key, stamp);
    if (content.isEmpty()) {
        m_contents.remove(key);
    } else {
        m_contents.insert(key, content);
    }
}

void NotebookIndex::remove(const QString& key)
{
    m_stamps.remove(key);
    m_contents.remove(key);
}

QByteArray NotebookIndex::toData() const
{
    QJsonObject containers;
    for (auto it = m_stamps.cbegin(); it != m_stamps.cend(); ++it) {
        QJsonArray entry{it->time, it->size};
        if (const auto found = m_contents.constFind(it.key()); found != m_contents.cend()) {
            const Content& content = *found;
            QJsonObject json;
            if (!content.files.isEmpty()) {
                json[QStringLiteral("files")] = QJsonArray::fromStringList(content.files);
            }
            QJsonArray links;
            for (const LinkOutlineEntry& link : content.links) {
                links.append(linkToJson(link));
            }
            if (!links.isEmpty()) {
                json[QStringLiteral("links")] = links;
            }
            if (!content.reach.isNull()) {
                json[QStringLiteral("reach")] = content.reach.toJson();
            }
            if (!content.bookmark.isNull()) {
                json[QStringLiteral("bookmark")] = content.bookmark;
            }
            entry.append(json);
        }
        containers.insert(it.key(), entry);
    }
    return QJsonDocument(QJsonObject{{QStringLiteral("version"), kVersion},
                                     {QStringLiteral("containers"), containers}})
        .toJson(QJsonDocument::Compact);
}

NotebookIndex NotebookIndex::fromData(const QByteArray& data)
{
    NotebookIndex index;
    const QJsonObject json = QJsonDocument::fromJson(data).object();
    if (json.value(QLatin1String("version")).toInt() != kVersion) {
        return index;
    }
    const QJsonObject containers = json.value(QLatin1String("containers")).toObject();
    for (auto it = containers.begin(); it != containers.end(); ++it) {
        const QJsonArray entry = it.value().toArray();
        Content content;
        if (entry.size() > 2) {
            const QJsonObject details = entry.at(2).toObject();
            content.files = toStrings(details.value(QLatin1String("files")).toArray());
            const QJsonArray links = details.value(QLatin1String("links")).toArray();
            for (const auto& link : links) {
                content.links.append(linkFromJson(link.toObject()));
            }
            content.reach = TileReach::Span::fromJson(details.value(QLatin1String("reach")).toArray());
            content.bookmark = details.value(QLatin1String("bookmark")).toString();
        }
        index.set(it.key(), {entry.at(0).toInteger(), entry.at(1).toInteger(-1)}, content);
    }
    return index;
}

// ============================================================================
// IndexCheck
// ============================================================================

void IndexCheck::run(const std::atomic_bool& cancelled)
{
    complete = allSeen = false;
    unusedImages = false;
    const bool wasKnown = isKnown;
    if (!isKnown && !notebookId.isEmpty()) {
        index = NotebookIndex::fromData(DeviceStore::index(notebookId, bundlePath));
    }
    // Files of a save that was interrupted, and can't be completed right now
    const bool unfinished = QFileInfo::exists(bundlePath + QLatin1Char('/') + QLatin1String(BundleSave::kFolder));
    bool readable = true;
    bool intact = !unfinished;
    bool changed = wasKnown;

    NotebookIndex current;
    for (const bool isTile : {false, true}) {
        const QString folder = isTile ? QStringLiteral("tiles/") : QStringLiteral("pages/");
        QDirIterator files(bundlePath + QLatin1Char('/') + folder, QDir::Files);
        while (files.hasNext()) {
            if (cancelled) {
                return;
            }
            files.next();
            const QString name = files.fileName();
            const QString key = name.chopped(std::min<qsizetype>(name.size(), 5));
            // Not the results of the text recognition, and nothing hidden
            if (!name.endsWith(QLatin1String(".json")) || key.contains(QLatin1Char('.'))) {
                continue;
            }
            // Before it is read: if it changes meanwhile, it is read again next time
            const QFileInfo info = files.fileInfo();
            const NotebookIndex::Stamp stamp{info.lastModified().toMSecsSinceEpoch(), info.size()};
            if (!unfinished && index.stamp(key) == stamp) {
                current.set(key, stamp, index.content(key));
                continue;
            }
            changed = true;
            QFile file(unfinished ? BundleSave::currentPath(bundlePath, folder + name) : info.filePath());
            if (!file.open(QIODevice::ReadOnly)) {
                readable = readable && !file.exists();  // in use: next time
                intact = false;
                continue;
            }
            bool ok = false;
            const QJsonObject json = ContainerFile::withoutStrokes(file.readAll(), ok);
            intact = intact && ok;
            if (ok) {
                current.set(key, stamp, NotebookIndex::Content::of(json, isTile));
            }
        }
    }
    changed = changed || current.size() != index.size();
    index = current;

    // After the pages: an image that a page got in between is in use
    QSet<QString> used;
    for (const NotebookIndex::Content& content : index.contents()) {
        used.unite(QSet<QString>(content.files.cbegin(), content.files.cend()));
    }
    QDirIterator images(bundlePath + QLatin1Char('/') + kImages, QDir::Files);
    while (images.hasNext() && !unusedImages) {
        images.next();
        unusedImages = !used.contains(kImages + images.fileName());
    }
    if (cancelled) {
        return;
    }
    if (changed && !unfinished && !notebookId.isEmpty() && QFileInfo::exists(bundlePath)) {
        DeviceStore::saveIndex(notebookId, bundlePath, index.toData());
    }
    allSeen = readable;
    complete = readable && intact;
}

// ============================================================================
// IndexCleanup
// ============================================================================

void IndexCleanup::run(const std::atomic_bool& cancelled)
{
    deleted = 0;
    check.run(cancelled);
    if (!mayDelete || cancelled || !check.complete || !check.unusedImages) {
        return;
    }
    // Pages in the list without a file: perhaps a sync program has yet to bring it
    const NotebookFile::Contents main = NotebookFile::read(check.bundlePath);
    if (!main.ok() || main.old) {
        return;
    }
    for (const char* list : {"pages", "tiles"}) {
        const QJsonArray entries = main.json.value(QLatin1String(list)).toArray();
        for (const auto& value : entries) {
            const QJsonObject entry = value.toObject();
            // PDF pages nothing was added to have none
            if (!entry.contains(QLatin1String("pdf_page"))
                && !check.index.stamp(entry.value(QLatin1String("id")).toString()).exists()) {
                return;
            }
        }
    }
    for (const NotebookIndex::Content& content : check.index.contents()) {
        inUse.unite(QSet<QString>(content.files.cbegin(), content.files.cend()));
    }
    const QStringList listed = BundleAssets::listed(main.json);
    inUse.unite(QSet<QString>(listed.cbegin(), listed.cend()));

    // Damaged files that were set aside may be repaired one day, with their images
    std::vector<QByteArray> setAside;
    QDirIterator aside(check.bundlePath + QStringLiteral("/tiles"), {QStringLiteral("*.unreadable-*")}, QDir::Files);
    while (aside.hasNext()) {
        QFile file(aside.next());
        if (!file.open(QIODevice::ReadOnly)) {
            return;
        }
        setAside.push_back(file.readAll());
    }

    // Only images: what is in other folders of a newer version is for that one to
    // clean up.
    const QDir folder(check.bundlePath + QLatin1Char('/') + kImages);
    const QStringList images = folder.entryList(QDir::Files);
    // Earlier versions of a page may still need them
    std::optional<NotebookHistory> history;
    if (!check.notebookId.isEmpty()) {
        history.emplace(check.notebookId, check.bundlePath);
    }
    for (const QString& image : images) {
        if (cancelled) {
            return;
        }
        const QByteArray name = image.toUtf8();
        if (!inUse.contains(kImages + image)
            && std::none_of(setAside.cbegin(), setAside.cend(),
                            [&](const QByteArray& data) { return data.contains(name); })
            && (!history || history->keep(kImages + image))
            && QFile::remove(folder.filePath(image))) {
            ++deleted;
        }
    }
}

// ============================================================================
// IndexWork
// ============================================================================

namespace {

struct Work {
    QString place;
    std::shared_ptr<std::atomic_bool> cancelled;
    std::unique_ptr<QThread> thread;
};

QMutex s_workMutex;
std::vector<Work> s_work;

QString placeOf(const QString& bundlePath)
{
    return QDir::cleanPath(QFileInfo(bundlePath).absoluteFilePath());
}

/// Waits for those that @p which picks.
template <typename Which>
void waitFor(Which which, bool cancel)
{
    std::vector<Work> waiting;
    {
        const QMutexLocker lock(&s_workMutex);
        for (auto it = s_work.begin(); it != s_work.end();) {
            if (which(*it)) {
                waiting.push_back(std::move(*it));
                it = s_work.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (const Work& work : waiting) {
        if (cancel) {
            *work.cancelled = true;
        }
    }
    for (const Work& work : waiting) {
        work.thread->wait();
    }
}

} // namespace

void IndexWork::start(const QString& bundlePath, std::function<void(const std::atomic_bool&)> work)
{
    // However the app ends: a thread mustn't outlive it
    static const bool once = [] {
        qAddPostRoutine(finish);
        return true;
    }();
    Q_UNUSED(once)
    // Of the same notebook, and those that are done
    stop(bundlePath);
    waitFor([](const Work& other) { return other.thread->isFinished(); }, false);

    const NotebookLock::Held held = NotebookLock::take(bundlePath);
    if (!held) {
        return;  // it is being merged
    }
    Work entry;
    entry.place = placeOf(bundlePath);
    entry.cancelled = std::make_shared<std::atomic_bool>(false);
    entry.thread.reset(QThread::create([work = std::move(work), cancelled = entry.cancelled, held] {
        BackgroundThread::giveWay();
        work(*cancelled);
    }));
    entry.thread->start(QThread::LowPriority);
    const QMutexLocker lock(&s_workMutex);
    s_work.push_back(std::move(entry));
}

void IndexWork::stop(const QString& bundlePath)
{
    if (bundlePath.isEmpty()) {
        return;
    }
    const QString place = placeOf(bundlePath);
    waitFor([&](const Work& work) { return work.place == place; }, true);
}

void IndexWork::finish()
{
    waitFor([](const Work&) { return true; }, false);
}
