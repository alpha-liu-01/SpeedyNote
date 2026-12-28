// ============================================================================
// NotebookMerge - Implementation
// ============================================================================

#include "NotebookMerge.h"

#include "ConflictFiles.h"
#include "ContainerMerge.h"
#include "MergeRules.h"

#include "../core/BundleSave.h"
#include "../core/ContainerFile.h"
#include "../core/MarkdownNote.h"
#include "../core/NotebookFile.h"
#include "../core/NotebookHistory.h"
#include "../core/TileReach.h"
#include "../core/UnknownFields.h"

#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

#include <array>
#include <cmath>
#include <map>
#include <memory>

namespace Merge {

namespace {

const QString kMain = QString::fromLatin1(NotebookFile::kName);
const QString kId = QStringLiteral("id");
const QString kJson = QStringLiteral(".json");
const QString kOcr = QStringLiteral(".ocr.json");
constexpr int kTileSize = 1024;

std::optional<QByteArray> readFile(const QString& path)
{
    QFile file(path);
    if (path.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

QByteArray compact(const QJsonObject& json)
{
    return QJsonDocument(json).toJson(QJsonDocument::Compact);
}

QString shortHash(const QByteArray& data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex().left(12));
}

QString idOf(const QJsonValue& value)
{
    return value.toObject().value(kId).toString();
}

/// The objects of a list, by id, and their order.
struct Entries {
    QStringList order;
    QHash<QString, QJsonObject> all;

    explicit Entries(const QJsonValue& list = {})
    {
        const QJsonArray array = list.toArray();
        for (const auto& value : array) {
            const QString id = idOf(value);
            if (!id.isEmpty() && !all.contains(id)) {
                order.append(id);
                all.insert(id, value.toObject());
            }
        }
    }
    bool has(const QString& id) const { return all.contains(id); }
};

ChangeStamp deletionIn(const QJsonObject& entry)
{
    return {entry.value(QLatin1String("deleted_by")).toString(), entry.value(QLatin1String("deleted_at")).toString()};
}

/// The order with those that were deleted, each after what it followed (@p where).
/// Without them, what was added next to one would go elsewhere if another copy still
/// has it.
QStringList withGone(QStringList order, const Entries& gone, const char* where)
{
    QStringList left = gone.order;
    std::sort(left.begin(), left.end(), [&](const QString& a, const QString& b) {
        return deletionIn(gone.all.value(b)) < deletionIn(gone.all.value(a));  // the last one first
    });
    QSet<QString> there(order.cbegin(), order.cend());
    for (bool more = true; more;) {
        more = false;
        for (auto it = left.begin(); it != left.end();) {
            const QString after = gone.all.value(*it).value(QLatin1String(where)).toString();
            if (there.contains(*it)) {
                it = left.erase(it);
            } else if (after.isEmpty() || there.contains(after)) {
                order.insert(after.isEmpty() ? 0 : order.indexOf(after) + 1, *it);
                there.insert(*it);
                it = left.erase(it);
                more = true;
                break;
            } else {
                ++it;
            }
        }
    }
    return order;
}

/// What @p other has as well
QStringList sharedOf(const QStringList& ids, const QStringList& other)
{
    const QSet<QString> there(other.cbegin(), other.cend());
    QStringList shared;
    std::copy_if(ids.cbegin(), ids.cend(), std::back_inserter(shared), [&](const QString& id) { return there.contains(id); });
    return shared;
}

QStringList unionOf(const QStringList& a, const QStringList& b)
{
    QStringList all = a + b;
    all.sort();
    all.removeDuplicates();
    return all;
}

bool tilePlace(const QString& id, int& x, int& y)
{
    const QStringList parts = id.split(QLatin1Char(','));
    bool okX = false, okY = false;
    x = parts.value(0).toInt(&okX);
    y = parts.value(1).toInt(&okY);
    return okX && okY && parts.size() == 2;
}

class Merger {
public:
    Merger(const Copy& mine, const Copy& theirs, const Earlier& earlier)
        : m_copies{&mine, &theirs}, m_earlier(earlier)
    {
    }

    Result run()
    {
        if (!readMain()) {
            return m_result;
        }
        if (m_canvas) {
            chooseLayers();
            for (const QString& id : tiles()) {
                process(QStringLiteral("tiles/") + id);
            }
        } else {
            choosePages();
            for (const QString& id : std::as_const(m_pages)) {
                process(QStringLiteral("pages/") + id);
            }
            for (const QString& id : unlisted()) {
                process(QStringLiteral("pages/") + id);
            }
        }
        if (m_canvas) {
            needLayersOfSame();
        }
        singleObjects();
        notesOfDeleted();
        if (m_canvas) {
            fitJoints();
        }
        mergePdfs();
        writeMain();
        writeContainers();
        otherFiles();
        return m_result;
    }

private:
    // ===== What is there =====

    /// A page or tile. [0] is mine, [1] theirs.
    struct Container {
        QString stem;
        std::optional<QByteArray> data[2];
        QJsonObject header[2];          ///< All but the layers
        bool identical = false;
        int taken = -1;                 ///< Whose it is, unless there is a file
        std::optional<File> file;       ///< Has something of both
        int ocrFrom = 0;

        QString id() const { return stem.section(QLatin1Char('/'), 1); }
    };

    std::optional<QByteArray> read(int copy, const QString& file) const
    {
        return readFile(m_copies[copy]->files.value(file));
    }

    bool fail(Result::Error error)
    {
        m_result.error = error;
        return false;
    }

    bool readMain()
    {
        QJsonObject json[2];
        for (const int copy : {0, 1}) {
            m_mainData[copy] = read(copy, kMain).value_or(QByteArray());
            json[copy] = QJsonDocument::fromJson(m_mainData[copy]).object();
            if (json[copy].isEmpty()) {
                return fail(m_copies[copy]->files.contains(QLatin1String(NotebookFile::kOldName))
                                && !m_copies[copy]->files.contains(kMain)
                            ? Result::Error::OldFormat : Result::Error::NotANotebook);
            }
            const auto knowsAll = [&](const char* field) {
                const QJsonArray names = json[copy].value(QLatin1String(field)).toArray();
                return std::all_of(names.begin(), names.end(),
                                   [](const QJsonValue& name) { return NotebookFile::knowsFeature(name.toString()); });
            };
            if (json[copy].value(QLatin1String("format")).toInt() != NotebookFile::kFormat
                || json[copy].value(QLatin1String("draft")).toInt(INT_MAX) > NotebookFile::kDraft
                || !knowsAll("needs_to_open") || !knowsAll("needs_to_edit")) {
                return fail(Result::Error::TooNew);
            }
        }
        if (json[0].value(kId) != json[1].value(kId) || json[0].value(QLatin1String("mode")) != json[1].value(QLatin1String("mode"))) {
            return fail(Result::Error::OtherNotebook);
        }
        m_canvas = json[0].value(QLatin1String("mode")).toString() == QLatin1String("edgeless");
        m_main.reset(new Pair(json[0], json[1], earlier(kMain, json[0], json[1])));
        for (const int side : {0, 1}) {
            const QJsonObject deleted = main(side).value(QLatin1String("deleted")).toObject();
            const QLatin1String things(m_canvas ? "tiles" : "pages");
            m_entries[side] = Entries(main(side).value(things));
            m_gone[side] = Entries(deleted.value(things));
            m_layers[side] = Entries(main(side).value(QLatin1String("layers")));
            m_goneLayers[side] = Entries(deleted.value(QLatin1String("layers")));
        }
        if (!m_canvas) {
            listChangedSinceDeleted();
        }
        return true;
    }

    /// Pages in no list, because one of them was deleted before anybody there knew of its last
    /// change. That change may come later than the lists, as a single file. The page is back then.
    void listChangedSinceDeleted()
    {
        for (const QString& id : unionOf(m_gone[0].order, m_gone[1].order)) {
            if (m_entries[0].has(id) || m_entries[1].has(id)) {
                continue;
            }
            const QString file = QStringLiteral("pages/") + id + kJson;
            for (const int side : {0, 1}) {
                bool ok = false;
                const std::optional<QByteArray> data = read(copyOf(side), file);
                const QJsonObject json = data ? ContainerFile::withoutStrokes(*data, ok) : QJsonObject();
                const ChangeStamp last = Revision::read(json).stamp();
                if (!ok || last.isNull() || json.value(QLatin1String("uuid")).toString() != id || isKnownAsDeleted(id, last)) {
                    continue;
                }
                QJsonObject entry{{kId, id}, {QStringLiteral("width"), json.value(QLatin1String("width"))},
                                  {QStringLiteral("height"), json.value(QLatin1String("height"))}};
                if (const int page = json.value(QLatin1String("pdfPageNumber")).toInt(-1);
                    page >= 0 && json.value(QLatin1String("backgroundType")).toInt() == 1) {
                    entry[QStringLiteral("pdf_page")] = page;
                    entry[QStringLiteral("has_file")] = true;
                    if (const QString pdf = json.value(QLatin1String("pdfSourceId")).toString(); !pdf.isEmpty()) {
                        entry[QStringLiteral("pdf")] = pdf;
                    }
                }
                const Entries& gone = m_gone[side].has(id) ? m_gone[side] : m_gone[1 - side];
                const QString after = gone.all.value(id).value(QLatin1String("after")).toString();
                QStringList& order = m_entries[side].order;
                const qsizetype at = order.indexOf(after);
                order.insert(after.isEmpty() ? 0 : at < 0 ? order.size() : at + 1, id);
                m_entries[side].all.insert(id, entry);
                m_changedSince.insert(id);
            }
        }
    }

    /// Whether somebody deleted this version of a page, or a later one.
    bool isKnownAsDeleted(const QString& id, const ChangeStamp& version) const
    {
        return std::any_of(std::begin(m_gone), std::end(m_gone), [&](const Entries& gone) {
            const QJsonValue known = gone.all.value(id).value(QLatin1String(Revision::kKnown));
            Revision deleted;
            deleted.known = Revision::rowsFrom(known.toArray());
            // Without `known` nobody can tell
            return gone.has(id) && (!known.isArray() || deleted.knows(version));
        });
    }

    std::optional<QJsonObject> earlier(const QString& file, const QJsonObject& a, const QJsonObject& b) const
    {
        if (m_earlier && a != b) {
            if (const std::optional<QByteArray> data = m_earlier(file, Revision::read(a), Revision::read(b))) {
                return QJsonDocument::fromJson(*data).object();
            }
        }
        return {};
    }

    /// The main files by age, see Pair. Not mine and theirs: that is copyOf().
    const QJsonObject& main(int side) const { return m_main->json(side); }
    int copyOf(int side) const { return m_main->swapped() ? 1 - side : side; }

    // ===== Pages =====

    /// The revision of a page's file, in one of the main files' copies.
    Revision revisionOf(int side, const QString& stem) const
    {
        bool ok = false;
        const std::optional<QByteArray> data = read(copyOf(side), stem + kJson);
        return data ? Revision::read(ContainerFile::withoutStrokes(*data, ok)) : Revision();
    }

    /// Whether a page stays that only one of them has.
    bool pageStays(int side, const QString& id)
    {
        const int other = 1 - side;
        const QString stem = QStringLiteral("pages/") + id;
        if (m_changedSince.contains(id)) {
            ++m_result.report.keptPages;
            return true;
        }
        const auto unchangedSince = [&](const QString& time) {
            return revisionOf(side, stem).at <= time;
        };
        if (m_gone[other].has(id)) {
            const QJsonObject note = m_gone[other].all.value(id);
            if ((side == 1 && m_main->newerKnowsAll()) || m_main->knows(side, deletionIn(note))) {
                return true;  // brought back
            }
            const ChangeStamp last = revisionOf(side, stem).stamp();
            Revision deleted;
            deleted.known = Revision::rowsFrom(note.value(QLatin1String(Revision::kKnown)).toArray());
            if (last.isNull() || deleted.knows(last)) {
                return false;
            }
            ++m_result.report.keptPages;
            return true;
        }
        // Without a note it is new, or was deleted long ago
        if (m_main->base() && Entries(m_main->base()->value(QLatin1String("pages"))).has(id)) {
            return !unchangedSince(Revision::read(*m_main->base()).at);
        }
        if (side == 0 && m_main->newerKnowsAll()) {
            if (unchangedSince(m_main->revision(0).at)) {
                return false;
            }
            ++m_result.report.maybeBack;
            return true;
        }
        m_result.report.maybeBack += m_main->longApart();
        return true;
    }

    void choosePages()
    {
        QSet<QString> stay;
        for (const int side : {0, 1}) {
            for (const QString& id : std::as_const(m_entries[side].order)) {
                if (m_entries[1 - side].has(id) || pageStays(side, id)) {
                    stay.insert(id);
                }
            }
        }
        if (stay.isEmpty()) {  // each has deleted what the other one kept
            const QStringList all = unionOf(m_entries[0].order, m_entries[1].order);
            if (!all.isEmpty()) {
                stay.insert(all.first());
            }
        }
        QStringList orders[2], shared[2];
        for (const int side : {0, 1}) {
            orders[side] = withGone(m_entries[side].order, m_gone[side], "after");
        }
        for (const int side : {0, 1}) {
            shared[side] = sharedOf(orders[side], orders[1 - side]);
        }
        int leading = 1;
        if (shared[0] != shared[1]) {
            const auto asBefore = [&](int side) {
                if (!m_main->base()) {
                    return false;
                }
                const Entries before(m_main->base()->value(QLatin1String("pages")));
                QStringList was, is;
                for (const QString& id : before.order) {
                    if (shared[0].contains(id)) was.append(id);
                }
                for (const QString& id : std::as_const(shared[side])) {
                    if (before.has(id)) is.append(id);
                }
                return was == is;
            };
            const QString key = QStringLiteral("pages");
            const Choice choice = m_main->pick(m_main->changed(0, key), m_main->changed(1, key), asBefore(0), asBefore(1));
            leading = choice.side;
            // Only what is still there is worth a word
            QStringList shown[2];
            for (const int side : {0, 1}) {
                for (const QString& id : std::as_const(shared[side])) {
                    if (stay.contains(id)) shown[side].append(id);
                }
            }
            m_result.report.orderChosen = choice.conflict && shown[0] != shown[1];
        }
        // New pages in the same place: in the order in which they were made
        QHash<QString, QString> made;
        m_allPages = mergeOrder(orders[0], orders[1], leading == 1, [&](const QString& id) {
            if (id.isEmpty()) {
                return QString();
            }
            auto it = made.find(id);
            if (it == made.end()) {
                Revision revision;
                for (int side = 1; side >= 0 && revision.number == 0; --side) {
                    revision = revisionOf(side, QStringLiteral("pages/") + id);
                }
                it = made.insert(id, (revision.known.isEmpty() ? revision.at : revision.known.first().from) + id);
            }
            return it.value();
        });
        std::copy_if(m_allPages.cbegin(), m_allPages.cend(), std::back_inserter(m_pages), [&](const QString& id) { return stay.contains(id); });
    }

    // ===== The layers of a canvas =====

    bool hasLayer(const QString& id) const { return m_present.contains(id); }

    void chooseLayers()
    {
        for (const int side : {0, 1}) {
            const int other = 1 - side;
            for (const QString& id : std::as_const(m_layers[side].order)) {
                bool stays = m_layers[other].has(id);
                if (!stays && m_goneLayers[other].has(id)) {
                    stays = (side == 1 && m_main->newerKnowsAll())
                        || m_main->knows(side, deletionIn(m_goneLayers[other].all.value(id)));
                } else if (!stays) {
                    stays = true;  // these notes are kept for good, so it is new
                }
                if (stays) {
                    m_present.insert(id);
                }
            }
        }
        QStringList orders[2];
        for (const int side : {0, 1}) {
            orders[side] = withGone(m_layers[side].order, m_goneLayers[side], "below");
        }
        const QString key = QStringLiteral("layers");
        const int leading = sharedOf(orders[0], orders[1]) == sharedOf(orders[1], orders[0]) ? 1
            : m_main->pick(m_main->changed(0, key), m_main->changed(1, key), false, false).side;
        m_layerOrder = mergeOrder(orders[0], orders[1], leading == 1, [](const QString& id) { return id; });

        m_canvasLayers.has = [this](const QString& id) { return hasLayer(id); };
        m_canvasLayers.into = [this](const QString& id) { return follow(id); };
        m_canvasLayers.need = [this](const QString& id) { m_needed.insert(id); };
        m_canvasLayers.position = [this](const QString& id) {
            const qsizetype at = m_layerOrder.indexOf(id);
            return at < 0 ? INT_MAX : int(at);
        };
    }

    /// Those that come back count only when all tiles were looked at, or the order of the
    /// tiles would matter.
    bool isLeft(const QString& id) const { return hasLayer(id) || (m_allNeeded && m_needed.contains(id)); }

    /// Which layers a deleted one was merged into. Each may have chosen another.
    QStringList mergedInto(const QString& id) const
    {
        QStringList ids;
        for (const int side : {1, 0}) {
            const QString into = m_goneLayers[side].all.value(id).value(QLatin1String("into")).toString();
            if (!into.isEmpty() && !ids.contains(into)) {
                ids.append(into);
            }
            if (side == 1 && m_main->newerKnowsAll() && m_goneLayers[1].has(id)) {
                break;
            }
        }
        return ids;
    }

    /// The next one on the shortest way from a deleted layer to one that is there. By the
    /// shortest, so that nobody walks in circles. Empty if there is no way.
    QString nextLayer(const QString& from) const
    {
        QHash<QString, QString> firstStep;
        QStringList reached{from};
        for (qsizetype i = 0; i < reached.size(); ++i) {
            const QString id = reached.at(i);
            const QStringList into = mergedInto(id);
            for (const QString& next : into) {
                if (reached.contains(next)) {
                    continue;
                }
                firstStep.insert(next, id == from ? next : firstStep.value(id));
                if (isLeft(next)) {
                    return firstStep.value(next);
                }
                reached.append(next);
            }
        }
        return {};
    }

    /// From a deleted layer to the one that has what was on it. If none of those is left,
    /// the one that is to come back: the same for all that were merged into each other.
    QString follow(const QString& from) const
    {
        QString id = from;
        while (!isLeft(id)) {
            const QString next = nextLayer(id);
            if (next.isEmpty()) {
                break;
            }
            id = next;
        }
        if (id != from || isLeft(id) || mergedInto(from).isEmpty()) {
            return id;
        }
        QStringList all{from};
        for (qsizetype i = 0; i < all.size(); ++i) {
            const QStringList into = mergedInto(all.at(i));
            for (const QString& next : into) {
                if (!all.contains(next)) {
                    all.append(next);
                }
            }
        }
        std::sort(all.begin(), all.end());
        const auto known = std::find_if(all.cbegin(), all.cend(), [this](const QString& one) {
            return m_layers[0].has(one) || m_layers[1].has(one);
        });
        return known == all.cend() ? from : *known;
    }

    /// Whether what is on a layer can be seen in one of the two notebooks.
    bool showsLayer(int side, QString id) const
    {
        for (qsizetype i = 0; i <= m_goneLayers[side].order.size(); ++i) {
            if (m_layers[side].has(id)) {
                return true;
            }
            id = m_goneLayers[side].all.value(id).value(QLatin1String("into")).toString();
        }
        return false;
    }

    /// Tiles that are the same in both weren't looked at so far. What is on them can be
    /// seen in both notebooks, on different layers, of which none may be left.
    void needLayersOfSame()
    {
        QStringList lost;
        for (const Entries& gone : m_goneLayers) {
            for (const QString& id : gone.order) {
                if (!lost.contains(id) && !hasLayer(id) && nextLayer(id).isEmpty() && showsLayer(0, id) && showsLayer(1, id)) {
                    lost.append(id);
                }
            }
        }
        if (lost.isEmpty()) {
            return;
        }
        QStringList needed;
        for (const Container& c : std::as_const(m_containers)) {
            if (!c.identical || c.file) {
                continue;
            }
            const QByteArray data = read(0, c.stem + kJson).value_or(QByteArray());
            if (std::none_of(lost.cbegin(), lost.cend(), [&](const QString& id) { return data.contains(id.toUtf8()); })) {
                continue;
            }
            const QJsonArray layers = QJsonDocument::fromJson(data).object().value(QLatin1String("layers")).toArray();
            for (const auto& value : layers) {
                if (lost.contains(idOf(value)) && !value.toObject().value(QLatin1String("strokes")).toArray().isEmpty()) {
                    needed.append(follow(idOf(value)));
                }
            }
        }
        for (const QString& id : std::as_const(needed)) {
            m_needed.insert(id);
        }
    }

    // ===== Pages and tiles =====

    QStringList tiles() const
    {
        QStringList ids = m_entries[0].order + m_entries[1].order;
        const QLatin1String folder("tiles/");
        for (const Copy* copy : m_copies) {
            for (auto it = copy->files.lowerBound(folder); it != copy->files.cend() && it.key().startsWith(folder); ++it) {
                if (it.key().endsWith(kJson) && !it.key().endsWith(kOcr)) {
                    ids.append(it.key().mid(folder.size()).chopped(kJson.size()));
                }
            }
        }
        return unionOf(ids, {});
    }

    /// Pages that both have, but none has in its list: that comes later.
    QStringList unlisted() const
    {
        QStringList ids;
        const QLatin1String folder("pages/");
        const QMap<QString, QString>& mine = m_copies[0]->files;
        for (auto it = mine.lowerBound(folder); it != mine.cend() && it.key().startsWith(folder); ++it) {
            const QString id = it.key().mid(folder.size()).chopped(kJson.size());
            if (it.key().endsWith(kJson) && !it.key().endsWith(kOcr) && !m_entries[0].has(id) && !m_entries[1].has(id)
                && !m_gone[0].has(id) && !m_gone[1].has(id) && m_copies[1]->files.contains(it.key())) {
                ids.append(id);
            }
        }
        return ids;
    }

    void process(const QString& stem)
    {
        const QString file = stem + kJson;
        const QString paths[2] = {m_copies[0]->files.value(file), m_copies[1]->files.value(file)};
        Container c;
        c.stem = stem;
        if (paths[0] == paths[1]) {
            c.identical = true;  // that also means: there is none
            c.taken = 0;
            m_containers.insert(stem, c);
            return;
        }
        for (const int copy : {0, 1}) {
            c.data[copy] = readFile(paths[copy]);
        }
        if (c.data[0] == c.data[1]) {
            c.identical = true;
            c.taken = 0;
            m_containers.insert(stem, c);
            return;
        }
        for (const int copy : {0, 1}) {
            bool ok = true;
            if (c.data[copy]) {
                c.header[copy] = ContainerFile::withoutStrokes(*c.data[copy], ok);
            }
            if (!ok) {
                c.data[copy].reset();
                m_result.report.damaged.append(paths[copy]);
            }
        }
        if (!c.data[0] || !c.data[1]) {
            // The other one hasn't got it yet, or never had it
            c.taken = c.data[0] ? 0 : 1;
            if (!c.data[c.taken]) {
                return;  // both are damaged: they stay as they are
            }
        } else {
            switch (relation(Revision::read(c.header[0]), Revision::read(c.header[1]))) {
            case Relation::Same:  // written in another way
                c.taken = *c.data[0] < *c.data[1] ? 0 : 1;
                break;
            case Relation::First:
                c.taken = 0;
                break;
            case Relation::Second:
                c.taken = 1;
                break;
            case Relation::Concurrent: {
                const QJsonObject a = QJsonDocument::fromJson(*c.data[0]).object();
                const QJsonObject b = QJsonDocument::fromJson(*c.data[1]).object();
                const Pair pair(a, b, earlier(file, a, b));
                Counts counts;
                c.file = mergeContainer(pair, m_canvas ? &m_canvasLayers : nullptr, counts);
                c.ocrFrom = pair.swapped() ? 0 : 1;
                m_result.report.conflictCopies += counts.conflictCopies;
                m_result.report.maybeBack += counts.maybeBack;
                ++m_result.report.merged;
                break;
            }
            }
        }
        if (!c.file) {
            c.ocrFrom = c.taken;
            if (m_canvas) {
                needLayersOf(*c.data[c.taken]);
            }
        }
        m_containers.insert(stem, c);
    }

    /// Something was drawn on a layer that the other one has deleted.
    void needLayersOf(const QByteArray& data)
    {
        bool any = false;
        for (const Entries& gone : m_goneLayers) {
            for (const QString& id : gone.order) {
                any = any || (!hasLayer(id) && data.contains(id.toUtf8()));
            }
        }
        if (!any) {
            return;
        }
        const QJsonArray layers = QJsonDocument::fromJson(data).object().value(QLatin1String("layers")).toArray();
        for (const auto& value : layers) {
            const QString id = follow(idOf(value));
            if (!hasLayer(id) && !value.toObject().value(QLatin1String("strokes")).toArray().isEmpty()) {
                m_needed.insert(id);
            }
        }
    }

    /// What is in it now, without the layers unless there is a file.
    QJsonObject contentOf(const Container& c) const
    {
        if (c.file) {
            return c.file->json;
        }
        if (c.identical) {
            bool ok = false;
            const std::optional<QByteArray> data = read(0, c.stem + kJson);
            return data ? ContainerFile::withoutStrokes(*data, ok) : QJsonObject();
        }
        return c.header[c.taken];
    }

    /// To change something in it.
    File& changing(Container& c)
    {
        if (!c.file) {
            if (c.identical) {
                for (const int copy : {0, 1}) {
                    c.data[copy] = read(copy, c.stem + kJson);
                }
            }
            const QJsonObject other = QJsonDocument::fromJson(c.data[1 - c.taken].value_or(QByteArray())).object();
            c.file = File::of(QJsonDocument::fromJson(c.data[c.taken].value_or(QByteArray())).object(), Revision::read(other));
        }
        return *c.file;
    }

    // ===== An object that both moved, to different pages or tiles =====

    /// Where one of the two has it, and what is noted about that.
    struct Place {
        Container* container = nullptr;
        QJsonObject object;
        ChangeStamp came;       ///< When it was put there
        ChangeStamp changed;    ///< When its content was changed, wherever it was then
        ChangeStamp resized;
        bool hasNews = false;   ///< The content was changed without the other one knowing
    };

    void singleObjects()
    {
        QHash<QString, QStringList> places;
        for (const Container& c : std::as_const(m_containers)) {
            if (!c.identical) {
                const QJsonArray objects = contentOf(c).value(QLatin1String("objects")).toArray();
                for (const auto& object : objects) {
                    places[idOf(object)].append(c.stem);
                }
            }
        }
        QStringList twice;
        for (auto it = places.cbegin(); it != places.cend(); ++it) {
            if (it->size() > 1 && !it.key().isEmpty()) {
                twice.append(it.key());
            }
        }
        // It may also have been elsewhere in between, and been changed there
        for (const Container& c : std::as_const(m_containers)) {
            for (const int copy : {0, 1}) {
                const auto here = Entries(c.header[copy].value(QLatin1String("objects"))).all;
                const auto changed = ChangeList::read(c.header[copy].value(QLatin1String("changed")).toArray());
                for (auto it = changed.cbegin(); it != changed.cend(); ++it) {
                    if (places.contains(it.key()) && !here.contains(it.key()) && !twice.contains(it.key())) {
                        twice.append(it.key());
                    }
                }
            }
        }
        if (twice.isEmpty()) {
            return;
        }
        twice.sort();
        for (const QString& id : std::as_const(twice)) {
            choosePlace(id, places.value(id));
        }
    }

    void choosePlace(const QString& id, QStringList stems)
    {
        stems.sort();
        QList<Place> places;
        for (const int copy : {0, 1}) {
            Place place;
            // Notes move along with it, so that one place where it is known is enough
            QList<std::pair<ChangeStamp, bool>> notes;
            for (Container& c : m_containers) {
                const QJsonObject& header = c.header[copy];
                if (header.isEmpty()) {
                    continue;
                }
                const auto changed = ChangeList::read(header.value(QLatin1String("changed")).toArray());
                if (const ChangeStamp stamp = changed.value(id); !stamp.isNull()) {
                    place.changed = std::max(place.changed, stamp);
                    const bool known = Revision::read(c.header[1 - copy]).knows(stamp);
                    const auto same = std::find_if(notes.begin(), notes.end(), [&](const auto& note) { return note.first == stamp; });
                    same == notes.end() ? void(notes.append({stamp, known})) : void(same->second = same->second || known);
                }
                if (!place.container && stems.contains(c.stem)) {
                    const QJsonObject object = Entries(header.value(QLatin1String("objects"))).all.value(id);
                    if (!object.isEmpty()) {
                        place.container = &c;
                        place.object = object;
                        place.came = changed.value(id + QStringLiteral("/place"));
                        place.resized = changed.value(id + QStringLiteral("/size"));
                    }
                }
            }
            place.hasNews = std::any_of(notes.cbegin(), notes.cend(), [](const auto& note) { return !note.second; });
            if (place.container) {
                places.append(place);
            }
        }
        if (places.isEmpty()) {
            return;
        }
        std::sort(places.begin(), places.end(), [](const Place& a, const Place& b) { return a.container->stem < b.container->stem; });
        const Place stays = *std::max_element(places.cbegin(), places.cend(), [](const Place& a, const Place& b) { return a.came < b.came; });
        const Place size = *std::max_element(places.cbegin(), places.cend(), [](const Place& a, const Place& b) { return a.resized < b.resized; });
        const Place says = *std::max_element(places.cbegin(), places.cend(), [](const Place& a, const Place& b) {
            return a.hasNews != b.hasNews ? b.hasNews : a.changed < b.changed;
        });

        QJsonObject object = stays.object;
        if (!says.changed.isNull()) {
            takePart(object, says.object, QString());
        }
        if (!size.resized.isNull()) {
            takePart(object, size.object, QStringLiteral("/size"));
        }
        QList<QJsonObject> copies;
        QSet<QString> needless;
        for (const Place& place : std::as_const(places)) {
            const bool isNews = place.hasNews && !(place.changed == says.changed);
            // Without the note from elsewhere, nobody could tell which one is the old text
            if (isNews || (says.hasNews && !place.hasNews)) {
                QJsonObject loser = place.object;
                takePart(loser, stays.object, QStringLiteral("/place"));
                if (const std::optional<QJsonObject> copy = conflictCopy(loser, object)) {
                    isNews ? copies.append(*copy) : void(needless.insert(idOf(*copy)));
                }
            }
        }
        for (const int copy : {0, 1}) {
            for (const QString& known : Entries(stays.container->header[copy].value(QLatin1String("objects"))).order) {
                needless.remove(known);
            }
        }
        if (!needless.isEmpty() && stays.container->file) {
            File& file = *stays.container->file;
            QJsonArray objects = file.json.value(QLatin1String("objects")).toArray();
            for (qsizetype i = objects.size() - 1; i >= 0; --i) {
                if (needless.contains(idOf(objects.at(i)))) {
                    objects.removeAt(i);
                }
            }
            m_result.report.conflictCopies -= int(file.json.value(QLatin1String("objects")).toArray().size() - objects.size());
            file.json[QStringLiteral("objects")] = objects;
        }
        for (const QString& stem : std::as_const(stems)) {
            Container& c = m_containers[stem];
            if (&c == stays.container) {
                continue;
            }
            File& file = changing(c);
            QJsonArray others;
            const QJsonArray objects = file.json.value(QLatin1String("objects")).toArray();
            for (const auto& other : objects) {
                if (idOf(other) != id) {
                    others.append(other);
                }
            }
            file.json[QStringLiteral("objects")] = others;
            if (others.isEmpty()) {
                file.json.remove(QStringLiteral("objects"));
            }
            file.changed.remove(id + QStringLiteral("/place"));
            file.changed.remove(id + QStringLiteral("/size"));
            stays.came.isNull() ? file.gone.append(id) : void(file.deleted.insert(id, stays.came));
            if (m_canvas) {
                settleTile(file.json);
            }
        }
        QList<std::pair<QString, ChangeStamp>> notes;
        for (const auto& [part, stamp] : {std::pair{"", says.changed}, {"/place", stays.came}, {"/size", size.resized}}) {
            if (!stamp.isNull()) {
                notes.append({id + QLatin1String(part), stamp});
            }
        }
        // Also what is noted has to be right: a third device decides by it
        const Container& now = *stays.container;
        const auto noted = now.file ? now.file->changed
                                    : ChangeList::read(contentOf(now).value(QLatin1String("changed")).toArray());
        const bool allNoted = std::all_of(notes.cbegin(), notes.cend(), [&](const auto& note) {
            return noted.value(note.first) == note.second;
        });
        if (allNoted && copies.isEmpty()
            && object == Entries(contentOf(now).value(QLatin1String("objects"))).all.value(id)) {
            return;
        }
        File& file = changing(*stays.container);
        QJsonArray objects = file.json.value(QLatin1String("objects")).toArray();
        QSet<QString> there;
        for (auto value : objects) {
            there.insert(idOf(value));
            if (idOf(value) == id) {
                value = object;
            }
        }
        for (const QJsonObject& copy : std::as_const(copies)) {
            if (!there.contains(idOf(copy)) && !file.deleted.contains(idOf(copy))) {
                there.insert(idOf(copy));
                objects.append(copy);
                ++m_result.report.conflictCopies;
            }
        }
        file.json[QStringLiteral("objects")] = objects;
        for (const auto& [name, stamp] : std::as_const(notes)) {
            file.changed.insert(name, stamp);
        }
    }

    /// One device has changed an object and then deleted it, the other one had moved it, so
    /// it is there as the other one has it. What the first one has changed isn't in it.
    void notesOfDeleted()
    {
        QSet<QString> of[2];
        for (const Container& c : std::as_const(m_containers)) {
            for (const int copy : {0, 1}) {
                const QJsonArray objects = c.header[copy].value(QLatin1String("objects")).toArray();
                for (const auto& object : objects) {
                    of[copy].insert(idOf(object));
                }
            }
        }
        for (Container& c : m_containers) {
            if (!c.file) {
                continue;
            }
            const auto there = Entries(c.file->json.value(QLatin1String("objects"))).all;
            for (const QString& id : c.file->changed.keys()) {
                if (there.contains(id) || of[0].contains(id) == of[1].contains(id)) {
                    continue;
                }
                const int has = of[0].contains(id) ? 0 : 1;
                const ChangeStamp stamp = ChangeList::read(c.header[has].value(QLatin1String("changed")).toArray()).value(id);
                stamp.isNull() ? void(c.file->changed.remove(id)) : void(c.file->changed.insert(id, stamp));
            }
        }
    }

    // ===== Strokes across tiles =====

    struct Joint {
        double points[4];  ///< The two that both pieces have, on the canvas
        QString color;
        double thickness = 0;

        bool fits(const Joint& o) const
        {
            for (int i = 0; i < 4; ++i) {
                if (std::abs(points[i] - o.points[i]) > 0.01) {
                    return false;
                }
            }
            return color == o.color && std::abs(thickness - o.thickness) < 1e-6;
        }
    };
    /// "<id> start" and "<id> end" -> where
    using Joints = QMultiHash<QString, Joint>;

    static Joint jointOf(const QJsonObject& stroke, bool start, int x, int y)
    {
        const QJsonArray points = stroke.value(QLatin1String("points")).toArray();
        const qsizetype first = start ? 0 : points.size() - 2;
        Joint joint{};
        for (int i = 0; i < 2; ++i) {
            const QJsonObject point = points.at(first + i).toObject();
            joint.points[2 * i] = point.value(QLatin1String("x")).toDouble() + double(x) * kTileSize;
            joint.points[2 * i + 1] = point.value(QLatin1String("y")).toDouble() + double(y) * kTileSize;
        }
        joint.color = stroke.value(QLatin1String("color")).toString();
        joint.thickness = stroke.value(QLatin1String("thickness")).toDouble();
        return joint;
    }

    static constexpr std::pair<const char*, bool> kEnds[] = {{"joint_start", true}, {"joint_end", false}};
    static QString jointKey(const QString& id, bool start) { return id + QLatin1String(start ? " start" : " end"); }

    const Joints& jointsIn(const QString& tile)
    {
        auto it = m_joints.find(tile);
        if (it != m_joints.end()) {
            return *it;
        }
        Joints joints;
        int x = 0, y = 0;
        const auto c = m_containers.constFind(QStringLiteral("tiles/") + tile);
        if (tilePlace(tile, x, y) && c != m_containers.cend()) {
            QJsonObject json;
            if (c->file) {
                json = c->file->json;
            } else {
                const std::optional<QByteArray> data = c->identical ? read(0, c->stem + kJson) : c->data[c->taken];
                if (data && data->contains("\"joint_")) {
                    json = QJsonDocument::fromJson(*data).object();
                }
            }
            const QJsonArray layers = json.value(QLatin1String("layers")).toArray();
            for (const auto& layer : layers) {
                const QJsonArray strokes = layer.toObject().value(QLatin1String("strokes")).toArray();
                for (const auto& value : strokes) {
                    const QJsonObject stroke = value.toObject();
                    for (const auto& [name, start] : kEnds) {
                        if (const QString id = stroke.value(QLatin1String(name)).toString(); !id.isEmpty()) {
                            joints.insert(jointKey(id, start), jointOf(stroke, start, x, y));
                        }
                    }
                }
            }
        }
        return *m_joints.insert(tile, joints);
    }

    /// Whether the piece that this one continues in is there, and fits.
    bool hasPartner(int x, int y, const QString& id, bool start, const Joint& joint)
    {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const QString near = QStringLiteral("%1,%2").arg(x + dx).arg(y + dy);
                const auto others = jointsIn(near).values(jointKey(id, !start));
                if (std::any_of(others.cbegin(), others.cend(), [&](const Joint& other) { return joint.fits(other); })) {
                    return true;
                }
                // Its file may still come
                const auto c = m_containers.constFind(QStringLiteral("tiles/") + near);
                if (c != m_containers.cend() && c->identical && !m_copies[0]->files.contains(c->stem + kJson)) {
                    return true;
                }
            }
        }
        return false;
    }

    /// Takes the joints without a partner away from a tile, if @p mayGo.
    void fitJointsOf(const QString& tile, const std::function<bool(const QString& id)>& mayGo)
    {
        int x = 0, y = 0;
        if (jointsIn(tile).isEmpty() || !tilePlace(tile, x, y)) {
            return;
        }
        const Joints& joints = jointsIn(tile);
        QSet<QString> alone;
        for (auto it = joints.cbegin(); it != joints.cend(); ++it) {
            const bool start = it.key().endsWith(QLatin1String(" start"));
            const QString id = it.key().section(QLatin1Char(' '), 0, 0);
            if (mayGo(id) && !hasPartner(x, y, id, start, *it)) {
                alone.insert(it.key());
            }
        }
        if (alone.isEmpty()) {
            return;
        }
        File& file = changing(m_containers[QStringLiteral("tiles/") + tile]);
        QJsonArray layers = file.json.value(QLatin1String("layers")).toArray();
        for (auto layerValue : layers) {
            QJsonObject layer = layerValue.toObject();
            QJsonArray strokes = layer.value(QLatin1String("strokes")).toArray();
            bool changed = false;
            for (auto value : strokes) {
                QJsonObject stroke = value.toObject();
                bool lost = false;
                for (const auto& [name, start] : kEnds) {
                    const QString id = stroke.value(QLatin1String(name)).toString();
                    if (!id.isEmpty() && alone.contains(jointKey(id, start))
                        && !hasPartner(x, y, id, start, jointOf(stroke, start, x, y))) {
                        stroke.remove(QLatin1String(name));
                        lost = true;
                    }
                }
                if (lost) {
                    value = stroke;
                    changed = true;
                }
            }
            if (changed) {
                layer[QStringLiteral("strokes")] = strokes;
                layerValue = layer;
            }
        }
        file.json[QStringLiteral("layers")] = layers;
    }

    /// A joint without the piece that belongs to it goes.
    void fitJoints()
    {
        QStringList merged;
        QSet<QString> around;
        for (const Container& c : std::as_const(m_containers)) {
            int x = 0, y = 0;
            if (c.file && tilePlace(c.id(), x, y)) {
                merged.append(c.id());
                for (int i = 0; i < 9; ++i) {
                    around.insert(QStringLiteral("%1,%2").arg(x + i % 3 - 1).arg(y + i / 3 - 1));
                }
            }
        }
        // As they are now: what is taken away below is to make no difference
        for (const QString& tile : std::as_const(around)) {
            jointsIn(tile);
        }
        for (const QString& tile : std::as_const(merged)) {
            around.remove(tile);
            fitJointsOf(tile, [](const QString&) { return true; });
        }
        // Next to them, where the piece on the other side is another one now
        QStringList others(around.cbegin(), around.cend());
        others.sort();
        for (const QString& tile : std::as_const(others)) {
            int x = 0, y = 0;
            const auto c = m_containers.constFind(QStringLiteral("tiles/") + tile);
            if (c == m_containers.cend() || !tilePlace(tile, x, y)) {
                continue;
            }
            fitJointsOf(tile, [&](const QString& id) {
                const QByteArray name = id.toLatin1();
                for (int i = 0; i < 9; ++i) {
                    const QString near = QStringLiteral("%1,%2").arg(x + i % 3 - 1).arg(y + i / 3 - 1);
                    const auto changed = m_containers.constFind(QStringLiteral("tiles/") + near);
                    if (merged.contains(near)
                        && (changed->data[0].value_or(QByteArray()).contains(name)
                            || changed->data[1].value_or(QByteArray()).contains(name))) {
                        return true;
                    }
                }
                return false;
            });
        }
    }

    // ===== PDFs =====

    /// Both may have taken different pages of the same PDF into the notebook. Then the
    /// file that has all of them counts, else the older one becomes a PDF of its own.
    void mergePdfs()
    {
        const QLatin1String name("pdfs");
        const Entries lists[2] = {Entries(main(0).value(name)), Entries(main(1).value(name))};
        const auto field = [](const QJsonObject& pdf, const char* key) { return pdf.value(QLatin1String(key)); };
        QStringList order = lists[1].order;
        for (const QString& id : lists[0].order) {
            if (!order.contains(id)) {
                order.append(id);
            }
        }
        const auto primaryOf = [&](int side) {
            for (const QString& id : lists[side].order) {
                if (lists[side].all.value(id).value(QLatin1String("primary")).toBool()) {
                    return id;
                }
            }
            return QString();
        };
        const QString primary = primaryOf(1).isEmpty() ? primaryOf(0) : primaryOf(1);
        if (!primaryOf(0).isEmpty() && primaryOf(0) != primary) {
            // Pages of the main PDF don't name it, and now it is another one
            const QString own = primaryOf(0);
            rebind({QString(), own}, own, [](int) { return true; });
        }
        for (const QString& id : std::as_const(order)) {
            if (!lists[0].has(id) || !lists[1].has(id)) {
                const int side = lists[1].has(id) ? 1 : 0;
                QJsonObject pdf = lists[side].all.value(id);
                if (id != primary) {
                    pdf.remove(QStringLiteral("primary"));
                }
                m_pdfs.append(pdf);
                continue;
            }
            const QJsonObject older = lists[0].all.value(id);
            const QJsonObject newer = lists[1].all.value(id);
            QJsonObject pdf = newer;
            int fileFrom = 1;
            if (field(older, "hash") != field(newer, "hash")
                && m_main->pick(id, field(older, "hash"), field(newer, "hash"), {}).side == 0) {
                pdf = older;
                fileFrom = 0;
            } else if (field(older, "bundled").toBool() && !field(newer, "bundled").toBool()) {
                for (const char* key : {"bundled", "bundled_file", "page_map"}) {
                    pdf[QLatin1String(key)] = field(older, key);
                }
                fileFrom = 0;
            } else if (field(older, "bundled").toBool() && field(older, "page_map") != field(newer, "page_map")) {
                const QJsonObject pagesOlder = field(older, "page_map").toObject();
                const QJsonObject pagesNewer = field(newer, "page_map").toObject();
                const auto hasAll = [](const QJsonObject& all, const QJsonObject& some) {
                    const QStringList pages = some.keys();
                    return std::all_of(pages.cbegin(), pages.cend(), [&](const QString& page) { return all.contains(page); });
                };
                if (!hasAll(pagesNewer, pagesOlder)) {
                    if (hasAll(pagesOlder, pagesNewer)) {
                        pdf[QStringLiteral("page_map")] = pagesOlder;
                        pdf[QStringLiteral("bundled_file")] = field(older, "bundled_file");
                        fileFrom = 0;
                    } else {
                        QJsonObject second = older;
                        const QString secondId = madeId(id, QString::fromUtf8(compact(pagesOlder)));
                        const QString file = QStringLiteral("pdfs/src-%1.pdf").arg(secondId);
                        second[kId] = secondId;
                        second.remove(QStringLiteral("primary"));
                        second[QStringLiteral("bundled_file")] = file;
                        m_pdfFiles.insert(file, m_copies[copyOf(0)]->files.value(field(older, "bundled_file").toString()));
                        m_pdfs.append(second);
                        QStringList names{id};
                        if (id == primary) {
                            names.append(QString());
                        }
                        rebind(names, secondId, [pagesNewer](int page) { return !pagesNewer.contains(QString::number(page)); });
                    }
                }
            }
            const QString file = field(pdf, "bundled_file").toString();
            if (!file.isEmpty()) {
                const QString path = m_copies[copyOf(fileFrom)]->files.value(file);
                m_pdfFiles.insert(file, !path.isEmpty() ? path : m_copies[copyOf(1 - fileFrom)]->files.value(file));
            }
            m_pdfs.append(pdf);
        }
    }

    /// Pages of the older main file, with one of these PDFs, have another one now.
    void rebind(const QStringList& names, const QString& pdf, const std::function<bool(int page)>& which)
    {
        for (const QString& id : std::as_const(m_pages)) {
            const QJsonObject older = m_entries[0].all.value(id);
            const QJsonObject newer = m_entries[1].all.value(id);
            const QJsonValue page = older.value(QLatin1String("pdf_page"));
            if (page.isUndefined() || !names.contains(older.value(QLatin1String("pdf")).toString())
                || !which(page.toInt()) || (!newer.isEmpty() && !names.contains(newer.value(QLatin1String("pdf")).toString()))) {
                continue;
            }
            m_rebound.insert(id, pdf);
            const auto found = m_containers.find(QStringLiteral("pages/") + id);
            if (found == m_containers.end()) {
                continue;  // damaged in both
            }
            Container& c = *found;
            const QJsonObject json = contentOf(c);
            if (!json.isEmpty() && json.value(QLatin1String("pdfSourceId")).toString() != pdf) {
                changing(c).json[QStringLiteral("pdfSourceId")] = pdf;
            }
        }
    }

    // ===== The main file =====

    bool hasFile(const Container& c) const
    {
        return c.file || !c.identical || m_copies[0]->files.contains(c.stem + kJson);
    }

    QJsonArray pageList()
    {
        QJsonArray list;
        for (const QString& id : std::as_const(m_pages)) {
            const QJsonObject older = m_entries[0].all.value(id);
            const QJsonObject newer = m_entries[1].all.value(id);
            QJsonObject entry = newer.isEmpty() ? older : newer;
            const auto c = m_containers.constFind(QStringLiteral("pages/") + id);
            if (!older.isEmpty() && !newer.isEmpty() && older != newer) {
                for (auto it = older.constBegin(); it != older.constEnd(); ++it) {
                    static constexpr const char* kKnown[] = {"id", "width", "height", "pdf_page", "pdf", "has_file"};
                    if (!entry.contains(it.key()) && !UnknownFields::contains(kKnown, it.key())) {
                        entry[it.key()] = it.value();
                    }
                }
            }
            const QJsonObject json = c != m_containers.cend() && !c->identical ? contentOf(*c) : QJsonObject();
            if (json.contains(QLatin1String("width"))) {
                // The list says what the pages say
                for (const char* side : {"width", "height"}) {
                    if (!same(entry.value(QLatin1String(side)), json.value(QLatin1String(side)))) {
                        entry[QLatin1String(side)] = json.value(QLatin1String(side));
                    }
                }
                const int page = json.value(QLatin1String("backgroundType")).toInt() == 1
                    ? json.value(QLatin1String("pdfPageNumber")).toInt(-1) : -1;
                const QString pdf = json.value(QLatin1String("pdfSourceId")).toString();
                page >= 0 ? void(entry[QStringLiteral("pdf_page")] = page) : entry.remove(QStringLiteral("pdf_page"));
                page >= 0 && !pdf.isEmpty() ? void(entry[QStringLiteral("pdf")] = pdf) : entry.remove(QStringLiteral("pdf"));
            }
            if (const QString pdf = m_rebound.value(id); !pdf.isEmpty()) {
                entry[QStringLiteral("pdf")] = pdf;
            }
            if (entry.contains(QLatin1String("pdf_page"))
                && ((c != m_containers.cend() && hasFile(*c)) || older.contains(QLatin1String("has_file")))) {
                entry[QStringLiteral("has_file")] = true;
            } else if (!entry.contains(QLatin1String("pdf_page"))) {
                entry.remove(QStringLiteral("has_file"));
            }
            list.append(entry);
        }
        return list;
    }

    QJsonArray tileList(bool reachKnown)
    {
        std::map<std::pair<int, int>, QJsonObject> list;
        for (const Container& c : std::as_const(m_containers)) {
            const QString id = c.id();
            const bool listed[2] = {m_entries[0].has(id), m_entries[1].has(id)};
            const bool same = c.identical && !c.file;
            const bool unread = same && listed[0] && listed[1];
            const QJsonObject json = unread ? QJsonObject() : contentOf(c);
            int x = 0, y = 0;
            if (!tilePlace(id, x, y)) {
                continue;
            }
            if (json.value(QLatin1String("empty")).toBool()) {
                m_emptyTiles.insert(id);
                continue;
            }
            if (same && !listed[0] && !listed[1]) {
                continue;  // nobody has taken it in yet
            }
            QJsonObject entry = m_entries[listed[1] ? 1 : 0].all.value(id);
            entry[kId] = id;
            if (!reachKnown) {
                entry.remove(QStringLiteral("reach"));
            } else if (!unread && !json.isEmpty()) {
                const TileReach::Span span = TileReach::of(json);
                span.isNull() ? entry.remove(QStringLiteral("reach")) : void(entry[QStringLiteral("reach")] = span.toJson());
            }
            list.insert({{x, y}, entry});
        }
        QJsonArray tiles;
        for (const auto& [place, entry] : list) {
            tiles.append(entry);
        }
        return tiles;
    }

    /// Notes about deleted things that are still gone, sorted by id. Without a time if it
    /// is new, for the caller to fill in.
    /// @p order has all, and says where they were (@p where).
    QJsonArray deletedList(const Entries (&notes)[2], const std::function<bool(const QString&)>& isBack,
                           const QStringList& more, const QStringList& order = {}, const char* where = "") const
    {
        QJsonArray list;
        const QStringList ids = unionOf(notes[0].order + more, notes[1].order);
        for (const QString& id : ids) {
            if (isBack(id)) {
                continue;
            }
            const QJsonObject a = notes[0].all.value(id);
            const QJsonObject b = notes[1].all.value(id);
            QJsonObject note = b.isEmpty() || deletionIn(b) < deletionIn(a) ? a : b;
            const QLatin1String into("into");  // the other one may only have deleted it
            if (!note.contains(into) && (a.contains(into) || b.contains(into))) {
                note[into] = a.contains(into) ? a.value(into) : b.value(into);
            }
            const QLatin1String known(Revision::kKnown);
            if (a.contains(known) && b.contains(known) && a.value(known) != b.value(known)) {
                QList<Revision::Row> rows = Revision::rowsFrom(a.value(known).toArray()) + Revision::rowsFrom(b.value(known).toArray());
                note[known] = Revision::toJson(Revision::united(rows));
            }
            note[kId] = id;
            if (const qsizetype at = order.indexOf(id); at >= 0 && !m_main->newerKnowsAll()
                && m_mainData[0] != m_mainData[1]) {
                note[QLatin1String(where)] = order.value(at - 1);
            }
            list.append(note);
        }
        return list;
    }

    QJsonArray layerList()
    {
        QJsonArray list;
        for (const QString& id : std::as_const(m_layerOrder)) {
            if ((!hasLayer(id) && !m_needed.contains(id)) || (!m_layers[0].has(id) && !m_layers[1].has(id))) {
                continue;
            }
            const QJsonObject older = m_layers[0].all.value(id);
            const QJsonObject newer = m_layers[1].all.value(id);
            QJsonObject layer = newer.isEmpty() ? older : newer;
            if (!older.isEmpty() && !newer.isEmpty() && older != newer) {
                const QStringList names = unionOf(older.keys(), newer.keys());
                for (const QString& name : names) {
                    pickField(layer, name, id + QLatin1Char('/') + name, older, newer, {});
                }
            }
            list.append(layer);
        }
        return list;
    }

    void pickField(QJsonObject& into, const QString& name, const QString& key,
                   const QJsonObject& older, const QJsonObject& newer, const QJsonObject& before) const
    {
        const QJsonValue a = older.value(name);
        const QJsonValue b = newer.value(name);
        const QJsonValue value = same(a, b) || m_main->pick(key, a, b, before.value(name)).side == 1 ? b : a;
        value.isUndefined() ? into.remove(name) : void(into[name] = value);
    }

    void writeMain()
    {
        const QJsonObject& older = main(0);
        const QJsonObject& newer = main(1);
        const QJsonObject before = m_main->base().value_or(QJsonObject());
        QJsonObject json;
        static constexpr const char* kOthers[] = {
            "deleted", "changed", "pages", "tiles", "layers", "pdfs", "assets", "needs_to_open", "needs_to_edit",
            "created", "reach_margin", "old_layer_order", "draft",
            Revision::kNumber, Revision::kBy, Revision::kAt, Revision::kKnown};
        const QStringList names = unionOf(older.keys(), newer.keys());
        for (const QString& name : names) {
            if (!UnknownFields::contains(kOthers, name)) {
                pickField(json, name, name, older, newer, before);
            }
        }
        const auto take = [&](const char* name, const QJsonValue& value) {
            if (!value.isUndefined()) {
                json[QLatin1String(name)] = value;
            }
        };
        const auto either = [&](const char* name) {
            const QJsonValue value = newer.value(QLatin1String(name));
            return value.isUndefined() ? older.value(QLatin1String(name)) : value;
        };
        take("draft", std::max(older.value(QLatin1String("draft")).toInt(), newer.value(QLatin1String("draft")).toInt()));
        take("created", older.contains(QLatin1String("created")) && newer.contains(QLatin1String("created"))
                 ? QJsonValue(std::min(older.value(QLatin1String("created")).toString(), newer.value(QLatin1String("created")).toString()))
                 : either("created"));
        take("old_layer_order", either("old_layer_order"));
        for (const char* name : {"assets", "needs_to_open", "needs_to_edit"}) {
            const QJsonValue a = older.value(QLatin1String(name));
            const QJsonValue b = newer.value(QLatin1String(name));
            if (a.isUndefined() || b.isUndefined() || a == b) {
                take(name, either(name));
                continue;
            }
            QStringList all;
            for (const QJsonArray& list : {a.toArray(), b.toArray()}) {
                for (const auto& value : list) all.append(value.toString());
            }
            take(name, QJsonArray::fromStringList(unionOf(all, {})));
        }
        if (!m_pdfs.isEmpty() || older.contains(QLatin1String("pdfs")) || newer.contains(QLatin1String("pdfs"))) {
            take("pdfs", m_pdfs);
        }

        const QJsonObject notes[2] = {older.value(QLatin1String("deleted")).toObject(), newer.value(QLatin1String("deleted")).toObject()};
        QJsonObject deleted;
        for (const QJsonObject& note : notes) {
            for (auto it = note.constBegin(); it != note.constEnd(); ++it) deleted[it.key()] = it.value();
        }
        const auto setDeleted = [&](const char* kind, const QJsonArray& list) {
            list.isEmpty() ? deleted.remove(QLatin1String(kind)) : void(deleted[QLatin1String(kind)] = list);
        };
        QSet<QString> gone;  // of which nothing needs to be noted any more
        if (m_canvas) {
            if (m_present.isEmpty() && m_needed.isEmpty()) {
                const QStringList all = unionOf(m_layers[0].order, m_layers[1].order);
                if (!all.isEmpty()) {
                    m_needed.insert(all.first());
                }
            }
            const QLatin1String margin("reach_margin");
            const bool reachKnown = older.value(margin).toInt() == TileReach::kMargin && newer.value(margin).toInt() == TileReach::kMargin;
            if (reachKnown) {
                json[margin] = newer.value(margin);
            }
            const QJsonArray tiles = tileList(reachKnown);
            json[QStringLiteral("tiles")] = tiles;
            json[QStringLiteral("layers")] = layerList();
            const Entries listed(tiles);
            const Entries layers(json.value(QLatin1String("layers")));
            QStringList more;
            for (const QString& id : std::as_const(m_emptyTiles)) {
                more.append(id);
            }
            setDeleted("tiles", deletedList(m_gone, [&](const QString& id) { return listed.has(id); }, more));
            m_allNeeded = true;
            QJsonArray goneLayers = deletedList(m_goneLayers, [&](const QString& id) { return layers.has(id); }, {},
                                                m_layerOrder, "below");
            for (auto value : goneLayers) {
                if (const QString next = nextLayer(idOf(value)); !next.isEmpty()) {
                    QJsonObject note = value.toObject();
                    note[QStringLiteral("into")] = next;
                    value = note;
                }
            }
            setDeleted("layers", goneLayers);
            for (const Entries& list : m_layers) {
                for (const QString& id : list.order) {
                    if (!layers.has(id)) gone.insert(id);
                }
            }
        } else {
            json[QStringLiteral("pages")] = pageList();
            const QSet<QString> there(m_pages.cbegin(), m_pages.cend());
            QStringList more;
            for (const Entries& list : m_entries) {
                for (const QString& id : list.order) {
                    if (!there.contains(id)) {
                        gone.insert(id);
                        more.append(id);
                    }
                }
            }
            setDeleted("pages", deletedList(m_gone, [&](const QString& id) { return there.contains(id); }, more,
                                            m_allPages, "after"));
        }
        if (!deleted.isEmpty()) {
            json[QStringLiteral("deleted")] = deleted;
        }

        QHash<QString, ChangeStamp> changed;
        for (const int side : {0, 1}) {
            for (auto it = m_main->changes(side).cbegin(); it != m_main->changes(side).cend(); ++it) {
                if (!gone.contains(it.key().section(QLatin1Char('/'), 0, 0))) {
                    ChangeStamp& last = changed[it.key()];
                    last = std::max(last, it.value());
                }
            }
        }

        // Nothing new: the newer one stays as it is, to the byte
        const auto withoutLists = [](QJsonObject object) {
            object = Merge::contentOf(object);
            object.remove(QStringLiteral("changed"));
            return object;
        };
        if ((m_main->newerKnowsAll() || m_mainData[0] == m_mainData[1]) && withoutLists(newer) == json
            && m_main->changes(1) == changed) {
            write(kMain, m_mainData[copyOf(1)]);
            return;
        }
        if (!changed.isEmpty()) {
            json[QStringLiteral("changed")] = ChangeList::write(changed);
        }
        const Revision revision = Revision::merged(m_main->revision(0), m_main->revision(1), compact(json));
        // Now that there is a time
        QJsonObject noted;
        for (auto it = deleted.constBegin(); it != deleted.constEnd(); ++it) {
            QJsonArray list = it.value().toArray();
            for (auto value : list) {
                QJsonObject note = value.toObject();
                if (!note.isEmpty() && !note.contains(QLatin1String("deleted_at"))) {
                    note[QStringLiteral("deleted_at")] = revision.at;
                    note[QStringLiteral("deleted_by")] = revision.by;
                    value = note;
                }
            }
            noted[it.key()] = it.value().isArray() ? QJsonValue(list) : it.value();
        }
        if (!noted.isEmpty()) {
            json[QStringLiteral("deleted")] = noted;
        }
        revision.write(json);
        write(kMain, NotebookFile::toData(json));
    }

    // ===== Out =====

    /// Unless mine has that already.
    void write(const QString& file, const QByteArray& data)
    {
        if (read(0, file) != data) {
            m_result.write.insert(file, data);
        }
    }

    /// As it is in one of the copies.
    void takeFile(const QString& file, const QString& path)
    {
        const QString mine = m_copies[0]->files.value(file);
        if (path.isEmpty()) {
            if (!mine.isEmpty()) {
                m_result.remove.append(file);
            }
        } else if (path != mine && (QFileInfo(path).size() != QFileInfo(mine).size() || readFile(path) != readFile(mine))) {
            m_result.copy.insert(file, path);
            ++m_result.report.taken;
        }
    }

    void writeContainers()
    {
        for (const Container& c : std::as_const(m_containers)) {
            const QString file = c.stem + kJson;
            const QString ocr = c.stem + kOcr;
            if (c.identical && !c.file) {
                // The text that was recognized may have arrived at only one of them
                if (!m_copies[0]->files.contains(ocr) && m_copies[1]->files.contains(ocr)) {
                    takeFile(ocr, m_copies[1]->files.value(ocr));
                }
                continue;
            }
            if (c.file) {
                write(file, compact(c.file->finished()));
            } else {
                takeFile(file, m_copies[c.taken]->files.value(file));
            }
            if (contentOf(c).value(QLatin1String("empty")).toBool()) {
                takeFile(ocr, QString());
                continue;
            }
            const QString first = m_copies[c.ocrFrom]->files.value(ocr);
            takeFile(ocr, first.isEmpty() && c.file ? m_copies[1 - c.ocrFrom]->files.value(ocr) : first);
        }
        // Pages that are gone
        if (!m_canvas) {
            const QSet<QString> there(m_pages.cbegin(), m_pages.cend());
            for (const QString& id : unionOf(m_entries[0].order, m_entries[1].order)) {
                if (!there.contains(id)) {
                    takeFile(QStringLiteral("pages/") + id + kJson, QString());
                    takeFile(QStringLiteral("pages/") + id + kOcr, QString());
                }
            }
        }
    }

    /// A page that came here before the list that has it, and was deleted before that list
    /// came. Else it would stay here for good, and be given to the others again and again.
    bool isDeletedUnlisted(const QString& id, const QString& file) const
    {
        if (!file.startsWith(QLatin1String("pages/")) || m_entries[0].has(id) || m_entries[1].has(id)) {
            return false;
        }
        if (!m_gone[0].has(id) && !m_gone[1].has(id)) {
            return false;
        }
        const std::optional<QByteArray> data = read(0, QStringLiteral("pages/") + id + kJson);
        bool ok = false;
        const ChangeStamp last = data ? Revision::read(ContainerFile::withoutStrokes(*data, ok)).stamp() : ChangeStamp();
        return !data || (ok && !last.isNull() && isKnownAsDeleted(id, last));
    }

    void otherFiles()
    {
        const auto isContainer = [](const QString& file) {
            return file == kMain || file.startsWith(QLatin1String("pages/")) || file.startsWith(QLatin1String("tiles/"));
        };
        for (auto it = m_pdfFiles.cbegin(); it != m_pdfFiles.cend(); ++it) {
            if (!it.value().isEmpty()) {
                takeFile(it.key(), it.value());
            }
        }
        const QStringList files = unionOf(m_copies[0]->files.keys(), m_copies[1]->files.keys());
        for (const QString& file : files) {
            const QString mine = m_copies[0]->files.value(file);
            const QString theirs = m_copies[1]->files.value(file);
            if (mine == theirs || theirs.isEmpty() || isContainer(file) || m_pdfFiles.contains(file)) {
                // A page that no list has yet
                const QString id = file.section(QLatin1Char('/'), 1).section(QLatin1Char('.'), 0, 0);
                if (mine.isEmpty() && file.startsWith(QLatin1String("pages/")) && !m_entries[0].has(id) && !m_entries[1].has(id)
                    && !m_gone[0].has(id) && !m_gone[1].has(id)) {
                    takeFile(file, theirs);
                } else if (!mine.isEmpty() && isDeletedUnlisted(id, file)) {
                    takeFile(file, QString());
                }
                continue;
            }
            if (mine.isEmpty()) {
                takeFile(file, theirs);
                continue;
            }
            const std::optional<QByteArray> a = readFile(mine);
            const std::optional<QByteArray> b = readFile(theirs);
            if (a == b || !b) {
                continue;
            }
            if (!a) {
                takeFile(file, theirs);
            } else if (file.startsWith(QLatin1String("assets/notes/")) && file.endsWith(QLatin1String(".md"))) {
                mergeNote(file, *a, *b);
            } else if (file.startsWith(QLatin1String("assets/images/"))) {
                // Named by its content, so one isn't all there
                if (a->size() != b->size() ? a->size() < b->size() : *a < *b) {
                    takeFile(file, theirs);
                }
            } else {
                // Nobody here knows what that is: both stay
                const QByteArray& first = std::max(*a, *b);
                const QByteArray& second = std::min(*a, *b);
                write(file, first);
                const qsizetype dot = file.lastIndexOf(QLatin1Char('.'));
                const qsizetype at = dot > file.lastIndexOf(QLatin1Char('/')) + 1 ? dot : file.size();
                write(file.left(at) + QLatin1Char('.') + shortHash(second) + file.mid(at), second);
            }
        }
    }

    void mergeNote(const QString& file, const QByteArray& a, const QByteArray& b)
    {
        const QString id = QFileInfo(file).completeBaseName();
        const MarkdownNote notes[2] = {MarkdownNote::fromData(id, a), MarkdownNote::fromData(id, b)};
        const Relation which = relation(notes[0].revision, notes[1].revision);
        if (which != Relation::Concurrent) {
            write(file, which == Relation::First || (which == Relation::Same && b < a) ? a : b);
            return;
        }
        if (m_earlier) {
            if (const auto data = m_earlier(file, notes[0].revision, notes[1].revision)) {
                const MarkdownNote before = MarkdownNote::fromData(id, *data);
                for (const int side : {0, 1}) {
                    if (notes[side].title == before.title && notes[side].content == before.content) {
                        write(file, side == 0 ? b : a);
                        return;
                    }
                }
            }
        }
        const bool firstIsOlder = notes[0].revision.stamp() == notes[1].revision.stamp()
            ? a < b : notes[0].revision.stamp() < notes[1].revision.stamp();
        const MarkdownNote& older = notes[firstIsOlder ? 0 : 1];
        const MarkdownNote& newer = notes[firstIsOlder ? 1 : 0];
        MarkdownNote note = newer;
        note.content = joinedText(older.content, newer.content);
        note.revision = Revision::merged(older.revision, newer.revision, (note.title + QLatin1Char('\n') + note.content).toUtf8());
        write(file, note.toData());
        ++m_result.report.merged;
        m_result.report.joinedNotes += note.content != older.content && note.content != newer.content;
    }

    const Copy* m_copies[2];
    Earlier m_earlier;
    Result m_result;

    QByteArray m_mainData[2];
    std::unique_ptr<Pair> m_main;
    bool m_canvas = false;
    // By age, as the main files
    Entries m_entries[2];
    Entries m_gone[2];
    Entries m_layers[2];
    Entries m_goneLayers[2];
    QSet<QString> m_changedSince;  ///< Pages that were deleted by somebody who didn't know their last change

    QStringList m_pages;     ///< In their order
    QStringList m_allPages;  ///< With those that are gone
    QSet<QString> m_present;  ///< Layers
    QSet<QString> m_needed;   ///< Deleted ones that something is left on
    bool m_allNeeded = false;
    QStringList m_layerOrder;  ///< With those that are gone
    CanvasLayers m_canvasLayers;
    QMap<QString, Container> m_containers;
    QSet<QString> m_emptyTiles;
    QHash<QString, Joints> m_joints;

    QJsonArray m_pdfs;
    QHash<QString, QString> m_pdfFiles;  ///< Which one it is, if both have that name
    QHash<QString, QString> m_rebound;   ///< Page -> its PDF
};

} // namespace

QString joinedText(const QString& older, const QString& newer)
{
    // The line between two texts, so that a third one can be added to them
    static const QString line = QStringLiteral("\n\n* * * * *\n\n");
    QStringList texts;
    for (const QString& text : older.trimmed().split(line) + newer.trimmed().split(line)) {
        if (!text.trimmed().isEmpty() && !texts.contains(text)) {
            texts.append(text);
        }
    }
    texts.sort();
    return texts.join(line);
}

Copy Copy::of(const QString& bundlePath)
{
    Copy copy;
    const QDir folder(QDir(bundlePath).absolutePath());
    QDirIterator it(folder.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString file = folder.relativeFilePath(path);
        if (!ConflictFiles::isLeftover(file) && ConflictFiles::originalOf(file).isEmpty()) {
            copy.files.insert(file, path);
        }
    }
    return copy;
}

void Report::add(const Report& other)
{
    merged += other.merged;
    taken += other.taken;
    conflictCopies += other.conflictCopies;
    joinedNotes += other.joinedNotes;
    keptPages += other.keptPages;
    orderChosen = orderChosen || other.orderChosen;
    maybeBack += other.maybeBack;
    damaged += other.damaged;
    damaged.removeDuplicates();
}

Result merge(const Copy& mine, const Copy& theirs, const Earlier& earlier)
{
    return Merger(mine, theirs, earlier).run();
}

bool Result::applyTo(const QString& bundlePath) const
{
    if (!ok() || !BundleSave::finish(bundlePath)) {
        return false;
    }
    if (changesNothing()) {
        return true;
    }
    BundleSave save(bundlePath);
    for (auto it = write.cbegin(); it != write.cend(); ++it) {
        save.write(it.key(), it.value());
    }
    for (auto it = copy.cbegin(); it != copy.cend(); ++it) {
        save.copy(it.value(), it.key());
    }
    for (const QString& file : remove) {
        save.remove(file);
    }
    NotebookHistory history(NotebookFile::read(bundlePath).id(), bundlePath);
    save.setBeforeReplacing([&](const QStringList& files) {
        history.replacing(files, {0, others.isEmpty() ? NotebookHistory::Kind::Saved : NotebookHistory::Kind::BeforeMerge});
    });
    const bool done = save.commit();
    others.isEmpty() ? history.replaced() : history.replacedByMerge(others);
    return done;
}

Earlier fromHistory(const QString& notebookId, const QString& bundlePath)
{
    const auto history = std::make_shared<NotebookHistory>(notebookId, bundlePath);
    return [history](const QString& file, const Revision& a, const Revision& b) {
        return history->latest(file, [&](const QByteArray& data) {
            bool ok = true;
            const Revision revision = file.endsWith(QLatin1String(".md"))
                ? MarkdownNote::fromData(QString(), data).revision
                : Revision::read(ContainerFile::withoutStrokes(data, ok));
            return ok && !revision.stamp().isNull() && a.knows(revision.stamp()) && b.knows(revision.stamp());
        });
    };
}

} // namespace Merge
