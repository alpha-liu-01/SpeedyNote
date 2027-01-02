#pragma once

// ============================================================================
// MergeRandomTests - copies changed at random, and merged in every order
// ============================================================================
// Run with: speedynote --test-merge-random (debug-output builds)
//
// SPEEDYNOTE_RANDOM_FROM, _COUNT and _KEEP: see RandomEditsTests.h.
// ============================================================================

#include "NotebookMerge.h"

#include "../core/ChangeList.h"
#include "../core/RandomEdits.h"

#include <QDebug>
#include <QHashSeed>
#include <QTemporaryDir>

#include <algorithm>
#include <functional>
#include <map>

class MergeRandomTests {
public:
    static bool runAllTests()
    {
        QHashSeed::setDeterministicGlobalSeed();
        const int from = fromEnvironment("SPEEDYNOTE_RANDOM_FROM", 1);
        const int count = fromEnvironment("SPEEDYNOTE_RANDOM_COUNT", 12);
        int failed = 0;
        for (int number = from; number < from + count; ++number) {
            for (const bool canvas : {false, true}) {
                s_failures = 0;
                s_which = QStringLiteral("number %1, %2").arg(number).arg(QLatin1String(canvas ? "canvas" : "pages"));
                everyOrder(quint64(number), canvas);
                goOnMerging(quint64(number), canvas);
                failed += s_failures > 0;
            }
        }
        qInfo().noquote() << QStringLiteral("    %1 merged pages, tiles and notes, %2 conflict copies, %3 pages kept, "
                                            "%4 orders chosen; %5 strokes kept for their colour, layers mixed up in %6")
                                 .arg(s_total.merged).arg(s_total.conflictCopies).arg(s_total.keptPages).arg(s_orders).arg(s_colourCases).arg(s_mixed);
        qInfo().noquote() << QStringLiteral("=== Results: %1 failed ===").arg(failed);
        return failed == 0;
    }

private:
    static inline int s_failures = 0;
    static inline QString s_which;
    static inline Merge::Report s_total;
    static inline int s_orders = 0;
    static inline int s_colourCases = 0;
    static inline int s_mixed = 0;

    static int fromEnvironment(const char* name, int otherwise)
    {
        bool ok = false;
        const int value = qEnvironmentVariableIntValue(name, &ok);
        return ok ? value : otherwise;
    }

    static bool check(bool condition, const QString& what)
    {
        if (!condition && ++s_failures <= 12) {
            qWarning().noquote() << "    check failed:" << s_which << what;
        }
        return condition;
    }

    static QString folder(QTemporaryDir& dir, const QString& name)
    {
        const QString keep = qEnvironmentVariable("SPEEDYNOTE_RANDOM_KEEP");
        if (keep.isEmpty()) {
            return dir.path();
        }
        const QString path = QStringLiteral("%1/%2 %3").arg(keep, s_which, name);
        check(!QFileInfo::exists(path) && QDir().mkpath(path), path + QStringLiteral(" can't be made, or is there"));
        return path;
    }

    // ===== Looking =====

    static QMap<QString, QByteArray> bytes(const QString& path)
    {
        QMap<QString, QByteArray> files;
        const Merge::Copy copy = Merge::Copy::of(path);
        for (auto it = copy.files.cbegin(); it != copy.files.cend(); ++it) {
            QFile file(it.value());
            files.insert(it.key(), file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray());
        }
        return files;
    }

    static bool isMade(const QString& id) { return id.size() == 36 && id.at(14) == QLatin1Char('5'); }

    /// What the user sees. Where a conflict copy lies may depend on the order of merging.
    /// @p without: strokes that are left out. @p otherLayer: whose layer is left out.
    static QStringList seen(const QString& path, const QSet<QString>& without, const QSet<QString>& otherLayer, bool anyLayer)
    {
        // A joint goes if the pieces don't fit for a while, say in colour. Those that are
        // there have to fit: that is checked elsewhere.
        const NotebookContents contents = NotebookContents::read(path, false);
        QStringList lines{QStringLiteral("places ") + contents.places.join(QLatin1Char(' '))};
        for (auto it = contents.layers.cbegin(); !anyLayer && it != contents.layers.cend(); ++it) {
            lines << QStringLiteral("layers of %1: %2").arg(it.key(), it->join(QLatin1Char(' ')));
        }
        for (auto it = contents.items.cbegin(); it != contents.items.cend(); ++it) {
            if (without.contains(it.key())) continue;
            const bool movedLayer = anyLayer || otherLayer.contains(it.key());
            const bool copy = isMade(it.key()) && it->kind != QLatin1String("stroke");
            lines << (copy ? QStringLiteral("copy ") + it.key()
                           : QStringLiteral("%1 %2 on %3 %4 %5").arg(it->kind, it.key(), it->place,
                                                                     movedLayer ? QStringLiteral("some layer") : it->layer,
                                                                     QString::fromLatin1(it->content.toHex().left(12))));
        }
        return lines;
    }

    static bool sameLines(const QStringList& a, const QStringList& b, const QString& what)
    {
        if (a == b) {
            return true;
        }
        QStringList text{what};
        for (const QString& line : a) {
            if (!b.contains(line) && text.size() < 5) text << QStringLiteral("      only the first: ") + line;
        }
        for (const QString& line : b) {
            if (!a.contains(line) && text.size() < 9) text << QStringLiteral("      only the second: ") + line;
        }
        return check(false, text.join(QLatin1Char('\n')));
    }

    /// The parts of each stroke that are there: root -> [from, to]
    using Parts = std::map<QString, QList<std::pair<double, double>>>;
    struct Look {
        NotebookContents contents;
        Parts parts;
        QHash<QString, QString> rootOf;
        QSet<QString> roots;          ///< Known, there or not
        QSet<QString> changed;        ///< Ids and "<id>/place" that were changed
        QHash<QString, QString> says; ///< Texts by id
        QHash<QString, QString> inkOf;  ///< Of tidied ones: the ink, by id
        QStringList joints;           ///< "<id> start|end x y x y"
        QHash<QString, QString> mergedInto;  ///< Layers of the canvas
        bool moved = false;  ///< Pages, or layers of the canvas
    };
    static Look look(const QString& path)
    {
        Look look;
        look.contents = NotebookContents::read(path);
        for (const QString& place : std::as_const(look.contents.places)) {
            const bool canvas = place.contains(QLatin1Char(','));
            const QJsonObject json = NotebookContents::json(
                path + QLatin1String(canvas ? "/tiles/" : "/pages/") + place + QStringLiteral(".json"));
            const double dx = canvas ? place.section(QLatin1Char(','), 0, 0).toInt() * 1024.0 : 0;
            const double dy = canvas ? place.section(QLatin1Char(','), 1, 1).toInt() * 1024.0 : 0;
            for (const auto& layer : json.value(QLatin1String("layers")).toArray()) {
                for (const auto& value : layer.toObject().value(QLatin1String("strokes")).toArray()) {
                    const QJsonObject stroke = value.toObject();
                    const QString id = stroke.value(QLatin1String("id")).toString();
                    const QString root = stroke.value(QLatin1String("part_of")).toString(id);
                    const QJsonArray points = stroke.value(QLatin1String("points")).toArray();
                    const QJsonArray part = stroke.value(QLatin1String("part")).toArray();
                    look.rootOf.insert(id, root);
                    look.roots << root;
                    if (const QString ink = stroke.value(QLatin1String("was")).toObject().value(QLatin1String("id")).toString(); !ink.isEmpty()) {
                        look.inkOf.insert(id, ink);
                    }
                    look.parts[root].append(part.isEmpty() ? std::pair{0.0, double(points.size() - 1)}
                                                           : std::pair{part.at(0).toDouble(), part.at(1).toDouble()});
                    for (const char* end : {"joint_start", "joint_end"}) {
                        const QString joint = stroke.value(QLatin1String(end)).toString();
                        if (joint.isEmpty()) continue;
                        const bool start = end[6] == 's';
                        const qsizetype first = start ? 0 : points.size() - 2;
                        QString text = joint + QLatin1String(start ? " start" : " end");
                        for (int i = 0; i < 2; ++i) {
                            const QJsonObject p = points.at(first + i).toObject();
                            text += QStringLiteral(" %1 %2").arg(p.value(QLatin1String("x")).toDouble() + dx, 0, 'f', 1)
                                                            .arg(p.value(QLatin1String("y")).toDouble() + dy, 0, 'f', 1);
                        }
                        look.joints << text;
                    }
                }
            }
            for (const auto& value : json.value(QLatin1String("objects")).toArray()) {
                look.says.insert(value.toObject().value(QLatin1String("id")).toString(), value.toObject().value(QLatin1String("text")).toString());
            }
            const Revision before = Revision::read(NotebookContents::json(
                QFileInfo(path).path() + QLatin1String(canvas ? "/before.snb/tiles/" : "/before.snb/pages/") + place + QStringLiteral(".json")));
            const auto changes = ChangeList::read(json.value(QLatin1String("changed")).toArray());
            for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
                if (!before.knows(it.value())) look.changed << it.key();
            }
        }
        // Tiles that nothing is on any more
        for (const QString& file : QDir(path + QStringLiteral("/tiles")).entryList({QStringLiteral("*.json")})) {
            for (const auto& group : NotebookContents::json(path + QStringLiteral("/tiles/") + file).value(QLatin1String("deleted")).toArray()) {
                for (const auto& id : group.toObject().value(QLatin1String("ids")).toArray()) {
                    look.contents.deleted[file.chopped(5)] << id.toString();
                }
            }
        }
        for (const QSet<QString>& ids : std::as_const(look.contents.deleted)) look.roots += ids;
        const QJsonObject main = NotebookContents::json(path + QStringLiteral("/notebook.json"));
        const Revision original = Revision::read(NotebookContents::json(QFileInfo(path).path() + QStringLiteral("/before.snb/notebook.json")));
        const auto changes = ChangeList::read(main.value(QLatin1String("changed")).toArray());
        for (const auto& gone : main.value(QLatin1String("deleted")).toObject().value(QLatin1String("layers")).toArray()) {
            const QString into = gone.toObject().value(QLatin1String("into")).toString();
            if (!into.isEmpty()) look.mergedInto.insert(gone.toObject().value(QLatin1String("id")).toString(), into);
        }
        for (const char* order : {"pages", "layers"}) {
            const QString key = QLatin1String(order);
            look.moved = look.moved || (changes.contains(key) && !original.knows(changes.value(key)));
        }
        return look;
    }

    static bool hasPart(const Look& look, const QString& root, double at)
    {
        const auto parts = look.parts.find(root);
        return parts != look.parts.end()
            && std::any_of(parts->second.cbegin(), parts->second.cend(), [&](const auto& p) { return p.first <= at && at <= p.second; });
    }

    /// Nothing is lost that nobody deleted, and nothing is back that somebody did.
    static void complete(const Look& original, const QList<Look>& copies, const QString& merged, const QString& what)
    {
        const NotebookContents& before = original.contents;
        const Look result = look(merged);
        for (const QString& problem : result.contents.problems) check(false, what + problem);
        for (const QString& joint : result.joints) {
            QString other = joint;
            joint.contains(QLatin1String(" start")) ? other.replace(QLatin1String(" start"), QLatin1String(" end"))
                                                    : other.replace(QLatin1String(" end"), QLatin1String(" start"));
            const bool wasSo = std::any_of(copies.cbegin(), copies.cend(), [&](const Look& o) {
                return o.joints.contains(joint) && !o.joints.contains(other);  // the other piece was too short to stay
            });
            check(wasSo || result.joints.contains(other), what + QStringLiteral("a joint fits nowhere: ") + joint);
        }
        const auto deletedBy = [](const Look& look, const QString& id, const QString& place) {
            return look.contents.deleted.value(place).contains(id) || look.contents.deletedPlaces.contains(place);
        };
        for (const Look& copy : copies) {
            for (const QString& place : copy.contents.places) {
                const bool tile = place.contains(QLatin1Char(','));
                const bool deleted = std::any_of(copies.cbegin(), copies.cend(),
                                                 [&](const Look& o) { return o.contents.deletedPlaces.contains(place); });
                check(tile || deleted || result.contents.places.contains(place), what + QStringLiteral("page %1 is lost").arg(place));
            }
            for (auto it = copy.contents.items.cbegin(); it != copy.contents.items.cend(); ++it) {
                if (result.contents.items.contains(it.key())) {
                    continue;
                }
                if (it->kind != QLatin1String("stroke")) {
                    check(std::any_of(copies.cbegin(), copies.cend(), [&](const Look& o) { return deletedBy(o, it.key(), it->place); }),
                          what + QStringLiteral("%1 %2 is lost").arg(it->kind, it.key()));
                    continue;
                }
                // The same ink was tidied by another one as well
                if (const QString ink = copy.inkOf.value(it.key()); !ink.isEmpty() && result.inkOf.values().contains(ink)) {
                    continue;
                }
                // Each bit of a stroke that all have who know it
                const QString root = copy.rootOf.value(it.key());
                if (result.inkOf.values().contains(root)) {
                    continue;  // all of it is there, tidied
                }
                for (const auto& [from, to] : copy.parts.at(root)) {
                    for (double at = from + 0.03; at < to - 0.03; at += 0.07) {
                        const bool erased = std::any_of(copies.cbegin(), copies.cend(), [&](const Look& o) {
                            return (o.roots.contains(root) || o.contents.deletedPlaces.contains(it->place)) && !hasPart(o, root, at);
                        });
                        const bool isThere = hasPart(result, root, at);
                        const bool nearEnd = !erased && !isThere && to - from < 0.3;  // slivers go
                        if (!check(erased || isThere || nearEnd, what + QStringLiteral("stroke %1 lost its part at %2").arg(root).arg(at))) {
                            break;
                        }
                    }
                }
            }
        }
        // What was there before, was deleted by one and not touched by the others
        for (auto it = before.items.cbegin(); it != before.items.cend(); ++it) {
            bool deleted = false, touched = false;
            for (const Look& copy : copies) {
                const auto now = copy.contents.items.constFind(it.key());
                const bool there = now != copy.contents.items.cend();
                // Its page may be gone, but stay as somebody else drew on it
                deleted = deleted || (!there && (copy.contents.places.contains(it->place) || it->place.contains(QLatin1Char(','))));
                touched = touched || (there && !(*now == *it)) || copy.changed.contains(it.key())
                    || copy.changed.contains(it.key() + QStringLiteral("/says"))
                    || copy.changed.contains(it.key() + QStringLiteral("/place"));
            }
            check(!deleted || touched || !result.contents.items.contains(it.key()),
                  what + QStringLiteral("%1 %2 is back").arg(it->kind, it.key()));
        }
        // Every text that somebody wrote last is there
        QSet<QString> texts;
        for (const QString& text : std::as_const(result.says)) texts << text;
        for (const Look& copy : copies) {
            for (auto it = copy.says.cbegin(); it != copy.says.cend(); ++it) {
                if (copy.changed.contains(it.key()) && original.says.value(it.key(), it.value() + QLatin1Char('?')) != it.value()) {
                    check(texts.contains(it.value()), what + QStringLiteral("the text \"%1\" is lost").arg(it.value()));
                }
            }
        }
        // The app opens it, and reads the same
        const std::unique_ptr<Document> doc = Document::loadBundle(merged);
        check(doc != nullptr, what + QStringLiteral("it can't be opened"));
        if (doc) {
            qsizetype items = 0;
            const auto count = [&items](const Page* page) {
                for (int l = 0; page && l < page->layerCount(); ++l) items += page->layer(l)->strokes().size();
                if (page) items += qsizetype(page->objects.size());
            };
            if (doc->isEdgeless()) {
                for (const auto& tile : doc->allKnownTileCoords()) count(doc->getTile(tile.first, tile.second));
            } else {
                for (int i = 0; i < doc->pageCount(); ++i) count(doc->page(i));
            }
            check(items == result.contents.items.size(), what + QStringLiteral("the app reads %1 things instead of %2")
                                                                    .arg(items).arg(result.contents.items.size()));
        }
    }

    // ===== Merging =====

    static bool mergeInto(const QString& mine, const QString& theirs)
    {
        const Merge::Result result = Merge::merge(Merge::Copy::of(mine), Merge::Copy::of(theirs));
        s_total.merged += result.report.merged;
        s_total.conflictCopies += result.report.conflictCopies;
        s_total.keptPages += result.report.keptPages;
        s_orders += result.report.orderChosen;
        return check(result.ok(), QStringLiteral("can't be merged")) && check(result.applyTo(mine), QStringLiteral("can't be written"));
    }

    static QString copyOf(const QString& path, const QString& name)
    {
        const QString copy = QFileInfo(path).path() + QLatin1Char('/') + name + QStringLiteral(".snb");
        BundleSave::copyFolder(path, copy);
        return copy;
    }

    static bool sameBytes(const QString& a, const QString& b, const QString& what)
    {
        const QMap<QString, QByteArray> x = bytes(a), y = bytes(b);
        QStringList different;
        for (const QString& file : QStringList(x.keys() + y.keys())) {
            if (x.value(file) != y.value(file) && !different.contains(file)) different << file;
        }
        return check(different.isEmpty(), what + different.mid(0, 3).join(QStringLiteral(", ")));
    }

    /// Strokes that got a new colour, or a text, on one device, and of which another one erased all, or
    /// two others erased parts. What was recoloured stays, but how much of it that is
    /// depends on who meets first (06_SYNC.md).
    static QSet<QString> erasedAndColoured(const QList<Look>& copies)
    {
        QSet<QString> coloured, found;
        for (const Look& copy : copies) {
            for (auto it = copy.rootOf.cbegin(); it != copy.rootOf.cend(); ++it) {
                if (copy.changed.contains(it.key()) || copy.changed.contains(it.key() + QStringLiteral("/says"))) coloured << it.value();
            }
        }
        for (const QString& root : std::as_const(coloured)) {
            int cut = 0;
            for (const Look& copy : copies) {
                if (copy.roots.contains(root) && !copy.rootOf.contains(root)) {
                    cut += copy.parts.find(root) == copy.parts.end() ? 2 : 1;
                }
            }
            if (cut > 1) found << root;
        }
        return found;
    }

    static void everyOrder(quint64 number, bool canvas)
    {
        QTemporaryDir dir;
        NotebookCopies copies(folder(dir, QStringLiteral("orders")), number, canvas, 3);
        QList<Look> looks;
        for (int i = 0; i < 3; ++i) {
            check(copies.edit(i, 25) && copies.edit(i, 10), QStringLiteral("can't be changed"));
            looks << look(copies.path(i));
        }
        const Look before = look(copies.path(-1));
        copies.on(-1, [&] {
            // Two, whoever does it
            const QString ab = copyOf(copies.path(0), QStringLiteral("0+1"));
            const QString ba = copyOf(copies.path(1), QStringLiteral("1+0"));
            if (!mergeInto(ab, copies.path(1)) || !mergeInto(ba, copies.path(0))) return;
            sameBytes(ab, ba, QStringLiteral("differ by who merges: "));
            complete(before, {looks[0], looks[1]}, ab, QStringLiteral("two: "));
            // Again changes nothing
            for (const int i : {0, 1}) {
                const Merge::Result again = Merge::merge(Merge::Copy::of(ab), Merge::Copy::of(copies.path(i)));
                if (!again.changesNothing()) again.applyTo(copyOf(ab, QStringLiteral("0+1+%1").arg(i)));
                check(again.changesNothing(), QStringLiteral("merging %1 again changes %2").arg(i)
                          .arg((again.write.keys() + again.copy.keys() + again.remove).join(QStringLiteral(", "))));
            }
            // With what they had in common, nothing is different
            const QString withBase = copyOf(copies.path(0), QStringLiteral("0+1 base"));
            const Merge::Copy original = Merge::Copy::of(copies.path(-1));
            const Merge::Result result = Merge::merge(Merge::Copy::of(withBase), Merge::Copy::of(copies.path(1)),
                [&](const QString& file, const Revision&, const Revision&) -> std::optional<QByteArray> {
                    QFile f(original.files.value(file));
                    return f.exists() && f.open(QIODevice::ReadOnly) ? std::optional(f.readAll()) : std::nullopt;
                });
            check(result.applyTo(withBase), QStringLiteral("can't be written"));
            complete(before, {looks[0], looks[1]}, withBase, QStringLiteral("with the original: "));

            // Three, in every order
            QStringList first;
            const QSet<QString> unsure = erasedAndColoured(looks);
            s_colourCases += unsure.size();
            // Layers merged or deleted by one, while others went on using them: nothing is
            // lost, but which layer it is on may depend on who meets first
            QSet<QString> otherLayer;
            QSet<QString> goneLayers;
            for (const Look& copy : std::as_const(looks)) {
                goneLayers += copy.contents.deletedPlaces;
                for (const QSet<QString>& ids : std::as_const(copy.contents.deleted)) goneLayers += ids;
            }
            for (const Look& copy : std::as_const(looks)) {
                for (auto it = copy.contents.items.cbegin(); it != copy.contents.items.cend(); ++it) {
                    const auto was = before.contents.items.constFind(it.key());
                    if (was != before.contents.items.cend() && was->layer != it->layer) otherLayer << it.key();
                    if (it->kind != QLatin1String("stroke") && goneLayers.contains(it->layer)) otherLayer << it.key();
                }
            }
            QHash<QString, QString> layerOf;  // by root
            QSet<QString> mixedRoots;
            for (const Look& copy : QList<Look>{before} + looks) {
                for (auto it = copy.rootOf.cbegin(); it != copy.rootOf.cend(); ++it) {
                    const QString layer = copy.contents.items.value(it.key()).layer;
                    if (layerOf.value(it.value(), layer) != layer) mixedRoots << it.value();
                    layerOf.insert(it.value(), layer);
                }
            }
            bool layersMixed = false;  // the same one merged into two, or into one that is gone
            QHash<QString, QString> into;
            for (const Look& copy : std::as_const(looks)) {
                for (auto it = copy.mergedInto.cbegin(); it != copy.mergedInto.cend(); ++it) {
                    layersMixed = layersMixed || goneLayers.contains(it.value()) || into.value(it.key(), it.value()) != it.value();
                    into.insert(it.key(), it.value());
                }
            }
            s_mixed += layersMixed;
            QHash<QString, QSet<QString>> layersGone;  // from pages, by anybody; a canvas is ""
            for (const Look& copy : std::as_const(looks)) {
                for (auto it = copy.contents.layers.cbegin(); it != copy.contents.layers.cend(); ++it) {
                    const QSet<QString> gone = canvas ? copy.contents.deletedPlaces : copy.contents.deleted.value(it.key());
                    for (const Look& other : QList<Look>{before} + looks) {
                        for (const QString& id : other.contents.layers.value(it.key())) {
                            if (gone.contains(id)) layersGone[it.key()] << id;
                        }
                    }
                }
            }
            const auto moved = std::count_if(looks.cbegin(), looks.cend(), [](const Look& look) { return look.moved; });
            for (const auto& [a, b, c] : {std::array{0, 1, 2}, {0, 2, 1}, {1, 2, 0}}) {
                const QString name = QStringLiteral("(%1+%2)+%3").arg(a).arg(b).arg(c);
                const QString all = copyOf(copies.path(a), name);
                if (!mergeInto(all, copies.path(b)) || !mergeInto(all, copies.path(c))) return;
                complete(before, looks, all, name + QStringLiteral(": "));
                QSet<QString> without;
                const Look there = look(all);
                for (auto it = there.rootOf.cbegin(); it != there.rootOf.cend(); ++it) {
                    if (unsure.contains(it.value())) without << it.key();
                    if (mixedRoots.contains(it.value())) otherLayer << it.key();
                }
                // The same ink, tidied or as it was written, changed by one and deleted by another:
                // it stays, but in which of the two forms, and with which colour, depends on who
                // met first. Once, in any case
                QHash<QString, QSet<QString>> forms;  // by the ink: the tidied ones
                for (const Look& copy : QList<Look>{before, there} + looks) {
                    for (auto it = copy.inkOf.cbegin(); it != copy.inkOf.cend(); ++it) forms[it.value()] << it.key();
                }
                for (auto it = forms.cbegin(); it != forms.cend(); ++it) {
                    const QSet<QString> ids = QSet<QString>(it.value()) << it.key();
                    const auto changed = [&](const Look& copy) {
                        return std::any_of(ids.cbegin(), ids.cend(), [&](const QString& id) { return copy.changed.contains(id) || copy.changed.contains(id + QStringLiteral("/says")); });
                    };
                    const auto count = [&](const Look& copy) {
                        return std::count_if(ids.cbegin(), ids.cend(), [&](const QString& id) { return copy.contents.items.contains(id); });
                    };
                    QHash<QString, int> on;  // (each page and tile is merged for itself)
                    for (const QString& id : ids) {
                        if (const auto item = there.contents.items.constFind(id); item != there.contents.items.cend()) ++on[item->place];
                    }
                    check(std::all_of(on.cbegin(), on.cend(), [](int n) { return n <= 1; }), QStringLiteral("%1: ink %2 is there tidied and as it was written").arg(name, it.key()));
                    if (std::any_of(looks.cbegin(), looks.cend(), changed) && std::any_of(looks.cbegin(), looks.cend(), [&](const Look& copy) { return count(copy) == 0; })) {
                        without += ids;
                    }
                }
                QStringList lines = seen(all, without, otherLayer, layersMixed);
                // A tile with nothing else in it is there or not, like those strokes
                QStringList places = lines.first().split(QLatin1Char(' '));
                for (const Look& copy : QList<Look>{before, there} + looks) {
                    for (auto it = copy.contents.items.cbegin(); canvas && it != copy.contents.items.cend(); ++it) {
                        if (unsure.contains(copy.rootOf.value(it.key()))) places.removeAll(it->place);
                    }
                }
                lines.first() = places.join(QLatin1Char(' '));
                for (qsizetype i = lines.size() - 1; i >= 0; --i) {
                    const bool places = lines[i].startsWith(QLatin1String("places "));
                    if (!places && !lines[i].startsWith(QLatin1String("layers of "))) continue;
                    const QString page = places ? QString() : lines[i].section(QLatin1Char(' '), 2, 2).chopped(1);
                    if (!canvas && layersGone.value(page).size() > 1) {
                        // One device has moved everything from a layer to another, which a
                        // second one has deleted: one of the two comes back
                        lines.removeAt(i);
                    } else if (moved > 1 || layersGone.contains(page)) {
                        // 06_SYNC.md: the order may be another one until all have met, and
                        // nobody can tell for sure where a deleted layer was
                        const int words = places ? 1 : 3;
                        QStringList ids = lines[i].section(QLatin1Char(' '), words).split(QLatin1Char(' '));
                        ids.sort();
                        lines[i] = lines[i].section(QLatin1Char(' '), 0, words - 1) + QLatin1Char(' ') + ids.join(QLatin1Char(' '));
                    }
                }
                if (first.isEmpty()) {
                    first = lines;
                } else {
                    sameLines(first, lines, QStringLiteral("(0+1)+2 and %1 differ").arg(name));
                }
            }
        });
        if (s_failures > 0 && fromEnvironment("SPEEDYNOTE_RANDOM_COUNT", 12) == 1) {
            qInfo().noquote() << copies.log().join(QLatin1Char('\n'));
        }
    }

    /// As it is with several devices: they meet two at a time, and go on in between.
    static void goOnMerging(quint64 number, bool canvas)
    {
        QTemporaryDir dir;
        NotebookCopies copies(folder(dir, QStringLiteral("rounds")), number + 500000, canvas, 3);
        std::mt19937_64 random(number);
        for (int round = 0; round < 6; ++round) {
            const int changing = int(random() % 3);
            check(copies.edit(changing, 12), QStringLiteral("can't be changed"));
            const int a = int(random() % 3);
            const int b = (a + 1 + int(random() % 2)) % 3;
            copies.on(a, [&] { mergeInto(copies.path(a), copies.path(b)); });
            if (random() % 2) {
                copies.on(b, [&] { mergeInto(copies.path(b), copies.path(a)); });
            }
            for (const QString& problem : NotebookContents::read(copies.path(a)).problems) {
                check(false, QStringLiteral("round %1: %2").arg(round).arg(problem));
            }
        }
        // All have met: now all have the same
        for (const auto& [a, b] : {std::pair{0, 1}, {1, 2}, {2, 0}, {0, 1}}) {
            copies.on(a, [&] { mergeInto(copies.path(a), copies.path(b)); });
            copies.on(b, [&] { mergeInto(copies.path(b), copies.path(a)); });
        }
        sameBytes(copies.path(0), copies.path(1), QStringLiteral("after all, 0 and 1 differ: "));
        sameBytes(copies.path(1), copies.path(2), QStringLiteral("after all, 1 and 2 differ: "));
        const std::unique_ptr<Document> doc = Document::loadBundle(copies.path(0));
        check(doc != nullptr, QStringLiteral("can't be opened after all"));
    }
};
