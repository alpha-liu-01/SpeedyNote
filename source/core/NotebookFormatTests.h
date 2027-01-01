#pragma once

// ============================================================================
// NotebookFormatTests - format 4: the main file, the upgrade, reading only
// ============================================================================
// Command: speedynote --test-notebook-format
//
// Crashes during a save, also during the upgrade, are in BundleSaveTests. That
// nothing unknown gets lost is in FutureNotebookTests.
// ============================================================================

#include "../viewport/TestCanvas.h"
#include "../app/Notebooks.h"
#include "DeviceStore.h"
#include "Document.h"
#include "AutoSave.h"
#include "BundleSave.h"
#include "DocumentManager.h"
#include "DocumentViewport.h"
#include "NotebookFile.h"
#include "NotebookLibrary.h"
#include "NotebookUpgrade.h"
#include "Page.h"
#include "Revision.h"
#include "../batch/BundleDiscovery.h"
#include "../objects/LinkObject.h"
#include "../objects/TextBoxObject.h"
#include "../sharing/NotebookExporter.h"
#include "../sharing/NotebookImporter.h"

#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>

#include <functional>
#include <memory>

class NotebookFormatTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; void (*fn)(); };
        const Test tests[] = {
            {"the main file is written only if it changed", mainFileOnlyIfChanged},
            {"revisions, and what was deleted", revisions},
            {"the time of a change", times},
            {"objects follow their layer", layerIds},
            {"objects of older tiles, too", oldLayerNumbers},
            {"layers that are gone, or not there yet", goneLayers},
            {"a copied layer keeps its strokes", duplicatedLayer},
            {"above all layers stays above", aboveAll},
            {"a copied page keeps its layers", copiedPage},
            {"deleted pages and tiles stay deleted", deletedStaysDeleted},
            {"reading doesn't upgrade", readingChangesNothing},
            {"the first change upgrades, with a copy", firstChange},
            {"without space for the copy nothing changes", noSpace},
            {"changes are kept without an upgrade", keptWithoutUpgrade},
            {"a copy that wasn't finished", unfinishedCopy},
            {"a copy inside the app", copyInsideApp},
            {"both main files", bothFiles},
            {"notebooks that are too new", tooNew},
            {"notebooks that can only be read", readOnly},
            {"the canvas of a notebook that can only be read", readOnlyCanvas},
            {"a link to a note that isn't there", missingNote},
            {"what stays on the device", deviceStore},
            {"the view locks stay on this device", viewLocks},
            {"PDFs are found again", pdfPaths},
            {"packages", packages},
            {"what the launcher knows", library},
        };
        bool all = true;
        for (const Test& test : tests) {
            s_ok = true;
            QElapsedTimer time;
            time.start();
            test.fn();
            NotebookUpgrade::testAvailableBytes = -1;
            qDebug() << (s_ok ? "PASS:" : "FAIL:") << test.name << time.elapsed() << "ms";
            all = all && s_ok;
        }
        qDebug() << (all ? "All notebook format tests passed" : "SOME NOTEBOOK FORMAT TESTS FAILED");
        return all;
    }

private:
    using DocPtr = std::unique_ptr<Document>;
    static inline bool s_ok = true;

    static bool check(bool ok, const QString& what)
    {
        if (!ok) {
            s_ok = false;
            qDebug().noquote() << "  FAILED:" << what;
        }
        return ok;
    }

    // ----- Files -----

    static QByteArray bytes(const QString& file)
    {
        QFile f(file);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }

    static QJsonObject json(const QString& file) { return QJsonDocument::fromJson(bytes(file)).object(); }

    static void write(const QString& file, const QByteArray& data)
    {
        QDir().mkpath(QFileInfo(file).absolutePath());
        QFile f(file);
        check(f.open(QIODevice::WriteOnly) && f.write(data) == data.size(), "wrote " + file);
    }

    static void change(const QString& file, const std::function<void(QJsonObject&)>& fn)
    {
        QJsonObject object = json(file);
        check(!object.isEmpty(), "read " + file);
        fn(object);
        write(file, QJsonDocument(object).toJson());
    }

    static QMap<QString, QByteArray> files(const QString& folder)
    {
        QMap<QString, QByteArray> all;
        QDirIterator it(folder, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString file = it.next();
            all.insert(file.mid(folder.size() + 1), bytes(file));
        }
        return all;
    }

    static QString mainFile(const QString& path) { return path + QStringLiteral("/notebook.json"); }

    // ----- Notebooks -----

    static VectorStroke stroke(const QString& id)
    {
        VectorStroke s;
        s.id = id;
        StrokePoint a, b;
        a.pos = QPointF(10, 10);
        b.pos = QPointF(60, 40);
        s.points = {a, b};
        s.updateBoundingBox();
        return s;
    }

    static InsertedObject* addBox(Page* page, const QString& id, int layer)
    {
        auto box = std::make_unique<TextBoxObject>();
        box->id = id;
        box->text = id;
        box->size = QSizeF(80, 30);
        box->setLayerAffinity(layer - 1);
        InsertedObject* raw = box.get();
        page->addObject(std::move(box));
        return raw;
    }

    static InsertedObject* find(Page* page, const QString& id)
    {
        for (const auto& object : page->objects) {
            if (object->id == id) {
                return object.get();
            }
        }
        check(false, id + " is there");
        return nullptr;
    }

    /// Name of the layer the object belongs to.
    static QString layerOf(Page* page, const QString& id)
    {
        const InsertedObject* object = find(page, id);
        const VectorLayer* layer = object ? page->layer(object->layerAffinity + 1) : nullptr;
        return layer ? layer->name : QStringLiteral("(above all)");
    }

    static DocPtr makePages(const QString& path, int pages = 3)
    {
        DocPtr doc = Document::createNew(QStringLiteral("pages"));
        while (doc->pageCount() < pages) {
            doc->addPage();
        }
        for (int i = 0; i < pages; ++i) {
            doc->page(i)->activeLayer()->addStroke(stroke(QStringLiteral("s%1").arg(i)));
            doc->markPageDirty(i);
        }
        check(doc->saveBundle(path), "saved");
        return doc;
    }

    /// Layers A, B, C, and in tile (0,0) and (5,5) a box and a stroke on each.
    static DocPtr makeCanvas(const QString& path)
    {
        DocPtr doc = Document::createNew(QStringLiteral("canvas"), Document::Mode::Edgeless);
        doc->setEdgelessLayerName(0, QStringLiteral("A"));
        doc->addEdgelessLayer(QStringLiteral("B"));
        doc->addEdgelessLayer(QStringLiteral("C"));
        for (const Document::TileCoord tile : {Document::TileCoord(0, 0), Document::TileCoord(5, 5)}) {
            Page* page = doc->getOrCreateTile(tile.first, tile.second);
            for (int i = 0; i < 3; ++i) {
                const QString name(QLatin1Char(static_cast<char>('a' + i)));
                addBox(page, name, i);
                page->layer(i)->addStroke(stroke(name));
            }
            addBox(page, QStringLiteral("top"), 3);
            doc->markTileDirty(tile);
        }
        check(doc->saveBundle(path), "saved");
        return doc;
    }

    static bool copyFolder(const QString& from, const QString& to) { return BundleSave::copyFolder(from, to); }

    /// One of the notebooks that 1.6.3 wrote, and the PDF next to it.
    static QString oldNotebook(const QTemporaryDir& dir, const QString& name)
    {
        const QString folder = QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/notebooks/v3/");
        const QString path = dir.filePath(QStringLiteral("notes/") + name);
        check(copyFolder(folder + name, path), "copied");
        QFile::copy(folder + QStringLiteral("paper.pdf"), dir.filePath(QStringLiteral("notes/paper.pdf")));
        return path;
    }

    static QString copyOf(const QString& path)
    {
        return QFileInfo(path).absolutePath() + QStringLiteral("/SpeedyNote 1.x copies/")
            + QFileInfo(path).fileName();
    }

    static void drawOn(Document& doc, int page, const QString& id)
    {
        doc.page(page)->activeLayer()->addStroke(stroke(id));
        doc.markPageDirty(page);
    }

    // ----- The main file -----

    static void mainFileOnlyIfChanged()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = makePages(path);
        QByteArray before = bytes(mainFile(path));
        const auto written = [&](const char* what, bool expected) {
            check(doc->saveBundle(path), "saved");
            const QByteArray after = bytes(mainFile(path));
            check((after != before) == expected,
                  QStringLiteral("%1: main file %2").arg(QLatin1String(what), expected ? "written" : "left alone"));
            before = after;
        };
        drawOn(*doc, 1, QStringLiteral("new"));
        written("a stroke", false);
        doc->lastAccessedPage = 2;
        written("another page in view", false);
        doc->addPage();
        written("a page more", true);
        doc->movePage(0, 2);
        written("a page moved", true);
        doc->removePage(1);
        written("a page less", true);
        doc->setPageSize(0, QSizeF(300, 300));
        written("another size", true);
        doc->name = QStringLiteral("other");
        written("another name", true);
        doc->defaultGridSpacing = 7;
        written("another background for new pages", true);
        doc->pdfInvertDarkOverride = 1;
        written("a setting for its PDF", true);
        doc->ocrAlso = QStringList{QStringLiteral("korean")};
        written("another language", true);
        doc->page(0)->isBookmarked = true;
        doc->markPageDirty(0);
        written("a bookmark", false);
        written("nothing", false);
        doc = Document::loadBundle(path);
        drawOn(*doc, 1, QStringLiteral("newer"));
        written("a stroke after opening it again", false);

        DocPtr canvas = makeCanvas(dir.filePath(QStringLiteral("c.snb")));
        canvas = Document::loadBundle(canvas->bundlePath());
        const QString file = mainFile(canvas->bundlePath());
        before = bytes(file);
        canvas->getTile(0, 0)->layer(0)->addStroke(stroke(QStringLiteral("x")));
        canvas->markTileDirty({0, 0});
        canvas->setEdgelessLastPosition(QPointF(500, 500));
        canvas->setEdgelessActiveLayerIndex(1);
        check(canvas->saveBundle(canvas->bundlePath()) && bytes(file) == before, "a stroke on a canvas");
        canvas->getOrCreateTile(1, 1)->layer(0)->addStroke(stroke(QStringLiteral("y")));
        canvas->markTileDirty({1, 1});
        check(canvas->saveBundle(canvas->bundlePath()) && bytes(file) != before, "a tile more");
        before = bytes(file);
        // A tile that left memory before the save is in no list yet
        canvas->getOrCreateTile(2, 2)->layer(0)->addStroke(stroke(QStringLiteral("z")));
        canvas->markTileDirty({2, 2});
        canvas->evictTile({2, 2});
        check(canvas->saveBundle(canvas->bundlePath()) && bytes(file) != before, "a tile that was written early");
        canvas->setEdgelessLayerVisible(0, false);
        before = bytes(file);
        const auto tiles = files(canvas->bundlePath() + QStringLiteral("/tiles"));
        check(canvas->saveBundle(canvas->bundlePath()) && bytes(file) != before, "a hidden layer");
        check(files(canvas->bundlePath() + QStringLiteral("/tiles")) == tiles, "which is nothing of the tiles");
        check(Document::loadBundle(canvas->bundlePath())->tileIndexCount() == 4, "four tiles");
    }

    static void revisions()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = makePages(path);
        const auto pageFile = [&](int page) {
            return json(path + QStringLiteral("/pages/%1.json").arg(doc->pageUuidAt(page)));
        };
        const auto rev = [](const QJsonObject& object) { return object.value(QStringLiteral("rev")).toInt(); };
        check(rev(pageFile(0)) == 1 && rev(json(mainFile(path))) == 1, "the first one");
        check(pageFile(0).value(QStringLiteral("modified_by")).toString() == DeviceStore::deviceId()
                  && !DeviceStore::deviceId().isEmpty(), "by this device");
        const QByteArray other = bytes(path + QStringLiteral("/pages/%1.json").arg(doc->pageUuidAt(1)));

        doc = Document::loadBundle(path);
        drawOn(*doc, 0, QStringLiteral("more"));
        check(doc->saveBundle(path) && rev(pageFile(0)) == 2, "the next one");
        check(bytes(path + QStringLiteral("/pages/%1.json").arg(doc->pageUuidAt(1))) == other,
              "not of a page that wasn't changed");
        check(!pageFile(0).contains(QStringLiteral("deleted")), "nothing is deleted");

        const VectorStroke gone = doc->page(0)->activeLayer()->strokes().first();
        doc->page(0)->activeLayer()->strokes().removeFirst();
        doc->markPageDirty(0);
        check(doc->saveBundle(path), "saved");
        const auto deletedIds = [&] {
            QStringList ids;
            const QJsonArray groups = pageFile(0).value(QStringLiteral("deleted")).toArray();
            for (const auto& group : groups) {
                check(group.toObject().value(QStringLiteral("at")).toString().size() >= 24
                          && group.toObject().value(QStringLiteral("by")).toString() == DeviceStore::deviceId(),
                      "when, and by whom");
                const QJsonArray list = group.toObject().value(QStringLiteral("ids")).toArray();
                for (const auto& id : list) {
                    ids.append(id.toString());
                }
            }
            return ids;
        };
        check(deletedIds() == QStringList{gone.id}, "a stroke that was erased is noted");
        doc = Document::loadBundle(path);
        doc->page(0)->activeLayer()->addStroke(gone);
        drawOn(*doc, 0, QStringLiteral("temporary"));
        check(doc->saveBundle(path) && deletedIds().isEmpty(), "undone, it isn't any more");

        // Page files have the time of this device as well
        change(path + QStringLiteral("/pages/%1.json").arg(doc->pageUuidAt(0)), [](QJsonObject& page) {
            page[QStringLiteral("deleted")] = QJsonArray{QJsonObject{
                {QStringLiteral("at"), QStringLiteral("2020-01-01T00:00:00.000Z")},
                {QStringLiteral("ids"), QJsonArray{QStringLiteral("long ago")}}}};
        });
        doc = Document::loadBundle(path);
        drawOn(*doc, 0, QStringLiteral("again"));
        check(doc->saveBundle(path) && deletedIds().isEmpty(), "and is forgotten after some months");
    }

    static void times()
    {
        const QDateTime now = QDateTime::fromString(QStringLiteral("2026-12-25T12:00:00.500Z"), Qt::ISODateWithMs);
        const auto after = [&](const char* previous) {
            return Revision::timeAfter(QLatin1String(previous), now);
        };
        const QString plain = QStringLiteral("2026-12-25T12:00:00.500Z");
        check(after("") == plain && after("nonsense") == plain, "the time of this device");
        check(after("2026-12-25T11:59:59.999Z") == plain, "later than an earlier change");
        check(after("2026-12-25T12:00:00.500Z") == plain + QStringLiteral("/0001")
                  && after("2026-12-25T12:00:00.500Z/0041") == plain + QStringLiteral("/0042"), "in the same moment");
        check(after("2026-12-25T15:00:00.000Z") == QLatin1String("2026-12-25T15:00:00.000Z/0001"),
              "a slow clock doesn't make it look older");
        check(after("2099-01-01T00:00:00.000Z") == plain, "a clock that is years ahead isn't followed");
        check(plain < plain + QStringLiteral("/0001") && after("2026-12-25T15:00:00.000Z") > plain,
              "they compare as text");
    }

    // ----- Layers -----

    static void layerIds()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("c.snb"));
        makeCanvas(path);
        DocPtr doc = Document::loadBundle(path);
        doc->getTile(0, 0);  // the other one isn't loaded
        const auto tiles = files(path + QStringLiteral("/tiles"));
        check(!json(path + QStringLiteral("/tiles/0,0.json")).value(QStringLiteral("objects")).toArray().at(0)
                   .toObject().contains(QStringLiteral("layerAffinity")), "no numbers");
        check(doc->moveEdgelessLayer(2, 0) && doc->saveBundle(path), "C goes down");
        check(files(path + QStringLiteral("/tiles")) == tiles, "that changes no tile");
        const auto right = [&](Document& d, const QString& when) {
            for (const Document::TileCoord tile : {Document::TileCoord(0, 0), Document::TileCoord(5, 5)}) {
                Page* page = d.getTile(tile.first, tile.second);
                for (const char* name : {"a", "b", "c"}) {
                    const QString id = QLatin1String(name);
                    check(layerOf(page, id) == id.toUpper(), QStringLiteral("%1: %2 is on %3").arg(when, id, layerOf(page, id)));
                }
                check(layerOf(page, QStringLiteral("top")) == QLatin1String("(above all)"), when + ": top");
            }
        };
        right(*doc, QStringLiteral("in memory"));
        doc = Document::loadBundle(path);
        right(*doc, QStringLiteral("loaded again"));
        check(doc->edgelessLayerDef(0)->name == QLatin1String("C"), "C is the lowest");
    }

    static void oldLayerNumbers()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("c.snb"));
        makeCanvas(path);
        // As 1.6.3 has it: numbers, and no ids
        for (const char* tile : {"/tiles/0,0.json", "/tiles/5,5.json"}) {
            change(path + QLatin1String(tile), [](QJsonObject& object) {
                QJsonArray objects = object[QStringLiteral("objects")].toArray();
                for (int i = 0; i < objects.size(); ++i) {
                    QJsonObject o = objects[i].toObject();
                    o.remove(QStringLiteral("layer"));
                    o[QStringLiteral("layerAffinity")] = i - 1;  // a, b, c, top
                    objects[i] = o;
                }
                object[QStringLiteral("objects")] = objects;
            });
        }
        const QJsonObject v4 = json(mainFile(path));
        QJsonObject v3 = v4;
        for (const char* field : {"format", "draft", "tiles", "id"}) {
            v3.remove(QLatin1String(field));
        }
        v3[QStringLiteral("notebook_id")] = v4.value(QStringLiteral("id"));
        v3[QStringLiteral("bundle_format_version")] = 3;
        v3[QStringLiteral("tile_index")] = QJsonArray{QStringLiteral("0,0"), QStringLiteral("5,5")};
        write(path + QStringLiteral("/document.json"), QJsonDocument(v3).toJson());
        QFile::remove(mainFile(path));

        DocPtr doc = Document::loadBundle(path);
        check(doc->isOldFormat(), "an old one");
        const QByteArray tile = bytes(path + QStringLiteral("/tiles/5,5.json"));
        for (int round = 0; round < 3; ++round) {
            // Before the upgrade, with it, and after it
            Page* page = doc->getTile(5, 5);
            for (const char* name : {"a", "b", "c"}) {
                const QString id = QLatin1String(name);
                check(layerOf(page, id) == id.toUpper(), QStringLiteral("round %1: %2").arg(round).arg(id));
            }
            check(layerOf(page, QStringLiteral("top")) == QLatin1String("(above all)"), "top");
            check(doc->moveEdgelessLayer(0, 2) && doc->saveBundle(path), "moved and saved");
            check(!doc->isOldFormat(), "in the new format");
            check(bytes(path + QStringLiteral("/tiles/5,5.json")) == tile, "the tile is as it was");
            doc = Document::loadBundle(path);
        }
    }

    static void goneLayers()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("c.snb"));
        const QString tile = path + QStringLiteral("/tiles/5,5.json");
        const QString away = dir.filePath(QStringLiteral("away.json"));
        for (const int how : {0, 1, 2}) {
            const bool merged = how == 1;
            const bool byAnother = how == 2;  // a sync program brought the tile, there was no conflict
            QDir(path).removeRecursively();
            DocPtr doc = makeCanvas(path);
            doc = Document::loadBundle(path);
            check(QFile::rename(tile, away), "a tile can't be read");
            check(merged ? doc->mergeEdgelessLayers(0, {2}) : doc->removeEdgelessLayer(2), "C is gone");
            check(doc->saveBundle(path), "saved");
            check(QFile::rename(away, tile), "the tile is back");
            if (byAnother) {
                change(tile, [](QJsonObject& object) { object[QLatin1String(Revision::kBy)] = QStringLiteral("another"); });
            }
            doc = Document::loadBundle(path);
            Page* page = doc->getTile(5, 5);
            if (!check(page && page->layerCount() == 2, "two layers")) {
                continue;
            }
            check(layerOf(page, QStringLiteral("c")) == QLatin1String("B"), "its object goes to the one below");
            check(layerOf(page, QStringLiteral("top")) == QLatin1String("(above all)"), "top");
            check(page->layer(0)->strokes().size() == (merged ? 2 : 1), "merged strokes are there, deleted ones not");
            check(page->layer(1)->strokes().size() == (byAnother ? 2 : 1), "what another device drew there: on the one below");
            check(page->unlistedLayers.empty(), "nothing is left over");
        }

        // A layer the notebook doesn't list (yet)
        QDir(path).removeRecursively();
        makeCanvas(path);
        QJsonArray layers;
        change(mainFile(path), [&](QJsonObject& object) {
            layers = object[QStringLiteral("layers")].toArray();
            QJsonArray fewer = layers;
            fewer.removeAt(1);
            object[QStringLiteral("layers")] = fewer;
        });
        DocPtr doc = Document::loadBundle(path);
        Page* page = doc->getTile(5, 5);
        check(page->layerCount() == 2 && page->unlistedLayers.size() == 1, "it isn't shown");
        page->layer(0)->addStroke(stroke(QStringLiteral("new")));
        doc->markTileDirty({5, 5});
        check(doc->saveBundle(path), "saved");
        doc.reset();
        change(mainFile(path), [&](QJsonObject& object) { object[QStringLiteral("layers")] = layers; });
        doc = Document::loadBundle(path);
        page = doc->getTile(5, 5);
        check(page->layerCount() == 3 && page->layer(1)->strokes().size() == 1 && page->layer(0)->strokes().size() == 2,
              "once it is listed, its strokes are there");
        check(layerOf(page, QStringLiteral("b")) == QLatin1String("B"), "and its object");
    }

    static void duplicatedLayer()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("c.snb"));
        makeCanvas(path);
        DocPtr doc = Document::loadBundle(path);
        doc->getTile(0, 0);
        check(doc->duplicateEdgelessLayer(1) == 2 && doc->saveBundle(path), "B is copied");
        doc = Document::loadBundle(path);
        for (const Document::TileCoord tile : {Document::TileCoord(0, 0), Document::TileCoord(5, 5)}) {
            Page* page = doc->getTile(tile.first, tile.second);
            check(page->layerCount() == 4 && page->layer(2)->strokes().size() == 1
                      && page->layer(1)->strokes().size() == 1, "with its strokes, everywhere");
            check(layerOf(page, QStringLiteral("c")) == QLatin1String("C")
                      && layerOf(page, QStringLiteral("top")) == QLatin1String("(above all)"), "objects stay");
        }
    }

    static void aboveAll()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("c.snb"));
        makeCanvas(path);
        DocPtr doc = Document::loadBundle(path);
        doc->getTile(0, 0);
        doc->addEdgelessLayer(QStringLiteral("D"));
        for (const Document::TileCoord tile : {Document::TileCoord(0, 0), Document::TileCoord(5, 5)}) {
            check(layerOf(doc->getTile(tile.first, tile.second), QStringLiteral("top"))
                      == QLatin1String("(above all)"), "whether the tile was loaded or not");
        }
        check(doc->edgelessActiveLayerIndex() == doc->getTile(0, 0)->activeLayerIndex, "the active layer");
    }

    static void copiedPage()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = makePages(path, 1);
        doc->page(0)->addLayer(QStringLiteral("Second"));
        addBox(doc->page(0), QStringLiteral("box"), 1);
        addBox(doc->page(0), QStringLiteral("top"), 2);
        doc->markPageDirty(0);
        check(doc->saveBundle(path), "saved");
        doc->page(0)->activeLayer()->strokes().clear();
        const auto result = doc->importPagesFrom(doc.get(), {doc->pageUuidAt(0)}, 1);
        check(result.insertedPageJson.size() == 1 && doc->saveBundle(path), "copied");
        doc = Document::loadBundle(path);
        Page* page = doc->page(1);
        check(page->objects.size() == 2, "two objects");
        QStringList layers;
        for (const auto& object : page->objects) {
            layers.append(layerOf(page, object->id));
        }
        check(layers.contains(QStringLiteral("Second")) && layers.contains(QStringLiteral("(above all)")),
              layers.join(QLatin1Char(' ')));
        check(page->revision.number == 1 && page->deleted.isEmpty(), "a page of its own");
        check(page->layer(0)->id != doc->page(0)->layer(0)->id, "with layers of its own");
    }

    // ----- Deleted -----

    static void deletedStaysDeleted()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = makePages(path, 4);
        const QString uuid = doc->pageUuidAt(1);
        const QString file = path + QStringLiteral("/pages/%1.json").arg(uuid);
        const QByteArray data = bytes(file);
        check(doc->removePage(1) && doc->saveBundle(path) && !QFile::exists(file), "a page is deleted");
        // A sync program brings it back
        QThread::msleep(20);
        write(file, data);
        check(Document::loadBundle(path)->pageCount() == 3, "and stays deleted");
        // Someone changed it after that
        change(file, [](QJsonObject& page) {
            page[QStringLiteral("modified_at")] = Revision::timeAfter({}, QDateTime::currentDateTimeUtc().addSecs(5));
        });
        check(Document::loadBundle(path)->pageCount() == 4, "unless it was changed later");
        doc = Document::loadBundle(path);
        const QJsonObject snapshot = doc->page(0)->toJson();
        doc->removePage(0);
        check(doc->restorePageFromSnapshot(0, snapshot) && doc->saveBundle(path), "deleted and brought back");
        const QJsonArray listed = json(mainFile(path)).value(QStringLiteral("deleted")).toObject()
                                      .value(QStringLiteral("pages")).toArray();
        check(listed.isEmpty(), "those that are back are not in the list");

        const QString canvas = dir.filePath(QStringLiteral("c.snb"));
        doc = makeCanvas(canvas);
        const QByteArray tile = bytes(canvas + QStringLiteral("/tiles/5,5.json"));
        doc->getTile(5, 5)->clearContent();
        doc->removeTileIfEmpty(5, 5);
        check(doc->saveBundle(canvas)
                  && json(canvas + QStringLiteral("/tiles/5,5.json")).value(QStringLiteral("empty")).toBool(), "a tile");
        check(Document::loadBundle(canvas)->tileIndexCount() == 1, "its file only says what was deleted");
        write(canvas + QStringLiteral("/tiles/5,5.json"), tile);
        doc = Document::loadBundle(canvas);
        check(doc->tileIndexCount() == 1, "stays deleted, too");
        doc->getOrCreateTile(5, 5)->layer(0)->addStroke(stroke(QStringLiteral("again")));
        doc->markTileDirty({5, 5});
        check(doc->saveBundle(canvas), "drawn on again");
        doc = Document::loadBundle(canvas);
        check(doc->tileIndexCount() == 2 && doc->getTile(5, 5)->layer(0)->strokes().size() == 1
                  && doc->getTile(5, 5)->objects.empty(), "it has only what is new");
    }

    // ----- Upgrade -----

    static void readingChangesNothing()
    {
        for (const QString& name : {QStringLiteral("pages.snb"), QStringLiteral("canvas.snb")}) {
            QTemporaryDir dir;
            const QString path = oldNotebook(dir, name);
            const auto before = files(path);
            {
                DocumentManager manager;
                Document* doc = manager.loadDocument(path);
                check(doc && doc->isOldFormat() && !doc->isReadOnly(), "opened");
                for (int i = 0; i < doc->pageCount(); ++i) {
                    doc->page(i);
                }
                doc->lastAccessedPage = 1;
                doc->setEdgelessLastPosition(QPointF(7, 8));
                doc->setEdgelessActiveLayerIndex(1);
                check(doc->saveView(), "the position is kept");
                check(manager.saveDocument(doc), "saving without a change is fine");
                check(manager.finalizeSources(doc), "so is closing");
                check(!manager.hasUnsavedChanges(doc), "nothing to save");
                NotebookLibrary::instance()->removeFromRecent(path);
                manager.closeDocument(doc);
            }
            check(files(path) == before, name + " is as it was");
            check(!QFileInfo::exists(copyOf(path)), "no copy");
            const DocPtr again = Document::loadBundle(path);
            check(again->isEdgeless() ? again->edgelessLastPosition() == QPointF(7, 8)
                                      : again->lastAccessedPage == 1, "and the position is known");
            // Renaming and duplicating are no reason either
            check(Document::rename(path, QStringLiteral("other"))
                      && NotebookFile::read(path).old && NotebookFile::read(path).name() == QLatin1String("other"),
                  "renamed");
            const QString copy = dir.filePath(QStringLiteral("notes/copy.snb"));
            check(Document::duplicate(path, copy, QStringLiteral("copy")) && NotebookFile::read(copy).old
                      && Document::peekBundleId(copy) != Document::peekBundleId(path), "duplicated");
        }
    }

    static void firstChange()
    {
        QTemporaryDir dir;
        const QString path = oldNotebook(dir, QStringLiteral("pages.snb"));
        const auto before = files(path);
        const QString id = Document::peekBundleId(path);
        DocPtr doc = Document::loadBundle(path);
        const int pages = doc->pageCount();
        const QString pdf = doc->pdfPath();
        // They leave memory before the save: their files are new ones already. The
        // first page of the PDF had no notes, so it had no file.
        drawOn(*doc, 0, QStringLiteral("new"));
        drawOn(*doc, 1, QStringLiteral("new"));
        doc->evictPage(0);
        doc->evictPage(1);
        check(doc->saveBundle(path) && !doc->isOldFormat(), "saved");
        const auto after = files(path);
        check(after.size() == before.size() + 1, "a file more");
        check(after.contains(QStringLiteral("notebook.json")) && !after.contains(QStringLiteral("document.json")),
              "one main file");
        int changed = 0;
        for (auto it = before.cbegin(); it != before.cend(); ++it) {
            if (it.key().startsWith(QLatin1String("pages/")) && after.value(it.key()) != it.value()) {
                ++changed;
                check(it.key().contains(doc->pageUuidAt(1)), it.key() + " wasn't changed");
            }
        }
        check(changed == 1, QStringLiteral("one page is changed, not %1").arg(changed));
        check(Document::peekBundleId(path) == id, "it is the same notebook");

        const QString copy = copyOf(path);
        auto copied = files(copy);
        check(doc->oldCopy().done() && doc->oldCopy().copy == copy && !doc->oldCopy().insideApp, "a copy");
        const QJsonObject oldMain = QJsonDocument::fromJson(copied.take(QStringLiteral("document.json"))).object();
        auto expected = before;
        const QJsonObject original = QJsonDocument::fromJson(expected.take(QStringLiteral("document.json"))).object();
        QStringList different;
        for (const QString& file : copied.keys() + expected.keys()) {
            if (copied.value(file) != expected.value(file) || copied.contains(file) != expected.contains(file)) {
                different.append(file);
            }
        }
        check(different.isEmpty(), "with every page as it was, but: " + different.join(QLatin1Char(' ')));
        QStringList differences;
        for (const QString& key : original.keys()) {
            if (original.value(key) != oldMain.value(key)) {
                differences.append(key);
            }
        }
        differences.removeAll(QStringLiteral("pdf_sources"));  // has relative paths as well
        check(differences == QStringList{QStringLiteral("pdf_relative_path")} || differences.isEmpty(),
              "only the way to the PDF differs: " + differences.join(QLatin1Char(' ')));
        const QString relative = oldMain.value(QStringLiteral("pdf_relative_path")).toString();
        check(QFileInfo(QDir(copy).absoluteFilePath(relative)) == QFileInfo(dir.filePath(QStringLiteral("notes/paper.pdf"))),
              "and leads to it");

        drawOn(*doc, 1, QStringLiteral("more"));
        check(doc->saveBundle(path), "saved again");
        check(QDir(QFileInfo(copy).absolutePath()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size() == 1,
              "there is one copy");
        doc = Document::loadBundle(path);
        check(doc->pageCount() == pages && doc->pdfPath() == pdf && doc->isPdfLoaded(), "all is there");
        check(doc->page(0)->activeLayer()->strokes().last().id == QLatin1String("new"), "with the change");

        // The copy is for 1.x
        DocPtr old = Document::loadBundle(copy);
        check(old && old->readOnly() == Document::ReadOnly::OldCopy && old->isPdfLoaded(), "the copy can be read");
        old->page(0)->activeLayer()->addStroke(stroke(QStringLiteral("no")));
        old->markPageDirty(0);
        check(!old->modified && !old->saveBundle(copy) && NotebookFile::read(copy).old, "but not changed");
        const QString elsewhere = dir.filePath(QStringLiteral("elsewhere.snb"));
        check(old->saveBundle(elsewhere) && !old->isReadOnly() && !NotebookFile::read(elsewhere).old,
              "saved elsewhere, it is a normal notebook");
        DeviceStore::remove(old->id, elsewhere);
        check(Document::loadBundle(elsewhere)->isPdfLoaded(), "which finds its PDF");

        // Another notebook with that name
        const QString second = oldNotebook(dir, QStringLiteral("canvas.snb"));
        doc.reset();  // on Windows, a folder can't be renamed while a file in it is open
        old.reset();
        check(QDir().rename(path, dir.filePath(QStringLiteral("notes/first.snb"))) && QDir().rename(second, path),
              "another one is in its place");
        doc = Document::loadBundle(path);
        doc->name = QStringLiteral("x");
        check(doc->saveBundle(path) && doc->oldCopy().copy.endsWith(QLatin1String("pages 2.snb")), "gets another one");

        BatchOps::DiscoveryOptions options;
        options.recursive = true;
        const QStringList found = BatchOps::discoverBundles(dir.filePath(QStringLiteral("notes")), options);
        check(found.size() == 2 && found.filter(QStringLiteral("1.x")).isEmpty(), "exports leave the copies out");
        check(BatchOps::discoverBundles(QFileInfo(copy).absolutePath(), options).size() == 2, "unless asked for them");
    }

    static void noSpace()
    {
        QTemporaryDir dir;
        const QString path = oldNotebook(dir, QStringLiteral("pages.snb"));
        const auto before = files(path);
        const DocPtr doc = Document::loadBundle(path);
        drawOn(*doc, 0, QStringLiteral("new"));
        NotebookUpgrade::testAvailableBytes = 1000;
        check(!doc->saveBundle(path), "not saved");
        check(doc->oldCopy().status == NotebookUpgrade::Result::Status::NoSpace && doc->oldCopy().neededBytes > 1000,
              "as there is no space");
        check(files(path) == before && !QFileInfo::exists(QFileInfo(copyOf(path)).absolutePath()), "nothing changed");
        check(doc->modified && doc->isPageDirty(0), "the change is still waiting");
        NotebookUpgrade::testAvailableBytes = -1;
        check(doc->saveBundle(path) && doc->oldCopy().done(), "with space, it is");

        const QString other = oldNotebook(dir, QStringLiteral("canvas.snb"));
        const DocPtr canvas = Document::loadBundle(other);
        canvas->name = QStringLiteral("x");
        NotebookUpgrade::testAvailableBytes = 1000;
        check(!canvas->saveBundle(other), "not this one either");
        canvas->setUpgradeWithoutCopy();
        check(canvas->saveBundle(other) && !NotebookFile::read(other).old && !QFileInfo::exists(copyOf(other)),
              "but the user may go on without a copy");

        // The user is asked
        QTemporaryDir second;
        const QString asked = oldNotebook(second, QStringLiteral("canvas.snb"));
        DocumentManager manager;
        Document* open = manager.loadDocument(asked);
        open->name = QStringLiteral("y");
        open->markModified();
        int questions = 0;
        manager.setUpgradeHandler([&](Document*) { ++questions; return false; });
        check(!manager.saveDocument(open) && manager.wasSaveCancelled() && NotebookFile::read(asked).old, "no");
        manager.setUpgradeHandler([&](Document* d) { ++questions; d->setUpgradeWithoutCopy(); return true; });
        check(manager.saveDocument(open) && !manager.wasSaveCancelled() && !NotebookFile::read(asked).old, "yes");
        open->markModified();
        check(manager.saveDocument(open) && questions == 2, "and not again");
        NotebookLibrary::instance()->removeFromRecent(asked);
    }

    static void keptWithoutUpgrade()
    {
        QTemporaryDir dir;
        const QString path = oldNotebook(dir, QStringLiteral("pages.snb"));
        const auto before = files(path);
        {
            // The app goes to the background, and never comes back
            const DocPtr doc = Document::loadBundle(path);
            drawOn(*doc, 0, QStringLiteral("new"));
            addBox(doc->page(0), QStringLiteral("box"), 0);
            check(doc->saveWithoutUpgrade(), "written");
            check(doc->modified && NotebookFile::read(path).old, "but not upgraded");
        }
        const QJsonArray objects = json(path + QStringLiteral("/pages/%1.json")
            .arg(Document::loadBundle(path)->pageUuidAt(0))).value(QStringLiteral("objects")).toArray();
        check(!objects.isEmpty() && objects.last().toObject().contains(QStringLiteral("layerAffinity")),
              "1.x still understands it");
        const DocPtr doc = Document::loadBundle(path);
        check(doc->page(0)->activeLayer()->strokes().last().id == QLatin1String("new"), "the change is there");
        doc->name = QStringLiteral("x");
        check(doc->saveBundle(path) && doc->oldCopy().done(), "upgraded later");

        // While it is still open, the copy is of what was saved
        const QString canvas = oldNotebook(dir, QStringLiteral("canvas.snb"));
        const auto tiles = files(canvas + QStringLiteral("/tiles"));
        const DocPtr open = Document::loadBundle(canvas);
        open->getTile(0, 0)->activeLayer()->addStroke(stroke(QStringLiteral("new")));
        open->markTileDirty({0, 0});
        check(open->saveWithoutUpgrade() && open->saveBundle(canvas), "saved in two steps");
        check(files(copyOf(canvas) + QStringLiteral("/tiles")) == tiles, "without the change");
    }

    static void unfinishedCopy()
    {
        QTemporaryDir dir;
        const QString path = oldNotebook(dir, QStringLiteral("pages.snb"));
        // A crash while it was made
        write(copyOf(path) + QStringLiteral("/.incomplete"), {});
        write(copyOf(path) + QStringLiteral("/pages/half.json"), "{");
        check(!NotebookFile::exists(copyOf(path)), "it isn't taken for a notebook");
        NotebookUpgrade::Progress progress;
        const auto result = NotebookUpgrade::makeOldCopy(path, &progress);
        check(result.done() && result.copy == copyOf(path) && Document::loadBundle(copyOf(path)), "it is made again");
        check(!QFile::exists(copyOf(path) + QStringLiteral("/pages/half.json"))
                  && !QFile::exists(copyOf(path) + QStringLiteral("/.incomplete")), "without the leftovers");
        check(progress.doneBytes > 0 && progress.doneBytes <= progress.allBytes, "it said how far it was");
        // A crash after it was made
        const auto again = NotebookUpgrade::makeOldCopy(path);
        check(again.done() && again.copy == result.copy, "a finished one is used");
        progress.cancel = true;
        QDir(QFileInfo(copyOf(path)).absolutePath()).removeRecursively();
        check(NotebookUpgrade::makeOldCopy(path, &progress).status == NotebookUpgrade::Result::Status::Cancelled
                  && !QFileInfo::exists(QFileInfo(copyOf(path)).absolutePath()), "a cancelled one leaves nothing");
        check(!NotebookUpgrade::makeOldCopy(dir.filePath(QStringLiteral("nothing.snb"))).done(), "of nothing");
    }

    static void copyInsideApp()
    {
        QTemporaryDir dir;
        const QString path = oldNotebook(dir, QStringLiteral("pages.snb"));
        const QString id = Document::peekBundleId(path);
        // A file is where the folder would be
        write(QFileInfo(copyOf(path)).absolutePath(), "in the way");
        const DocPtr doc = Document::loadBundle(path);
        drawOn(*doc, 0, QStringLiteral("new"));
        check(doc->saveBundle(path) && doc->oldCopy().insideApp, "the copy is inside the app");
        const QString copy = DeviceStore::oldCopy(id, path);
        check(!copy.isEmpty() && copy == doc->oldCopy().copy, "where it can be found");
        const DocPtr old = Document::loadBundle(copy);
        check(old && old->isPdfLoaded() && old->readOnly() == Document::ReadOnly::OldCopy, "and read");
        NotebookExporter::ExportOptions options;
        options.destPath = dir.filePath(QStringLiteral("old.snbx"));
        check(NotebookExporter::exportPackage(old.get(), options).success, "and shared");
        const auto shared = NotebookImporter::importPackage(options.destPath, dir.filePath(QStringLiteral("other")));
        check(shared.success && NotebookFile::read(shared.extractedSnbPath).old, "in the old format");

        DeviceStore::removeExpiredCopies();
        check(DeviceStore::oldCopy(id, path) == copy, "it stays for a while");
#ifdef Q_OS_LINUX
        QProcess::execute(QStringLiteral("touch"), {QStringLiteral("-d"), QStringLiteral("31 days ago"), copy});
        DeviceStore::removeExpiredCopies();
        check(DeviceStore::oldCopy(id, path).isEmpty() && !QFileInfo::exists(copy), "but not for ever");
#endif
    }

    static void bothFiles()
    {
        QTemporaryDir dir;
        const QString path = oldNotebook(dir, QStringLiteral("pages.snb"));
        const QByteArray old = bytes(path + QStringLiteral("/document.json"));
        DocPtr doc = Document::loadBundle(path);
        const int pages = doc->pageCount();
        doc->addPage();
        doc->name = QStringLiteral("new name");
        check(doc->saveBundle(path), "upgraded");
        doc.reset();
        // 1.6.3 had it open all the time, added a page and saves now
        QThread::msleep(20);
        write(path + QStringLiteral("/document.json"), old);
        const QString uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
        Page added;
        added.uuid = uuid;
        added.activeLayer()->addStroke(stroke(QStringLiteral("by 1.x")));
        write(path + QStringLiteral("/pages/%1.json").arg(uuid), QJsonDocument(added.toJson()).toJson());

        doc = Document::loadBundle(path);
        check(doc->name == QLatin1String("new name"), "the new one counts");
        check(doc->pageCount() == pages + 2 && doc->recoveredPageCount() == 1, "the page is there");
        check(!doc->setAsideFile().isEmpty() && bytes(path + QLatin1Char('/') + doc->setAsideFile()) == old,
              "the old list is kept");
        check(!QFile::exists(path + QStringLiteral("/document.json")), "under another name");
        check(doc->saveBundle(path), "saved");
        const QString elsewhere = dir.filePath(QStringLiteral("else.snb"));
        check(doc->saveBundle(elsewhere) && !QFile::exists(elsewhere + QStringLiteral("/document.json")), "elsewhere");
        doc = Document::loadBundle(path);
        check(doc->setAsideFile().isEmpty() && doc->pageCount() == pages + 2, "once");
        write(path + QStringLiteral("/document.json"), old);
        check(Document::loadBundle(path)->setAsideFile() != QString()
                  && QDir(path).entryList({QStringLiteral("document (*")}).size() == 2, "again gets another name");
    }

    // ----- Versions and permissions -----

    static void tooNew()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        makePages(path);
        const QByteArray good = bytes(mainFile(path));
        const auto opens = [&](const char* what, bool expected, const std::function<void(QJsonObject&)>& fn) {
            write(mainFile(path), good);
            change(mainFile(path), fn);
            const auto before = files(path);
            QString error;
            const DocPtr doc = Document::loadBundle(path, &error);
            check((doc != nullptr) == expected && error.isEmpty() == expected, QLatin1String(what));
            check(files(path) == before, "nothing is changed");
            return doc ? doc->isReadOnly() : false;
        };
        check(!opens("as it is", true, [](QJsonObject&) {}), "can be changed");
        opens("format 5", false, [](QJsonObject& o) { o[QStringLiteral("format")] = 5; });
        opens("a later draft", false, [](QJsonObject& o) { o[QStringLiteral("draft")] = NotebookFile::kDraft + 1; });
        opens("the final format", false, [](QJsonObject& o) { o.remove(QStringLiteral("draft")); });
        opens("needed to open", false, [](QJsonObject& o) {
            o[QStringLiteral("needs_to_open")] = QJsonArray{QStringLiteral("encryption")};
        });
        check(opens("needed to edit", true, [](QJsonObject& o) {
            o[QStringLiteral("needs_to_edit")] = QJsonArray{QStringLiteral("linked-shapes")};
        }), "it can only be read");
        const DocPtr doc = Document::loadBundle(path);
        check(doc->readOnly() == Document::ReadOnly::NewerVersion
                  && !doc->saveBundle(dir.filePath(QStringLiteral("copy.snb")))
                  && !QFileInfo::exists(dir.filePath(QStringLiteral("copy.snb"))), "nor saved elsewhere");
        check(!Document::rename(path, QStringLiteral("x")), "nor renamed");

        write(mainFile(path), "{ broken");
        QString error;
        check(!Document::loadBundle(path, &error) && !error.isEmpty(), "damaged");
        check(!Document::loadBundle(dir.path(), &error) && !NotebookFile::exists(dir.path()), "no notebook");

        const QString v3 = oldNotebook(dir, QStringLiteral("pages.snb"));
        change(v3 + QStringLiteral("/document.json"), [](QJsonObject& o) { o[QStringLiteral("bundle_format_version")] = 4; });
        check(!Document::loadBundle(v3), "a document.json of a version that never was");
    }

    static void readOnly()
    {
#if defined(Q_OS_UNIX)
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        makePages(path);
        const auto allow = [&](bool writing) {
            const auto permissions = QFile::ReadOwner | QFile::ExeOwner | (writing ? QFile::WriteOwner : QFile::Permissions());
            QFile::setPermissions(path + QStringLiteral("/pages"), permissions);
            QFile::setPermissions(path, permissions);
        };
        allow(false);
        const auto before = files(path);
        if (QFileInfo(path).isWritable()) {
            qDebug() << "  (skipped: this user may write everywhere)";
            allow(true);
            return;
        }
        {
            DocumentManager manager;
            Document* doc = manager.loadDocument(path);
            check(doc && doc->readOnly() == Document::ReadOnly::NoPermission, "a folder without permission");
            check(!doc->addPage() && !doc->insertPage(0) && !doc->removePage(0) && !doc->movePage(0, 1), "pages stay");
            doc->markModified();
            doc->markPageDirty(0);
            check(!doc->modified, "nothing counts as a change");
            check(!doc->saveBundle(path) && !doc->savePage(0), "nothing is written");
            doc->lastAccessedPage = 2;
            check(doc->saveView() && files(path) == before, "the position is kept elsewhere");
            check(manager.finalizeSources(doc) && manager.saveAll() == 0, "closing is quiet");
            const QString copy = dir.filePath(QStringLiteral("copy.snb"));
            check(manager.saveDocumentAs(doc, copy) && !doc->isReadOnly() && doc->addPage(), "a copy can be changed");
            NotebookLibrary::instance()->removeFromRecent(path);
            NotebookLibrary::instance()->removeFromRecent(copy);
            manager.closeDocument(doc);
        }
        check(files(path) == before, "it is as it was");
        check(Document::loadBundle(path)->lastAccessedPage == 2, "with the position");
        allow(true);
        check(!Document::loadBundle(path)->isReadOnly(), "with permission, it can be changed");
#endif
    }

    static void readOnlyCanvas()
    {
        QTemporaryDir dir;
        const QString path = oldNotebook(dir, QStringLiteral("pages.snb"));
        check(NotebookUpgrade::makeOldCopy(path).done(), "a copy for 1.x");
        const DocPtr doc = Document::loadBundle(copyOf(path));
        const DocPtr normal = Document::loadBundle(path);
        TestCanvas viewportWidget;
        DocumentViewport& viewport = viewportWidget.viewport();
        TestCanvas::of(viewport).resize(400, 400);
        viewport.setDocument(normal.get());
        viewport.setCurrentTool(ToolType::Pen);
        check(!viewport.isReadOnly() && viewport.currentTool() == ToolType::Pen, "a normal one takes the pen");
        viewport.setDocument(doc.get());
        check(viewport.isReadOnly() && viewport.currentTool() == ToolType::Pan, "this one is only moved");
        viewport.setCurrentTool(ToolType::Pen);
        check(viewport.currentTool() == ToolType::Pan, "whatever is chosen");
        const QPixmap picture = TestCanvas::of(viewport).grab();
        check(!picture.isNull() && !doc->modified, "it is shown");
        viewport.setDocument(normal.get());
        viewport.setCurrentTool(ToolType::Pen);
        check(viewport.currentTool() == ToolType::Pen, "the next one takes the pen again");
        viewport.setDocument(nullptr);
    }

    static void missingNote()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const DocPtr doc = makePages(path, 1);
        auto link = std::make_unique<LinkObject>();
        LinkObject* raw = link.get();
        raw->position = QPointF(50, 50);
        raw->linkSlots[0].type = LinkSlot::Type::Markdown;
        raw->linkSlots[0].markdownNoteId = QStringLiteral("late");
        doc->page(0)->addObject(std::move(link));
        doc->markPageDirty(0);
        check(doc->saveBundle(path), "saved");
        TestCanvas viewportWidget;
        DocumentViewport& viewport = viewportWidget.viewport();
        TestCanvas::of(viewport).resize(400, 400);
        viewport.setDocument(doc.get());
        viewport.setCurrentTool(ToolType::ObjectSelect);
        viewport.selectObject(raw, false);
        QSignalSpy warnings(&viewport, &DocumentViewport::userWarning);
        QSignalSpy opened(&viewport, &DocumentViewport::requestOpenMarkdownNote);
        viewport.activateLinkSlot(0);
        check(warnings.size() == 1 && opened.isEmpty(), "the user is told");
        check(raw->linkSlots[0].type == LinkSlot::Type::Markdown && !doc->modified, "the link stays");
        write(doc->notesPath() + QStringLiteral("/late.md"), "here");
        viewport.activateLinkSlot(0);
        check(warnings.size() == 1 && opened.size() == 1, "and works once the note is there");
        viewport.setDocument(nullptr);
    }

    // ----- This device -----

    static void viewLocks()
    {
        QTemporaryDir dir;
        for (bool paged : {true, false}) {
            const QString path = dir.filePath(paged ? QStringLiteral("pages.snb") : QStringLiteral("canvas.snb"));
            DocPtr doc = paged ? makePages(path) : makeCanvas(path);
            const auto before = files(path);
            TestCanvas canvas;
            DocumentViewport& view = canvas.viewport();
            canvas.resize(620, 800);
            view.setDocument(doc.get());
            view.setZoomLevel(1.75);
            view.setZoomLocked(true);
            view.setCenterLocked(true);
            Notebooks::keepPosition(*doc, view);
            view.setDocument(nullptr);
            check(files(path) == before, "the notebook didn't change");
            doc = Document::loadBundle(path);
            view.setDocument(doc.get());
            QCoreApplication::processEvents();  // a deferred fit must not override the restored scale
            view.zoomToWidth();
            check(view.zoomLocked() && qFuzzyCompare(view.zoomLevel(), 1.75), "scale survives reopening");
            check(view.centerLocked() == paged, "only pages have a centre lock");
            view.setZoomLocked(false);
            view.setCenterLocked(false);
            Notebooks::keepPosition(*doc, view);
            view.setDocument(nullptr);
            doc = Document::loadBundle(path);
            check(doc->lockedZoom == 0 && !doc->centerLocked, "unlocking clears both preferences");
        }
    }

    static void deviceStore()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("c.snb"));
        DocPtr doc = makeCanvas(path);
        doc->setEdgelessLastPosition(QPointF(12.5, -4));
        doc->setEdgelessPositionHistory({QPointF(1, 2), QPointF(3, 4)});
        doc->setEdgelessActiveLayerIndex(2);
        check(doc->saveView(), "kept");
        const QString id = doc->id;
        for (const QByteArray& data : files(path)) {
            check(!data.contains("12.5") && !data.contains("position"), "not in the notebook");
        }
        const auto known = [](const QString& at) {
            const DocPtr d = Document::loadBundle(at);
            return d->edgelessLastPosition() == QPointF(12.5, -4) && d->edgelessPositionHistory().size() == 2
                && d->edgelessActiveLayerIndex() == 2;
        };
        check(known(path), "but known when it is opened");

        // A copy made by hand has the same id
        const QString twin = dir.filePath(QStringLiteral("twin.snb"));
        copyFolder(path, twin);
        doc = Document::loadBundle(twin);
        check(doc->id == id && doc->edgelessLastPosition().isNull(), "is another notebook");
        doc->setEdgelessLastPosition(QPointF(99, 99));
        doc->saveView();
        check(known(path), "with its own position");

        const QString moved = dir.filePath(QStringLiteral("moved.snb"));
        QDir().rename(path, moved);
        check(known(moved), "one that was moved is recognised");
        const QString renamed = dir.filePath(QStringLiteral("renamed.snb"));
        QDir().rename(moved, renamed);
        DeviceStore::moved(id, moved, renamed);
        check(known(renamed), "one that the launcher renamed, too");
        DeviceStore::remove(id, renamed);
        check(DeviceStore::view(id, renamed).isEmpty() && !DeviceStore::view(id, twin).isEmpty(), "deleted on its own");
        DeviceStore::remove(id, twin);
        check(!QFileInfo::exists(DeviceStore::root() + QLatin1Char('/') + id), "nothing is left");

        // Notebooks that were never saved leave nothing
        const auto before = files(DeviceStore::root());
        {
            AutoSave::setOn(false);
            DocumentManager manager;
            Document* temporary = manager.createEdgelessDocument();
            temporary->setEdgelessLastPosition(QPointF(5, 5));
            temporary->getOrCreateTile(0, 0);
            temporary->saveBundle(temporary->bundlePath());
            temporary->saveView();
            // As long as it is open, there is a lock as well
            const auto kept = [] {
                QStringList names = files(DeviceStore::root()).keys();
                return names.removeIf([](const QString& name) { return name.endsWith(QLatin1String(".lock")); }), names.size();
            };
            check(kept() == before.size(), "nothing about a temporary one");
            const QString saved = dir.filePath(QStringLiteral("saved.snb"));
            check(manager.saveDocumentAs(temporary, saved)
                      && kept() == before.size() + 2, "until it has a place");
            NotebookLibrary::instance()->removeFromRecent(saved);
            manager.closeDocument(temporary);
            AutoSave::setOn(true);
        }
        for (const char* odd : {"../../outside", "", "..", "a/b"}) {
            const QString folder = DeviceStore::folder(QLatin1String(odd), path, true);
            check(folder.isEmpty() || QDir::cleanPath(folder).startsWith(DeviceStore::root() + QLatin1Char('/')),
                  "an odd id stays inside");
        }
    }

    static QString makePdf(const QString& path, int pages)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QPdfWriter writer(path);
        QPainter painter(&writer);
        for (int i = 0; i < pages; ++i) {
            if (i > 0) {
                writer.newPage();
            }
            painter.drawText(500, 500, QStringLiteral("%1 %2").arg(path).arg(i));
        }
        return path;
    }

    static void pdfPaths()
    {
        QTemporaryDir dir;
        const QString pdf = makePdf(dir.filePath(QStringLiteral("far/away/paper.pdf")), 2);
        const QString path = dir.filePath(QStringLiteral("notes/n.snb"));
        {
            const DocPtr doc = Document::createForPdf(QStringLiteral("n"), pdf);
            check(doc->saveBundle(path), "saved");
        }
        check(!bytes(mainFile(path)).contains(dir.path().toUtf8()), "no path of this computer is in the notebook");
        const auto found = [&](const QString& at) { return Document::loadBundle(at)->isPdfLoaded(); };
        check(found(path), "it is found");
        // The notebook moves: the way to it is another one, but this device knows it
        const QString moved = dir.filePath(QStringLiteral("a/b/c/n.snb"));
        QDir().mkpath(dir.filePath(QStringLiteral("a/b/c")));
        QDir().rename(path, moved);
        check(found(moved), "after moving the notebook");
        // Both move, to another device
        DocPtr doc = Document::loadBundle(moved);
        doc->name = QStringLiteral("x");
        check(doc->saveBundle(moved), "saved there");
        DeviceStore::remove(doc->id, moved);
        check(found(moved), "on another device");
        DeviceStore::remove(doc->id, moved);
        // The path isn't changed back and forth between devices
        doc = Document::loadBundle(moved);
        QByteArray before = bytes(mainFile(moved));
        doc->page(0)->activeLayer()->addStroke(stroke(QStringLiteral("w")));
        doc->markPageDirty(0);
        check(doc->saveBundle(moved) && bytes(mainFile(moved)) != before, "that the page has a file now is noted once");
        before = bytes(mainFile(moved));
        doc->page(0)->activeLayer()->addStroke(stroke(QStringLiteral("x")));
        doc->markPageDirty(0);
        QFile::rename(pdf, pdf + QStringLiteral(".x"));
        check(doc->saveBundle(moved), "saved without the PDF");
        check(bytes(mainFile(moved)) == before, "a PDF that isn't there changes nothing");
    }

    static void packages()
    {
        QTemporaryDir dir;
        // Its own PDF, and a page of another one
        const QString path = dir.filePath(QStringLiteral("notes/n.snb"));
        {
            const DocPtr doc = Document::createForPdf(QStringLiteral("n"), makePdf(dir.filePath(QStringLiteral("p/one.pdf")), 2));
            const DocPtr other = Document::createForPdf(QStringLiteral("o"), makePdf(dir.filePath(QStringLiteral("p/two.pdf")), 3));
            check(doc->importPagesFrom(other.get(), {other->pageUuidAt(1)}, 1).insertedPageJson.size() == 1
                      && doc->saveBundle(path), "saved");
        }
        const auto send = [&](const QString& from, const QString& to) {
            const DocPtr doc = Document::loadBundle(from);
            NotebookExporter::ExportOptions options;
            options.includePdf = true;
            options.destPath = dir.filePath(to + QStringLiteral(".snbx"));
            const auto sent = NotebookExporter::exportPackage(doc.get(), options);
            check(sent.success, "packed " + sent.errorMessage);
            const auto got = NotebookImporter::importPackage(options.destPath, dir.filePath(to));
            check(got.success, "unpacked " + got.errorMessage);
            return got.extractedSnbPath;
        };
        const auto before = files(path);
        const QString sent = send(path, QStringLiteral("there"));
        check(files(path).size() == before.size(), "packing leaves it alone");
        QDir(dir.filePath(QStringLiteral("p"))).removeRecursively();
        DocPtr doc = Document::loadBundle(sent);
        check(!NotebookFile::read(sent).old && doc->pageCount() == 3, "in the new format");
        for (int i = 0; i < 3; ++i) {
            check(!doc->renderPdfPageToImage(doc->page(i)->pdfSourceId, doc->page(i)->pdfPageNumber, 20).isNull(),
                  QStringLiteral("page %1 has its background").arg(i));
        }

        const QString old = oldNotebook(dir, QStringLiteral("pages.snb"));
        const auto oldFiles = files(old);
        const QString sentOld = send(old, QStringLiteral("old"));
        check(files(old) == oldFiles && !QFileInfo::exists(copyOf(old)), "packing an old one doesn't upgrade it");
        check(Document::loadBundle(sentOld)->isPdfLoaded(), "it arrives with its PDF");
        QTemporaryDir plain;  // the package of 1.6.3
        check(copyFolder(QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/notebooks/v3/canvas.snb"),
                         plain.filePath(QStringLiteral("canvas.snb"))), "copied");
        const QString sentPlain = send(plain.filePath(QStringLiteral("canvas.snb")), QStringLiteral("plain"));
        check(NotebookFile::read(sentPlain).old, "an old package is still read");

        // A package may come from anyone
        const QString odd = dir.filePath(QStringLiteral("odd/n.snb"));
        makePages(odd);
        write(odd + QStringLiteral("/extra/aaa.txt"), "x");
        {
            const DocPtr oddDoc = Document::loadBundle(odd);
            NotebookExporter::ExportOptions options;
            options.destPath = dir.filePath(QStringLiteral("odd.snbx"));
            check(NotebookExporter::exportPackage(oddDoc.get(), options).success, "packed");
        }
        QByteArray package = bytes(dir.filePath(QStringLiteral("odd.snbx")));
        check(package.count("n.snb/extra/aaa.txt") == 2, "the name is in it twice");
        package.replace("n.snb/extra/aaa.txt", "n.snb/../../bbb.txt");
        write(dir.filePath(QStringLiteral("odd.snbx")), package);
        check(NotebookImporter::importPackage(dir.filePath(QStringLiteral("odd.snbx")),
                                              dir.filePath(QStringLiteral("in/here"))).success
                  && !QFileInfo::exists(dir.filePath(QStringLiteral("in/bbb.txt"))), "nothing gets out of its folder");

        // One that is too new leaves nothing behind
        change(mainFile(path), [](QJsonObject& o) { o[QStringLiteral("format")] = 5; });
        {
            const DocPtr readable = Document::loadBundle(sent);
            QFile::remove(mainFile(sent));
            QFile::copy(mainFile(path), mainFile(sent));
            NotebookExporter::ExportOptions options;
            options.destPath = dir.filePath(QStringLiteral("new.snbx"));
            check(NotebookExporter::exportPackage(readable.get(), options).success, "packed");
        }
        const auto refused = NotebookImporter::importPackage(dir.filePath(QStringLiteral("new.snbx")),
                                                             dir.filePath(QStringLiteral("new")));
        check(!refused.success && !refused.errorMessage.isEmpty()
                  && files(dir.filePath(QStringLiteral("new"))).isEmpty(), "too new");
    }

    static void library()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("pages 2.snb"));
        const DocPtr doc = makePages(path);
        const QDateTime first = NotebookFile::lastChanged(path);
        QThread::msleep(30);
        drawOn(*doc, 0, QStringLiteral("x"));
        check(doc->saveBundle(path) && NotebookFile::lastChanged(path) > first, "a stroke counts as a change");
        NotebookLibrary* library = NotebookLibrary::instance();
        library->addToRecent(path);
        const QString old = oldNotebook(dir, QStringLiteral("pages.snb"));
        library->addToRecent(old);
        int found = 0;
        const auto notebooks = library->recentNotebooks();
        for (const NotebookInfo& info : notebooks) {
            if (info.bundlePath == path) {
                ++found;
                check(info.documentId == doc->id && info.name == QLatin1String("pages 2") && !info.isPdfBased
                          && info.lastModified == NotebookFile::lastChanged(path), "a new one");
            } else if (info.bundlePath == old) {
                ++found;
                check(info.isPdfBased && info.pdfFileName == QLatin1String("paper.pdf")
                          && info.documentId == Document::peekBundleId(old), "an old one");
            }
        }
        check(found == 2, "both are known");
        library->removeFromRecent(path);
        library->removeFromRecent(old);
    }
};
