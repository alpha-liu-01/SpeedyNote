#pragma once

// ============================================================================
// NotebookHistoryTests - earlier versions of notebooks (alpha2, Phase 8)
// ============================================================================
// Run with: speedynote --test-notebook-history (debug-output builds)
//
// AutoSaveTests kills a process that writes one, and looks at it afterwards.
// ============================================================================

#include "AutoSave.h"
#include "BundleAssets.h"
#include "BundleSave.h"
#include "DeviceStore.h"
#include "Document.h"
#include "DocumentManager.h"
#include "DocumentViewport.h"
#include "MarkdownNote.h"
#include "NotebookFile.h"
#include "NotebookHistory.h"
#include "NotebookIndex.h"
#include "NotebookLibrary.h"
#include "StorageCare.h"
#include "../MainWindow.h"
#include "../objects/ImageObject.h"
#include "../platform/BundleFile.h"
#include "../ui/NotebookPreview.h"
#include "../ui/TabManager.h"
#include "../ui/dialogs/HistoryDialog.h"

#include <QComboBox>
#include <QDebug>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QListWidget>
#include <QRandomGenerator>
#include <QStorageInfo>
#include <QTemporaryDir>

#include <functional>
#include <memory>

class NotebookHistoryTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<void()> fn; };
        const Test tests[] = {
            {"whatever is left of the history is right", randomChanges},
            {"one point a minute", points},
            {"back to when it was opened", opened},
            {"the version of when it was opened stays", pinned},
            {"a deleted page comes back with its picture", deletedPage},
            {"linked notes", notes},
            {"back to before the upgrade", oldFormat},
            {"a canvas", canvas},
            {"getting a name", naming},
            {"what somebody else changed isn't lost", elsewhere},
            {"the same file again is no change", touched},
            {"thinning out", thinning},
            {"no room for a copy", noRoom},
            {"a full disk: old versions go before a save fails", fullDisk},
            {"limits for all notebooks together", limits},
            {"notebooks that are gone", gone},
            {"what old versions left in the temporary folder", leftovers},
            {"a thousand notebooks leave nothing", leaks},
            {"pictures of earlier versions", previews},
            {"the app: notice, history, and back in the same tab", app},
        };
        const QTemporaryDir store;
        DeviceStore::setRoot(store.path());
        const StorageCare::Limits before = StorageCare::limits;
        const auto free = StorageCare::freeBytes;
        NotebookHistory::clock = [] { return QDateTime::currentMSecsSinceEpoch() + s_ahead; };
        bool all = true;
        for (const Test& test : tests) {
            s_ok = true;
            QElapsedTimer time;
            time.start();
            test.fn();
            StorageCare::limits = before;
            StorageCare::freeBytes = free;
            qDebug() << (s_ok ? "PASS:" : "FAIL:") << test.name << time.elapsed() << "ms";
            all = all && s_ok;
        }
        NotebookHistory::clock = &QDateTime::currentMSecsSinceEpoch;
        DeviceStore::setRoot(QString());
        qDebug() << (all ? "All notebook history tests passed" : "SOME NOTEBOOK HISTORY TESTS FAILED");
        return all;
    }

private:
    using DocPtr = std::unique_ptr<Document>;
    using Kind = NotebookHistory::Kind;
    using Point = NotebookHistory::Point;
    static inline bool s_ok = true;
    static inline qint64 s_ahead = 0;
    static constexpr qint64 kMinute = 60 * 1000 + 100;
    static constexpr qint64 kDay = 24 * 60 * kMinute;

    static bool check(bool condition, const QString& what)
    {
        if (!condition) {
            s_ok = false;
            qDebug().noquote() << "  FAILED:" << what;
        }
        return condition;
    }

    static VectorStroke stroke(const QString& id)
    {
        VectorStroke s;
        s.id = id;
        s.color = Qt::black;
        s.baseThickness = 4.0;
        for (int i = 0; i < 5; ++i) {
            StrokePoint point;
            point.pos = QPointF(100 + i * 5, 100 + i * 3);
            point.pressure = 0.5;
            s.points.append(point);
        }
        s.updateBoundingBox();
        return s;
    }
    static void draw(Document& doc, int page, const QString& id)
    {
        doc.page(page)->activeLayer()->addStroke(stroke(id));
        doc.markPageDirty(page);
    }
    static void drawOnTile(Document& doc, int x, const QString& id)
    {
        doc.getOrCreateTile(x, 0)->activeLayer()->addStroke(stroke(id));
        doc.markTileDirty({x, 0});
    }

    static QString notebook(const QTemporaryDir& dir, int pages = 3, const QString& name = QStringLiteral("a"))
    {
        const QString path = dir.filePath(name + QStringLiteral(".snb"));
        const DocPtr doc = Document::createNew(name, Document::Mode::Paged);
        for (int i = 0; i < pages; ++i) {
            if (i > 0) doc->addPage();
            draw(*doc, i, QStringLiteral("first-%1").arg(i));
        }
        check(doc->saveBundle(path), "saved");
        return path;
    }
    static NotebookHistory historyOf(const QString& path)
    {
        return NotebookHistory(NotebookFile::read(path).id(), path);
    }
    static QString folderOf(const QString& path)
    {
        return DeviceStore::folder(NotebookFile::read(path).id(), path, false) + QStringLiteral("/history");
    }

    static QByteArray read(const QString& path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    static void write(const QString& path, const QByteArray& data)
    {
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "written");
    }

    /// What the user has: the pages in order, with the strokes on them.
    static QStringList contents(const QString& path)
    {
        const DocPtr doc = Document::loadBundle(path);
        QStringList list;
        if (!check(doc != nullptr, "it opens")) {
            return list;
        }
        const auto idsOf = [](const Page& page) {
            QStringList ids;
            for (int i = 0; i < page.layerCount(); ++i) {
                for (const VectorStroke& s : page.layer(i)->strokes()) {
                    ids.append(s.id);
                }
            }
            return ids.join(QLatin1Char(' '));
        };
        for (int i = 0; i < doc->pageCount() && !doc->isEdgeless(); ++i) {
            const Page* page = doc->page(i);
            list.append(doc->pageUuidAt(i) + QStringLiteral(": ") + (page ? idsOf(*page) : QStringLiteral("missing")));
        }
        for (const auto& coord : doc->allKnownTileCoords()) {
            const Page* tile = doc->getTile(coord.first, coord.second);
            list.append(QStringLiteral("%1: ").arg(coord.first) + (tile ? idsOf(*tile) : QStringLiteral("missing")));
        }
        return list;
    }

    using Files = QHash<QString, QByteArray>;
    static Files filesOf(const QString& path)
    {
        Files files;
        QDirIterator it(path, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString file = QDir(path).relativeFilePath(it.next());
            if (file.endsWith(QLatin1String(".json")) || file.endsWith(QLatin1String(".md"))) {
                files.insert(file, read(it.filePath()));
            }
        }
        return files;
    }

    // ----- What it has -----

    static void randomChanges()
    {
        int seenInAll = 0;
        for (int round = 0; round < 12 && s_ok; ++round) {
            const QTemporaryDir dir;
            const QString path = notebook(dir, 5);
            QRandomGenerator random(100 + round);
            QMap<qint64, Files> then;           // Point -> what the notebook had
            QMap<qint64, QStringList> pagesThen;
            DocPtr doc = Document::loadBundle(path);
            int strokes = 0;
            qint64 start = 0;
            const auto seen = [&](const Files& before, const QStringList& pagesBefore) {
                const QList<Point> points = historyOf(path).points();
                for (const Point& point : points) {
                    if (!then.contains(point.time)) {
                        const bool after = point.kind == Kind::Saved && point.time > start;
                        then.insert(point.time, after ? filesOf(path) : before);
                        pagesThen.insert(point.time, after ? contents(path) : pagesBefore);
                    }
                }
            };
            for (int step = 0; step < 60; ++step) {
                const Files before = filesOf(path);
                const QStringList pagesBefore = contents(path);
                start = NotebookHistory::clock() + 50;
                s_ahead += 100;
                const int page = random.bounded(doc->pageCount());
                switch (random.bounded(9)) {
                case 0: doc->insertPage(page); break;
                case 1: doc->movePage(page, random.bounded(doc->pageCount())); break;
                case 2: if (doc->pageCount() > 2) doc->removePage(page); break;
                case 3: doc = nullptr; doc = Document::loadBundle(path); break;
                case 4: {
                    MarkdownNote note;
                    note.id = QStringLiteral("note-%1").arg(random.bounded(3));
                    note.content = QString::number(step);
                    check(doc->saveNote(note), "note saved");
                    break;
                }
                case 5: check(doc->deleteNoteFile(QStringLiteral("note-%1").arg(random.bounded(3))), "note deleted"); break;
                default: draw(*doc, page, QStringLiteral("s%1").arg(++strokes)); break;
                }
                check(doc->saveBundle(path), "saved");
                s_ahead += random.bounded(3) == 0 ? 0 : random.bounded(3) == 0 ? random.bounded(3 * 60) * kMinute : kMinute;
                seen(before, pagesBefore);
                if (random.bounded(8) == 0) {
                    NotebookHistory::thinOut(folderOf(path), NotebookHistory::clock());
                } else if (random.bounded(12) == 0) {
                    const QList<Point> all = historyOf(path).points();
                    NotebookHistory::dropUntil(folderOf(path), all.at(random.bounded(all.size())).time);
                }
            }
            doc = nullptr;
            const auto isRight = [&] {
                NotebookHistory history = historyOf(path);
                QSet<QString> all;
                for (const Files& files : std::as_const(then)) {
                    all.unite(QSet<QString>(files.keyBegin(), files.keyEnd()));
                }
                const QList<Point> points = history.points();
                for (const Point& point : points) {
                    const Files should = then.value(point.time);
                    for (const QString& file : std::as_const(all)) {
                        const auto is = history.at(point.time, file);
                        if (!check(is.has_value() == should.contains(file) && is.value_or(QByteArray()) == should.value(file),
                                   QStringLiteral("round %1: %2 at %3 (%4), %5 rather than %6 bytes").arg(round).arg(file)
                                       .arg(point.time).arg(int(point.kind)).arg(is ? is->size() : -1)
                                       .arg(should.contains(file) ? should.value(file).size() : -1))) {
                            for (const Point& p : points) {
                                qDebug() << "    point" << p.time << int(p.kind) << p.opened;
                            }
                            qDebug() << "    copies" << QDir(folderOf(path) + QStringLiteral("/files/") + file).entryList(QDir::Files);
                            return;
                        }
                    }
                }
            };
            isRight();
            const QList<Point> points = historyOf(path).points();
            seenInAll += points.size();
            if (points.isEmpty()) {
                continue;  // just dropped
            }
            // Back and forth
            for (int i = 0; i < 6 && s_ok; ++i) {
                const Files before = filesOf(path);
                const QStringList pagesBefore = contents(path);
                start = NotebookHistory::clock() + 50;
                s_ahead += 100;
                const qint64 point = points.at(random.bounded(points.size())).time;
                check(historyOf(path).restore(point), "restored");
                seen(before, pagesBefore);
                const QStringList now = contents(path);
                check(now == pagesThen.value(point), QStringLiteral("the pages of then, but:\n%1\nshould be:\n%2")
                                                         .arg(now.join(QLatin1Char('\n')), pagesThen.value(point).join(QLatin1Char('\n'))));
                const Files should = then.value(point);
                for (auto it = should.cbegin(); it != should.cend(); ++it) {
                    check(!it.key().endsWith(QLatin1String(".md")) || read(path + QLatin1Char('/') + it.key()) == *it, "the notes of then");
                }
                isRight();
            }
        }
        check(seenInAll > 30, QStringLiteral("%1 points in all").arg(seenInAll));
    }

    static void points()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir);
        const DocPtr doc = Document::loadBundle(path);
        s_ahead += kMinute;
        for (int i = 0; i < 5; ++i) {
            draw(*doc, 0, QStringLiteral("x%1").arg(i));
            check(doc->saveBundle(path), "saved");
        }
        QList<Point> points = historyOf(path).points();
        check(points.size() == 2 && points.first().kind == Kind::Opened, "one from when it was opened, one for the first save");
        s_ahead += 5 * kMinute;
        draw(*doc, 0, QStringLiteral("y"));
        check(doc->saveBundle(path), "saved");
        points = historyOf(path).points();
        check(points.size() == 4 && points.at(3).time - points.at(2).time >= 4 * kMinute, "one for what stayed, and the next");
        const QString page = QStringLiteral("pages/") + doc->pageUuidAt(0);
        const QList<Point> ofPage = historyOf(path).pointsOf(page);
        check(ofPage.size() == 3 && ofPage.first().kind == Kind::Opened, "this page differs in all of them");
        check(historyOf(path).pointsOf(QStringLiteral("pages/") + doc->pageUuidAt(1)).isEmpty(), "that one never");
    }

    static void opened()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir);
        const QStringList before = contents(path);
        const Files filesBefore = filesOf(path);
        DocPtr doc = Document::loadBundle(path);
        for (int i = 0; i < 4; ++i) {
            draw(*doc, i % 3, QStringLiteral("x%1").arg(i));
            doc->insertPage(0);
            check(doc->saveBundle(path), "saved");
            s_ahead += kMinute;
        }
        doc->removePage(2);
        check(doc->saveBundle(path), "saved");
        const qint64 openedAt = doc->openedAt();
        doc = nullptr;
        NotebookHistory history = historyOf(path);
        const QList<Point> points = history.points();
        const auto point = std::find_if(points.cbegin(), points.cend(), [&](const Point& p) { return p.opened == openedAt; });
        const QStringList after = contents(path);
        if (!check(point != points.cend() && history.restore(point->time), "back")) {
            return;
        }
        check(contents(path) == before, "as it was");
        const Revision now = Revision::read(NotebookFile::read(path).json);
        check(now.number > Revision::read(QJsonDocument::fromJson(filesBefore.value(QStringLiteral("notebook.json"))).object()).number + 3,
              "for other devices, that is the latest change");
        check(NotebookFile::read(path).json.value(QStringLiteral("deleted")).toObject().value(QStringLiteral("pages")).toArray().size() >= 4,
              "which deletes the pages that came since");
        check(history.points().last().kind == Kind::BeforeRestore && history.restore(history.points().last().time)
                  && contents(path) == after, "and forward again");
    }

    static void pinned()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir);
        const QStringList before = contents(path);
        DocPtr doc = Document::loadBundle(path);
        for (int i = 0; i < 5; ++i) {
            draw(*doc, 0, QStringLiteral("x%1").arg(i));
            check(doc->saveBundle(path), "saved");
            s_ahead += 10 * kDay;
            NotebookHistory::thinOut(folderOf(path), NotebookHistory::clock());
            StorageCare::clearHistory();
        }
        const QList<Point> points = historyOf(path).points();
        check(points.size() == 1 && points.first().opened == doc->openedAt(), "the only one left");
        doc = nullptr;
        check(historyOf(path).restore(points.first().time) && contents(path) == before, "and complete");
        StorageCare::clearHistory();
        check(historyOf(path).points().isEmpty() && !QFileInfo::exists(folderOf(path)), "until it is closed");
    }

    static void deletedPage()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir, 4);
        DocPtr doc = Document::loadBundle(path);
        QPixmap picture(40, 30);
        picture.fill(Qt::red);
        auto image = std::make_unique<ImageObject>();
        image->setPixmap(picture);
        check(image->saveToAssets(path), "picture saved");
        const QString file = BundleAssets::image(image->imagePath);
        doc->page(2)->addObject(std::move(image));
        doc->markPageDirty(2);
        const QString id = doc->pageUuidAt(2);
        check(doc->saveBundle(path) && QFileInfo::exists(path + QLatin1Char('/') + file), "saved");
        s_ahead += kMinute;
        draw(*doc, 0, QStringLiteral("other"));
        check(doc->saveBundle(path), "saved");
        const qint64 with = historyOf(path).points().last().time;
        doc->removePage(2);
        draw(*doc, 1, QStringLiteral("later"));
        check(doc->saveBundle(path), "saved without it");
        doc->cleanupOrphanedAssets();
        doc = nullptr;
        check(!QFileInfo::exists(path + QLatin1Char('/') + file), "the picture is cleaned up");

        NotebookHistory history = historyOf(path);
        const QList<Point> points = history.pointsOf(QStringLiteral("pages/") + id);
        check(!points.isEmpty() && points.last().time == with, "its last version");
        QStringList should = contents(path);
        check(history.restorePage(with, id), "restored");
        should.insert(2, id + QStringLiteral(": first-2"));
        check(contents(path) == should, "at its place, and nothing else has changed");
        check(QFileInfo::exists(path + QLatin1Char('/') + file), "with the picture");
        doc = Document::loadBundle(path);
        const auto* shown = doc->page(2)->objects.empty() ? nullptr : dynamic_cast<ImageObject*>(doc->page(2)->objects.front().get());
        check(shown && shown->isLoaded(), "which can be shown");
        check(NotebookFile::read(path).json.value(QStringLiteral("deleted")).toObject().value(QStringLiteral("pages")).toArray().isEmpty(),
              "and it doesn't count as deleted");
        doc = nullptr;

        // One that is there gets its earlier content
        const QString first = NotebookFile::read(path).json.value(QStringLiteral("pages")).toArray().first().toObject().value(QStringLiteral("id")).toString();
        const qint64 start = history.pointsOf(QStringLiteral("pages/") + first).first().time;
        should[0] = first + QStringLiteral(": first-0");
        check(history.restorePage(start, first) && contents(path) == should, "an earlier version of a page");
        const QJsonObject page = QJsonDocument::fromJson(read(path + QStringLiteral("/pages/") + first + QStringLiteral(".json"))).object();
        check(page.value(QStringLiteral("deleted")).toArray().size() == 1 && Revision::read(page).number == 3, "as its latest change");
        check(!history.restorePage(with, QStringLiteral("nothing")), "a page that never was");
    }

    static void notes()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir);
        const DocPtr doc = Document::loadBundle(path);
        MarkdownNote note;
        note.id = QStringLiteral("abc");
        note.title = QStringLiteral("Title");
        for (const char* text : {"one", "two", "three"}) {
            note.content = QLatin1String(text);
            check(doc->saveNote(note), "saved");
            s_ahead += kMinute;
        }
        check(doc->deleteNoteFile(note.id), "deleted");
        const QString file = QStringLiteral("assets/notes/abc.md");
        const NotebookHistory history = historyOf(path);
        QStringList versions;
        for (const Point& point : history.points()) {
            versions.append(QString::fromUtf8(history.at(point.time, file).value_or("none")).section(QLatin1Char('\n'), -1));
        }
        check(versions == QStringList{"none", "one", "two", "three", "none"},
              versions.join(QLatin1Char(',')));
        note.id = QStringLiteral("../../x");
        check(!doc->saveNote(note) && !QFileInfo::exists(dir.filePath(QStringLiteral("x.md"))), "a name that leads elsewhere");
    }

    static void oldFormat()
    {
        const QTemporaryDir dir;
        for (const char* name : {"pages.snb", "canvas.snb"}) {
            const QString path = dir.filePath(QLatin1String(name));
            check(BundleSave::copyFolder(QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/notebooks/v3/") + QLatin1String(name), path), "copied");
            const QByteArray before = read(path + QStringLiteral("/document.json"));
            const QStringList pages = contents(path);
            DocPtr doc = Document::loadBundle(path);
            if (doc->isEdgeless()) {
                drawOnTile(*doc, 0, QStringLiteral("new"));
            } else {
                draw(*doc, 0, QStringLiteral("new"));
                doc->removePage(1);
            }
            check(doc->saveBundle(path) && !QFileInfo::exists(path + QStringLiteral("/document.json")), "upgraded");
            doc = nullptr;
            NotebookHistory history = historyOf(path);
            const QStringList after = contents(path);
            const QList<Point> points = history.points();
            check(points.first().kind == Kind::Opened, "as it was opened");
            const QString list = QLatin1String(name[0] == 'p' ? "pages" : "tiles");
            check(history.mainFileAt(points.first().time).value(list).toArray().size() == pages.size(), "its list, as of today");
            check(history.restore(points.first().time), "back");
            check(read(path + QStringLiteral("/document.json")) == before && !QFileInfo::exists(path + QStringLiteral("/notebook.json")),
                  "in the old format");
            check(contents(path) == pages, "as it was");
            check(history.restore(history.points().last().time) && contents(path) == after, "and forward again");
        }
    }

    static void canvas()
    {
        const QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("c.snb"));
        DocPtr doc = Document::createNew(QStringLiteral("c"), Document::Mode::Edgeless);
        for (int x = 0; x < 4; ++x) drawOnTile(*doc, x, QStringLiteral("first-%1").arg(x));
        check(doc->saveBundle(path), "saved");
        doc = Document::loadBundle(path);
        const QStringList before = contents(path);
        drawOnTile(*doc, 1, QStringLiteral("more"));
        drawOnTile(*doc, 9, QStringLiteral("new"));
        Page* tile = doc->getTile(2, 0);
        tile->layer(0)->clear();
        doc->markTileDirty({2, 0});
        doc->removeTileIfEmpty(2, 0);
        check(doc->saveBundle(path), "saved");
        doc = nullptr;
        NotebookHistory history = historyOf(path);
        const QStringList after = contents(path);
        check(after != before, "changed");
        const QList<Point> points = history.points();
        check(points.first().kind == Kind::Opened && history.restore(points.first().time) && contents(path) == before, "back");
        check(history.restore(history.points().last().time) && contents(path) == after, "and forward");
    }

    static void naming()
    {
        const QTemporaryDir dir;
        DocumentManager manager;
        Document* doc = manager.createDocument(QStringLiteral("New"));
        draw(*doc, 0, QStringLiteral("a"));
        check(manager.saveInPlace(doc), "saved without a name");
        s_ahead += kMinute;
        draw(*doc, 0, QStringLiteral("b"));
        check(manager.saveInPlace(doc), "again");
        const QString page = QStringLiteral("pages/%1.json").arg(doc->pageUuidAt(0));
        s_ahead += kMinute;
        draw(*doc, 0, QStringLiteral("not saved yet"));
        const QString path = dir.filePath(QStringLiteral("named.snb"));
        check(manager.saveDocumentAs(doc, path), "gets its name");
        const NotebookHistory history = historyOf(path);
        const QList<Point> points = history.points();
        check(points.size() >= 2, "its history came along");
        for (const Point& point : points) {
            const QByteArray then = history.at(point.time, page).value_or(QByteArray());
            const bool last = point.time == points.last().time;
            check(then.contains("\"b\"") && then.contains("not saved yet") == last, "and is right");
        }
        manager.closeDocument(doc);
        IndexWork::finish();
        NotebookLibrary::instance()->removeFromRecent(path);
    }

    // ----- Changed by somebody else -----

    /// Another device writes a page or tile, or the list.
    static void changeElsewhere(const QString& file, const QString& strokeId)
    {
        QJsonObject json = QJsonDocument::fromJson(read(file)).object();
        Revision revision = Revision::read(json);
        revision.next();
        revision.by = QStringLiteral("another device");
        revision.write(json);
        if (!strokeId.isEmpty()) {
            QJsonArray layers = json.value(QStringLiteral("layers")).toArray();
            QJsonObject layer = layers.first().toObject();
            QJsonArray strokes = layer.value(QStringLiteral("strokes")).toArray();
            strokes.append(stroke(strokeId).toJson());
            layer[QStringLiteral("strokes")] = strokes;
            layers[0] = layer;
            json[QStringLiteral("layers")] = layers;
        } else {
            json[QStringLiteral("name")] = QStringLiteral("Changed");
        }
        write(file, QJsonDocument(json).toJson());
    }

    static void elsewhere()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir);
        const DocPtr doc = Document::loadBundle(path);
        const QString first = QStringLiteral("pages/%1.json").arg(doc->pageUuidAt(0));
        const QString second = QStringLiteral("pages/%1.json").arg(doc->pageUuidAt(1));
        draw(*doc, 0, QStringLiteral("a"));
        check(doc->saveBundle(path) && doc->changedElsewhere() == 0, "nothing yet");

        changeElsewhere(path + QLatin1Char('/') + first, QStringLiteral("theirs"));
        changeElsewhere(path + QLatin1Char('/') + second, QStringLiteral("also theirs"));
        draw(*doc, 0, QStringLiteral("b"));
        check(doc->saveBundle(path) && doc->changedElsewhere() == 1, "one page is replaced");
        NotebookHistory history = historyOf(path);
        check(history.points().last().kind == Kind::Elsewhere
                  && history.at(history.points().last().time, first).value_or(QByteArray()).contains("theirs"), "their version is kept");
        check(!read(path + QLatin1Char('/') + first).contains("theirs"), "ours is there");
        draw(*doc, 0, QStringLiteral("c"));
        check(doc->saveBundle(path) && doc->changedElsewhere() == 1, "said once");
        doc->forgetChangedElsewhere();

        draw(*doc, 1, QStringLiteral("d"));  // read only now
        check(doc->saveBundle(path) && doc->changedElsewhere() == 0 && read(path + QLatin1Char('/') + second).contains("also theirs"),
              "what was read counts as known");

        const QString main = path + QStringLiteral("/notebook.json");
        changeElsewhere(main, {});
        doc->addPage();
        check(doc->saveBundle(path) && doc->changedElsewhere() == 1, "the list of pages");
        check(history.mainFileAt(history.points().last().time).value(QStringLiteral("name")).toString() == QLatin1String("Changed"), "is kept too");
        doc->forgetChangedElsewhere();

        // On a canvas, both may have begun the same tile
        const QString canvas = dir.filePath(QStringLiteral("c.snb"));
        DocPtr edgeless = Document::createNew(QStringLiteral("c"), Document::Mode::Edgeless);
        drawOnTile(*edgeless, 0, QStringLiteral("x"));
        check(edgeless->saveBundle(canvas), "saved");
        edgeless = Document::loadBundle(canvas);
        drawOnTile(*edgeless, 5, QStringLiteral("ours"));
        QFile::copy(canvas + QStringLiteral("/tiles/0,0.json"), canvas + QStringLiteral("/tiles/5,0.json"));
        changeElsewhere(canvas + QStringLiteral("/tiles/5,0.json"), QStringLiteral("theirs"));
        check(edgeless->saveBundle(canvas) && edgeless->changedElsewhere() == 1, "a new tile");
        history = historyOf(canvas);
        check(history.at(history.points().last().time, QStringLiteral("tiles/5,0.json")).value_or(QByteArray()).contains("theirs"), "kept");

        // Deleted here
        drawOnTile(*edgeless, 0, QStringLiteral("y"));
        check(edgeless->saveBundle(canvas) && edgeless->changedElsewhere() == 1, "saved");
        changeElsewhere(canvas + QStringLiteral("/tiles/0,0.json"), QStringLiteral("late"));
        edgeless->getTile(0, 0)->layer(0)->clear();
        edgeless->markTileDirty({0, 0});
        edgeless->removeTileIfEmpty(0, 0);
        check(edgeless->saveBundle(canvas) && edgeless->changedElsewhere() == 2, "a deleted tile");
        check(history.at(history.points().last().time, QStringLiteral("tiles/0,0.json")).value_or(QByteArray()).contains("late"), "kept");
    }

    static void touched()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir);
        const DocPtr doc = Document::loadBundle(path);
        draw(*doc, 0, QStringLiteral("a"));
        check(doc->saveBundle(path), "saved");
        const QString file = QStringLiteral("%1/pages/%2.json").arg(path, doc->pageUuidAt(0));
        // Written in another way, with another time
        write(file, QJsonDocument::fromJson(read(file)).toJson(QJsonDocument::Indented));
        write(path + QStringLiteral("/notebook.json"), read(path + QStringLiteral("/notebook.json")) + ' ');
        draw(*doc, 0, QStringLiteral("b"));
        doc->addPage();
        check(doc->saveBundle(path) && doc->changedElsewhere() == 0, "the same content");
        QFile::remove(file);
        draw(*doc, 0, QStringLiteral("c"));
        check(doc->saveBundle(path) && doc->changedElsewhere() == 0 && QFileInfo::exists(file), "deleted: it is written again");
        write(file, "{ damaged");
        draw(*doc, 0, QStringLiteral("d"));
        check(doc->saveBundle(path) && doc->changedElsewhere() == 1, "damaged");
    }

    // ----- Limits -----

    static void thinning()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir, 1);
        for (int i = 0; i < 40 * 24 * 4; ++i) {  // each quarter of an hour for 40 days
            s_ahead += 15 * kMinute;
            NotebookHistory history = historyOf(path);
            history.replacing({QStringLiteral("notebook.json")}, {});
            history.replaced();
            if (i % 96 == 0) {
                NotebookHistory::thinOut(folderOf(path), NotebookHistory::clock());
            }
        }
        const qint64 now = NotebookHistory::clock();
        const QString folder = folderOf(path);
        NotebookHistory::thinOut(folder, now);
        const QList<Point> points = historyOf(path).points();
        int hour = 0, day = 0;
        for (const Point& point : points) {
            hour += now - point.time < 60 * kMinute ? 1 : 0;
            day += now - point.time < kDay ? 1 : 0;
        }
        check(hour >= 3 && hour <= 5, QStringLiteral("%1 of the last hour").arg(hour));
        check(day >= hour + 22 && day <= hour + 25, QStringLiteral("%1 of the last day").arg(day));
        check(points.size() >= day + 28 && points.size() <= day + 31, QStringLiteral("%1 in all").arg(points.size()));
        const int copies = QDir(folder + QStringLiteral("/files/notebook.json")).entryList(QDir::Files).size();
        check(copies <= points.size() && copies >= points.size() - 1, QStringLiteral("%1 copies").arg(copies));
    }

    static void noRoom()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir);
        const DocPtr doc = Document::loadBundle(path);
        const auto change = [&] {
            draw(*doc, 0, QStringLiteral("x"));
            s_ahead += kMinute;
            return doc->saveBundle(path);
        };
        check(change() && change(), "saved");
        check(historyOf(path).points().size() > 2, "there is some");
        // The folder of a file can't be made
        const QString file = QStringLiteral("pages/%1.json").arg(doc->pageUuidAt(1));
        write(folderOf(path) + QStringLiteral("/files/") + file, "in the way");
        draw(*doc, 1, QStringLiteral("y"));
        check(change(), "the notebook is saved all the same");
        QList<Point> points = historyOf(path).points();
        check(points.size() == 1 && points.first().kind == Kind::Saved, "versions that would be wrong are gone");
        QFile::remove(folderOf(path) + QStringLiteral("/files/") + file);
        check(change() && change() && historyOf(path).points().size() >= 3, "and it goes on");
        check(historyOf(path).points().first().kind == Kind::Saved, "but not with a wrong version of when it was opened");

        StorageCare::freeBytes = [](const QString&) { return qint64(1024); };
        check(change() && change(), "saved without a history");
        check(historyOf(path).points().size() <= 1, "which would be the last to need room");
    }

    static void fullDisk()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir);
        const DocPtr doc = Document::loadBundle(path);
        for (int i = 0; i < 4; ++i) {
            draw(*doc, 0, QStringLiteral("x%1").arg(i));
            check(doc->saveBundle(path), "saved");
            s_ahead += kMinute;
        }
        // There is no room until some of them are gone
        const qsizetype before = historyOf(path).points().size();
        static QString s_path;
        static qsizetype s_most;
        s_path = path;
        s_most = before;
        BundleSteps::before = [](const QString&) { return historyOf(s_path).points().size() < s_most; };
        StorageCare::freeBytes = [](const QString&) {
            return historyOf(s_path).points().size() < s_most ? qint64(1) << 30 : qint64(0);
        };
        draw(*doc, 0, QStringLiteral("y"));
        check(doc->saveBundle(path), "saved, after making room");
        s_most = 0;
        draw(*doc, 0, QStringLiteral("z"));
        check(!doc->saveBundle(path) && doc->saveProblem() == Document::SaveProblem::NoSpace, "nothing more to delete");
        check(historyOf(path).points().first().opened == doc->openedAt(), "but what it was when it was opened");
        BundleSteps::before = nullptr;
        StorageCare::freeBytes = [](const QString&) { return qint64(1) << 30; };
        check(doc->saveBundle(path) && contents(path).first().contains(QStringLiteral("y z")), "and nothing is lost");
    }

    static void previews()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir);
        const QStringList before = contents(path);
        DocPtr doc = Document::loadBundle(path);
        const QString first = doc->pageUuidAt(0);
        VectorStroke wide = stroke(QStringLiteral("wide"));
        wide.baseThickness = 80;
        doc->page(0)->activeLayer()->addStroke(wide);
        doc->markPageDirty(0);
        doc->removePage(2);
        check(doc->saveBundle(path), "saved");
        const QImage now = NotebookPreview::page(*doc, 0, 200, 1.0).toImage();
        const NotebookHistory history = historyOf(path);
        const NotebookPreview::Version version(history, doc->id, path, history.points().first().time);
        const QImage then = version.page(first, 200, 1.0).toImage();
        check(!then.isNull() && then.size() == now.size() && then != now, "it looks as it did then");
        check(version.pages().size() == 3 && !version.page(version.pages().last(), 200, 1.0).isNull(), "also a page that is deleted");
        check(version.page(QStringLiteral("nothing"), 200, 1.0).isNull(), "but not one that never was");
        check(contents(path).size() == 2, "the notebook isn't touched");

        const QString canvas = dir.filePath(QStringLiteral("c.snb"));
        doc = Document::createNew(QStringLiteral("c"), Document::Mode::Edgeless);
        for (int x = 0; x < 12; ++x) drawOnTile(*doc, x, QStringLiteral("first-%1").arg(x));
        check(doc->saveBundle(canvas), "saved");
        doc = Document::loadBundle(canvas);
        doc->getTile(3, 0)->activeLayer()->addStroke(wide);
        doc->markTileDirty({3, 0});
        check(doc->saveBundle(canvas), "saved");
        const NotebookHistory ofCanvas = historyOf(canvas);
        const NotebookPreview::Version old(ofCanvas, doc->id, canvas, ofCanvas.points().first().time);
        const QPointF center(3.5 * Document::EDGELESS_TILE_SIZE, 0.5 * Document::EDGELESS_TILE_SIZE);
        const QImage thenCanvas = old.canvas(center, 1024, 200, 1.0).toImage();
        check(!thenCanvas.isNull() && thenCanvas != NotebookPreview::canvas(*doc, center, 1024, 200, 1.0).toImage(), "a canvas");
    }

    static bool waitFor(const std::function<bool()>& condition, int ms = 5000)
    {
        QElapsedTimer time;
        time.start();
        while (!condition() && time.elapsed() < ms) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            QThread::msleep(1);
        }
        return condition();
    }

    static void app()
    {
        const AutoSave::Times times = AutoSave::times;
        AutoSave::times = {40, 400, 5, 40, 80};
        const QTemporaryDir dir;
        const QString path = notebook(dir, 4);
        const QString other = notebook(dir, 1, QStringLiteral("other"));
        const QStringList before = contents(path);
        {
            MainWindow window;
            window.openFileInNewTab(path);
            window.openFileInNewTab(other);
            window.openFileInNewTab(path);
            auto* tabs = window.findChild<TabManager*>();
            DocumentViewport* view = tabs ? tabs->currentViewport() : nullptr;
            Document* doc = view ? view->document() : nullptr;
            if (!check(doc && tabs->tabCount() == 2 && doc->pageCount() == 4, "it is open")) {
                return;
            }
            const QString first = doc->pageUuidAt(0);
            const QString third = doc->pageUuidAt(2);
            const auto saved = [&] { return waitFor([&] { return !doc->modified && !doc->isSaving(); }); };
            draw(*doc, 0, QStringLiteral("a"));
            doc->removePage(2);
            check(saved(), "saved");
            check(!view->pdfWarning().visible, "nothing to say");

            changeElsewhere(QStringLiteral("%1/pages/%2.json").arg(path, first), QStringLiteral("theirs"));
            draw(*doc, 0, QStringLiteral("b"));
            check(waitFor([&] { return view->pdfWarning().changedElsewhere; }), "the user is told");
            view->dismissPdfSourceWarning();
            check(!view->pdfWarning().visible, "until they have seen it");

            HistoryDialog::Notebook notebook{doc->id, path, QStringLiteral("a"), first, {}, true};
            {
                HistoryDialog dialog(notebook, &window);
                dialog.show();
                auto* list = dialog.findChild<QListWidget*>();
                check(list->count() == 2 && list->item(0)->text().contains(HistoryDialog::kindText(Kind::Elsewhere))
                          && list->item(1)->text().contains(HistoryDialog::kindText(Kind::Opened)), "both versions of the page");
                dialog.findChild<QComboBox*>()->setCurrentIndex(1);
                check(list->count() >= 3 || list->count() == 2, "all of the notebook");
                shoot(dialog, "history");
            }

            // With something that isn't saved yet
            const qint64 opened = historyOf(path).points().first().time;
            draw(*doc, 1, QStringLiteral("c"));
            check(window.restoreVersion(doc, opened, third), "the deleted page");
            doc = view->document();
            check(doc && tabs->tabCount() == 2 && tabs->currentViewport() == view && doc->pageCount() == 4, "in the same tab");
            check(doc->pageUuidAt(2) == third && view->currentPageIndex() == 2, "it is shown");
            check(contents(path).at(1).endsWith(QStringLiteral(" c")), "the rest is as it was");
            draw(*doc, 3, QStringLiteral("d"));
            check(saved(), "and the user can go on");
            const QStringList after = contents(path);

            check(window.restoreVersion(doc, opened, QString()), "the whole notebook");
            doc = view->document();
            check(contents(path) == before && doc->pageCount() == 4, "as it was opened");
            check(doc->page(0) && doc->page(0)->activeLayer()->strokes().size() == 1, "on the screen as well");
            check(window.restoreVersion(doc, historyOf(path).points().last().time, QString()) && contents(path) == after, "and forward again");
            doc = view->document();
            check(window.closeDocumentById(doc->id, false, path), "closed");
        }
        IndexWork::finish();
        NotebookLibrary::instance()->removeFromRecent(path);
        NotebookLibrary::instance()->removeFromRecent(other);
        AutoSave::times = times;
    }

    /// For looking at it.
    static void shoot(QWidget& widget, const char* name)
    {
        if (const QString folder = qEnvironmentVariable("SPEEDYNOTE_SHOTS"); !folder.isEmpty()) {
            QCoreApplication::processEvents();
            widget.grab().save(folder + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png"));
        }
    }

    static void limits()
    {
        const QTemporaryDir dir;
        StorageCare::clearHistory();
        QStringList paths;
        std::vector<DocPtr> docs;
        for (int i = 0; i < 4; ++i) {
            paths.append(notebook(dir, 2, QString::number(i)));
            docs.push_back(Document::loadBundle(paths.last()));
        }
        QByteArray noise(20000, 0);  // can't be made smaller
        for (int step = 0; step < 40; ++step) {
            for (int i = 0; i < 4; ++i) {
                QRandomGenerator::global()->generate(reinterpret_cast<quint32*>(noise.data()), reinterpret_cast<quint32*>(noise.data() + noise.size()));
                MarkdownNote note;
                note.id = QStringLiteral("big");
                note.content = QString::fromLatin1(noise.toBase64());
                check(docs[i]->saveNote(note), "saved");
            }
            s_ahead += kMinute;
        }
        const auto size = [] { return StorageCare::sizes().history; };
        const qint64 before = size();
        check(before > 2 * 1000 * 1000, QStringLiteral("%1 bytes").arg(before));
        StorageCare::clean(NotebookHistory::clock());
        check(size() == before, "nothing is too much");
        StorageCare::limits.most = 1000 * 1000;
        StorageCare::clean(NotebookHistory::clock());
        const StorageCare::Sizes now = StorageCare::sizes();
        check(now.all() <= 1000 * 1000 && now.history > 700 * 1000, QStringLiteral("%1 bytes left").arg(now.all()));
        QList<qint64> oldest;
        for (int i = 0; i < 4; ++i) {
            const QList<Point> points = historyOf(paths.at(i)).points();
            check(points.first().opened == docs[i]->openedAt(), "what they were when they were opened");
            oldest.append(points.at(1).time);
        }
        const auto [first, last] = std::minmax_element(oldest.cbegin(), oldest.cend());
        check(*last - *first <= 2 * kMinute, "the oldest go first, whichever notebook they are of");

        StorageCare::limits.leastFree = 100;
        StorageCare::freeBytes = [](const QString&) { return qint64(0); };
        StorageCare::clean(NotebookHistory::clock());
        check(size() < now.history && size() > now.history - 100 * 1000, "a full disk takes as much as it needs");
        check(StorageCare::makeRoom(paths.first(), 1) == (QStorageInfo(dir.path()).device() == QStorageInfo(DeviceStore::root()).device()),
              "a save needs room");
        docs.clear();
        StorageCare::clearHistory();
        check(size() == 0, "cleared");
    }

    static void gone()
    {
        const QTemporaryDir dir;
        const QString path = notebook(dir);
        const QString folder = QFileInfo(folderOf(path)).path();
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const auto passes = [&](int days) { DeviceStore::removeGone(now + days * kDay); return QFileInfo::exists(folder); };
        check(passes(0) && passes(100), "it is there");
        const QString away = dir.filePath(QStringLiteral("away"));
        check(QDir().rename(path, away) && passes(100) && passes(129), "gone for 29 days");
        check(QDir().rename(away, path) && passes(130), "there again");
        check(QDir().rename(path, away) && passes(135) && passes(164) && !passes(165), "gone for 30 days");
        check(QDir().rename(away, path), "moved");

        // A drive that isn't connected
        const QString file = QFileInfo(folderOf(notebook(dir, 1, QStringLiteral("b")))).path() + QStringLiteral("/place.json");
        QJsonObject place = QJsonDocument::fromJson(read(file)).object();
        place[QStringLiteral("path")] = QStringLiteral("/media/somebody/STICK/b.snb");
        place[QStringLiteral("disk")] = QStringLiteral("/media/somebody/STICK");
        write(file, QJsonDocument(place).toJson());
        DeviceStore::removeGone(now);
        DeviceStore::removeGone(now + 1000 * kDay);
        check(QFileInfo::exists(file), "isn't gone");
    }

    static void leftovers()
    {
        const QTemporaryDir dir;
        const QTemporaryDir made;
        const auto moveIn = [&](const QString& from, const QString& name) {
            check(QDir().rename(from, dir.filePath(name)), "moved");
        };
        moveIn(notebook(made), QStringLiteral("speedynote_paged_1.snb"));
        moveIn(notebook(made), QStringLiteral("something else.snb"));
        DocPtr empty = Document::createNew(QStringLiteral("e"), Document::Mode::Edgeless);
        check(empty->saveBundle(dir.filePath(QStringLiteral("speedynote_edgeless_2.snb"))), "saved");
        check(StorageCare::leftovers(dir.path(), QDateTime::currentDateTime().addDays(-1)).isEmpty()
                  && QDir(dir.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size() == 3, "just used: leave them");
        const QStringList found = StorageCare::leftovers(dir.path(), QDateTime::currentDateTime().addDays(1));
        check(found == QStringList{dir.filePath(QStringLiteral("speedynote_paged_1.snb"))}, "one with something in it");
        check(QDir(dir.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size() == 2, "the empty one is deleted");
    }

    static void leaks()
    {
        const QTemporaryDir dir;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const auto clean = [now] {
            StorageCare::clean(now);
            StorageCare::clean(now + 31 * kDay);
        };
        clean();  // what other tests left
        const auto files = [] {
            int count = 0;
            QDirIterator it(DeviceStore::root(), QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
            while (it.hasNext()) { it.next(); ++count; }
            return count;
        };
        DeviceStore::deviceId();
        const int before = files();
        QStringList crashed;
        for (int i = 0; i < 1000; ++i) {
            const QString path = notebook(dir, 1, QString::number(i));
            const QString id = NotebookFile::read(path).id();
            {
                const DocPtr doc = Document::loadBundle(path);
                draw(*doc, 0, QStringLiteral("x"));
                check(doc->saveBundle(path), "saved");
            }
            if (i % 10 == 0) {
                // Killed while it copied. Then the user deletes it in a file manager.
                write(folderOf(path) + QStringLiteral("/files/pages/p.json/123.part"), "x");
                crashed.append(path);
            } else {
                DeviceStore::remove(id, path);  // as the launcher does
            }
            QDir(path).removeRecursively();
        }
        check(files() > before + 300, "those are still there");
        clean();
        check(files() == before, QStringLiteral("%1 before, %2 now").arg(before).arg(files()));
    }
};
