#pragma once

// ============================================================================
// BundleSaveTests - a notebook survives crashes and unreadable files (S0)
// ============================================================================
// Run with: speedynote --test-bundle-save (debug-output builds)
//
// "Crash" copies the notebook's folder before every change a save makes to it:
// each copy is what a crash at that moment would leave behind. The kill test at
// the end does it for real, to a second process.
// ============================================================================

#include "../viewport/TestCanvas.h"
#include "BundleSave.h"
#include "Document.h"
#include "DocumentManager.h"
#include "DocumentViewport.h"
#include "DeviceStore.h"
#include "NotebookFile.h"
#include "NotebookLibrary.h"
#include "Page.h"
#include "../layers/VectorLayer.h"
#include "../objects/ImageObject.h"
#include "../objects/TextBoxObject.h"
#include "../platform/BundleFile.h"
#include "../sharing/NotebookExporter.h"
#include "../sharing/NotebookImporter.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QThread>

#include <functional>
#include <memory>

class BundleSaveTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<void()> fn; };
        const Test tests[] = {
            {"crash while saving pages", [] { crashInPlace(makePaged, editPaged); }},
            {"crash while saving tiles", [] { crashInPlace(makeEdgeless, editEdgeless); }},
            {"crash while saving PDF pages", [] { crashInPlace(makePdf, editPdf); }},
            {"crash when a page leaves memory", crashWhileEvicting},
            {"crash during Save As", crashDuringSaveAs},
            {"crash while replacing another notebook", crashWhileReplacing},
            {"a failed write loses nothing", failures},
            {"a tile that cannot be read stays in the notebook", unreadableTile},
            {"drawing on an unreadable tile keeps its file", drawnOverUnreadable},
            {"an unreadable page is not replaced", unreadablePage},
            {"files no list mentions are taken in", unlistedFiles},
            {"closing without saving", discarding},
            {"undone drawing on an unreadable tile", undoneOverUnreadable},
            {"images in use are kept", imagesInUse},
            {"pages to recover are kept, leftovers are not", recoveredLater},
            {"a PDF page whose file was away", pdfPageAway},
            {"Save As takes the linked notes along", notesInSaveAs},
            {"what cannot be read is marked on the canvas", notices},
            {"images of a page that has not arrived are kept", imagesOfMissingPage},
            {"a copy gets an id of its own", copies},
            {"moved to another disk", movedToAnotherDisk},
            {"notebooks of 1.6.3 lose nothing", olderNotebooks},
            {"crash while upgrading a notebook of 1.6.3", crashWhileUpgrading},
            {"killed for real", [] { killed(QStringLiteral("save")); }},
            {"killed for real, with pages leaving memory", [] { killed(QStringLiteral("evict")); }},
            {"killed for real, while it saves in the background", [] { killed(QStringLiteral("background")); }},
        };
        bool all = true;
        for (const Test& test : tests) {
            s_ok = true;
            QElapsedTimer time;
            time.start();
            test.fn();
            BundleSteps::before = nullptr;
            qDebug() << (s_ok ? "PASS:" : "FAIL:") << test.name << time.elapsed() << "ms";
            all = all && s_ok;
        }
        qDebug() << (all ? "All bundle save tests passed" : "SOME BUNDLE SAVE TESTS FAILED");
        return all;
    }

    /// The process that killed() kills: changes every page, saves, and again.
    static int runVictim(const QString& path, const QString& how)
    {
        DeviceStore::setRoot(path + QStringLiteral("-device"));
        auto doc = Document::loadBundle(path);
        if (!doc) {
            return 2;
        }
        const bool evicting = how == QLatin1String("evict");
        const bool background = how == QLatin1String("background");
        for (int generation = doc->name.toInt() + 1;; ++generation) {
            // In the background: the previous one is still being written
            for (int i = 0; i < doc->pageCount(); ++i) {
                Page* page = doc->page(i);
                if (!page) {
                    return 3;
                }
                page->activeLayer()->strokes().clear();
                for (int k = 0; k < 40; ++k) {
                    page->activeLayer()->addStroke(stroke(QStringLiteral("%1-%2").arg(generation).arg(k)));
                }
                doc->markPageDirty(i);
            }
            if (evicting) {
                doc->evictPage(generation % doc->pageCount());
            }
            doc->name = QString::number(generation);
            if (background) {
                if (!doc->finishSaving() || !doc->startSaving(path).isValid()) {
                    return 4;
                }
                continue;
            }
            if (!doc->saveBundle(path)) {
                return 4;
            }
        }
    }

private:
    using DocPtr = std::unique_ptr<Document>;
    static inline bool s_ok = true;

    static bool check(bool condition, const QString& what)
    {
        if (!condition) {
            s_ok = false;
            qDebug().noquote() << "  FAILED:" << what;
        }
        return condition;
    }

    // ----- Notebooks -----

    static VectorStroke stroke(const QString& id, QPointF at = QPointF(100, 100))
    {
        VectorStroke s;
        s.id = id;
        s.color = Qt::black;
        s.baseThickness = 4.0;
        for (int i = 0; i < 20; ++i) {
            StrokePoint point;
            point.pos = at + QPointF(i * 5, i);
            point.pressure = 1.0;
            s.points.append(point);
        }
        s.updateBoundingBox();
        return s;
    }

    static void addBox(Page* page, const QString& id)
    {
        auto box = std::make_unique<TextBoxObject>();
        box->id = id;
        box->text = id;
        box->size = QSizeF(100, 40);
        page->addObject(std::move(box));
    }

    static void draw(Document& doc, int page, const QString& id)
    {
        doc.page(page)->activeLayer()->addStroke(stroke(id));
        doc.markPageDirty(page);
    }

    static void drawTile(Document& doc, Document::TileCoord tile, const QString& id)
    {
        doc.getOrCreateTile(tile.first, tile.second)->activeLayer()->addStroke(stroke(id));
        doc.markTileDirty(tile);
    }

    static DocPtr makePaged(const QString& path)
    {
        DocPtr doc = Document::createNew(QStringLiteral("before"));
        while (doc->pageCount() < 6) {
            doc->addPage();
        }
        for (int i = 0; i < 6; ++i) {
            draw(*doc, i, QStringLiteral("old%1").arg(i));
        }
        addBox(doc->page(1), QStringLiteral("box"));
        check(doc->saveBundle(path), "the first save");
        return doc;
    }

    /// A stroke here and there, a page less, a page more, a box moved between pages.
    static void editPaged(Document& doc)
    {
        doc.name = QStringLiteral("after");
        draw(doc, 0, QStringLiteral("new0"));
        auto box = doc.page(1)->extractObject(QStringLiteral("box"));
        doc.page(4)->addObject(std::move(box));
        doc.markPageDirty(1);
        doc.markPageDirty(4);
        doc.removePage(2);
        doc.addPage();
        draw(doc, doc.pageCount() - 1, QStringLiteral("newest"));
        doc.movePage(0, 3);
    }

    static DocPtr makeEdgeless(const QString& path)
    {
        DocPtr doc = Document::createNew(QStringLiteral("before"), Document::Mode::Edgeless);
        for (int x = -1; x < 4; ++x) {
            drawTile(*doc, {x, 0}, QStringLiteral("old%1").arg(x));
        }
        addBox(doc->getTile(1, 0), QStringLiteral("box"));
        check(doc->saveBundle(path), "the first save");
        return doc;
    }

    static void editEdgeless(Document& doc)
    {
        doc.name = QStringLiteral("after");
        drawTile(doc, {0, 0}, QStringLiteral("new0"));
        auto box = doc.getTile(1, 0)->extractObject(QStringLiteral("box"));
        doc.getTile(3, 0)->addObject(std::move(box));
        doc.markTileDirty({1, 0});
        doc.markTileDirty({3, 0});
        doc.getTile(2, 0)->activeLayer()->strokes().clear();
        doc.removeTileIfEmpty(2, 0);
        drawTile(doc, {0, 7}, QStringLiteral("newest"));
    }

    static DocPtr makePdf(const QString& path)
    {
        const QString pdf = QFileInfo(path).absolutePath() + QStringLiteral("/paper.pdf");
        {
            QPdfWriter writer(pdf);
            QPainter painter(&writer);
            for (int i = 0; i < 5; ++i) {
                painter.drawText(500, 500, QStringLiteral("page %1").arg(i));
                if (i < 4) {
                    writer.newPage();
                }
            }
        }
        DocPtr doc = Document::createForPdf(QStringLiteral("before"), pdf);
        draw(*doc, 1, QStringLiteral("old1"));
        draw(*doc, 3, QStringLiteral("old3"));
        check(doc->saveBundle(path), "the first save");
        return doc;
    }

    /// One page is written on for the first time, another is empty again.
    static void editPdf(Document& doc)
    {
        doc.name = QStringLiteral("after");
        draw(doc, 0, QStringLiteral("new0"));
        doc.page(3)->activeLayer()->strokes().clear();
        doc.markPageDirty(3);
        doc.removePage(4);
    }

    /// Everything in the notebook as text; empty if it does not open.
    static QString contents(const QString& path)
    {
        const DocPtr doc = Document::loadBundle(path);
        if (!doc) {
            return {};
        }
        QString text = doc->name;
        const auto add = [&](const QString& key, const Page* page) {
            text += QStringLiteral("\n%1:").arg(key);
            if (!page) {
                text += QStringLiteral(" UNREADABLE");
                return;
            }
            for (int l = 0; l < page->layerCount(); ++l) {
                for (const VectorStroke& s : page->layer(l)->strokes()) {
                    text += QLatin1Char(' ') + s.id;
                }
            }
            for (const auto& object : page->objects) {
                text += QStringLiteral(" [%1]").arg(object->id);
            }
        };
        if (doc->isEdgeless()) {
            for (const auto& tile : doc->allKnownTileCoords()) {
                add(QStringLiteral("%1,%2").arg(tile.first).arg(tile.second),
                    doc->getTile(tile.first, tile.second));
            }
        } else {
            for (int i = 0; i < doc->pageCount(); ++i) {
                const Page* page = doc->page(i);
                add(doc->pageUuidAt(i).left(8), page);
            }
        }
        return text;
    }

    static void copyFolder(const QString& from, const QString& to)
    {
        QDir().mkpath(to);
        QDirIterator it(from, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString source = it.next();
            const QString target = to + source.mid(from.size());
            if (it.fileInfo().isDir()) {
                QDir().mkpath(target);
                continue;
            }
            QDir().mkpath(QFileInfo(target).absolutePath());
            QFile::copy(source, target);
            QFile copy(target);  // its age matters for unlisted pages
            if (copy.open(QIODevice::ReadWrite)) {
                copy.setFileTime(it.fileInfo().lastModified(), QFileDevice::FileModificationTime);
            }
        }
    }

    /// What @p path looked like before each change that @p work made to a file.
    static QStringList crashes(const QTemporaryDir& dir, const QString& path,
                               const std::function<void()>& work)
    {
        QStringList copies;
        BundleSteps::before = [&](const QString&) {
            const QString copy = dir.filePath(QStringLiteral("crash%1/n.snb").arg(copies.size()));
            copyFolder(path, copy);
            copies.append(copy);
            return true;
        };
        work();
        BundleSteps::before = nullptr;
        return copies;
    }

    // ----- Crashes -----

    static void crashInPlace(DocPtr (*make)(const QString&), void (*edit)(Document&))
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const DocPtr doc = make(path);
        const QString before = contents(path);
        edit(*doc);
        const QStringList copies = crashes(dir, path, [&] {
            check(doc->saveBundle(path), "the second save");
        });
        const QString after = contents(path);
        check(before != after && !before.isEmpty() && !after.isEmpty(), "the edit is saved");
        int old = 0;
        for (const QString& copy : copies) {
            const QString found = contents(copy);
            old += found == before ? 1 : 0;
            check(found == before || found == after,
                  QStringLiteral("a crash at %1 of %2 leaves:\n%3\n  instead of:\n%4\n  or:\n%5")
                      .arg(copies.indexOf(copy)).arg(copies.size()).arg(found, before, after));
            check(!QFileInfo::exists(copy + QStringLiteral("/.saving/complete.json")),
                  "opening it finishes the save");
        }
        check(old > 0 && old < copies.size(), "both outcomes happen");
        check(!QFileInfo::exists(path + QStringLiteral("/.saving")), "no leftovers");
    }

    static void crashWhileEvicting()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const DocPtr doc = makeEdgeless(path);
        // The box moves; then only the tile it came from leaves memory
        auto box = doc->getTile(1, 0)->extractObject(QStringLiteral("box"));
        doc->getTile(3, 0)->addObject(std::move(box));
        doc->markTileDirty({1, 0});
        doc->markTileDirty({3, 0});
        const QStringList copies = crashes(dir, path, [&] { doc->evictTile({1, 0}); });
        check(!copies.isEmpty(), "the tile is written");
        check(contents(path).count(QStringLiteral("[box]")) == 1, "the box is there afterwards");
        for (const QString& copy : copies) {
            check(contents(copy).count(QStringLiteral("[box]")) == 1, "the box is there once");
        }
    }

    static void crashDuringSaveAs()
    {
        for (const bool edgeless : {false, true}) {
            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("n.snb"));
            const QString target = dir.filePath(QStringLiteral("elsewhere.snb"));
            DocPtr doc = edgeless ? makeEdgeless(path) : makePaged(path);
            const QString before = contents(path);
            edgeless ? doc->evictTile({3, 0}) : doc->evictPage(3);
            edgeless ? editEdgeless(*doc) : editPaged(*doc);
            const QStringList copies = crashes(dir, target, [&] {
                check(doc->saveBundle(target), "saved elsewhere");
            });
            check(contents(path) == before, "the original is unchanged");
            const QString after = contents(target);
            check(after.startsWith(QStringLiteral("after")) && !after.contains(QStringLiteral("UNREAD")),
                  "the new one is complete");
            for (const QString& copy : copies) {
                const QString found = contents(copy);
                check(found.isEmpty() || found == after, "the new one is complete or does not open");
            }
        }
    }

    static void crashWhileReplacing()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const QString other = dir.filePath(QStringLiteral("other.snb"));
        const DocPtr doc = makePaged(path);
        makePaged(other);
        const QString before = contents(other);
        const QString mine = contents(path);
        const QStringList copies = crashes(dir, other, [&] {
            check(doc->saveBundle(other), "saved over the other one");
        });
        check(contents(other) == mine, "it is replaced, and none of its pages are left");
        for (const QString& copy : copies) {
            const QString found = contents(copy);
            check(found == before || found == mine, "it is one or the other");
        }
    }

    static void failures()
    {
        for (const bool edgeless : {false, true}) {
            for (int failing = 0;; ++failing) {
                QTemporaryDir dir;
                const QString path = dir.filePath(QStringLiteral("n.snb"));
                const DocPtr doc = edgeless ? makeEdgeless(path) : makePaged(path);
                const QString before = contents(path);
                edgeless ? editEdgeless(*doc) : editPaged(*doc);
                int step = 0;
                BundleSteps::before = [&](const QString&) { return step++ != failing; };
                const bool saved = doc->saveBundle(path);
                BundleSteps::before = nullptr;
                if (step <= failing) {
                    check(saved && failing > 5, "without a failure it is saved");
                    break;
                }
                check(!saved, "the failure is reported");
                copyFolder(path, dir.filePath(QStringLiteral("then.snb")));
                const QString then = contents(dir.filePath(QStringLiteral("then.snb")));
                check(doc->saveBundle(path), "trying again works");
                const QString after = contents(path);
                check(after.contains(QStringLiteral("newest")) && after.contains(QStringLiteral("new0"))
                          && after.count(QStringLiteral("[box]")) == 1,
                      QStringLiteral("nothing is missing after a failure at %1:\n%2").arg(failing).arg(after));
                check(then == before || then == after, "and it was one or the other in between");
            }
        }
    }

    // ----- Files that cannot be read, or are not listed -----

    static void unreadableTile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        makeEdgeless(path);
        const QString before = contents(path);
        const QString tile = path + QStringLiteral("/tiles/3,0.json");
        for (const bool damaged : {false, true}) {
            QFile file(tile);
            check(file.open(QIODevice::ReadOnly), "the tile's file");
            const QByteArray data = file.readAll();
            file.close();
            DocPtr doc = Document::loadBundle(path);
            if (damaged) {
                check(file.open(QIODevice::WriteOnly), "damaged");
                file.write(data.left(data.size() / 2));
                file.close();
            } else {
                check(QFile::rename(tile, tile + QStringLiteral(".away")), "moved away");
            }
            check(!doc->getTile(3, 0), "it cannot be loaded");
            check(doc->tileReadable({3, 0}) == (damaged ? Document::Readable::No
                                                        : Document::Readable::Missing), "and says why");
            doc->markModified();
            check(doc->saveBundle(path), "saved meanwhile");
            check(doc->tileExistsOnDisk({3, 0}), "it is still in the notebook");
            if (damaged) {
                check(file.open(QIODevice::WriteOnly), "repaired");
                file.write(data);
                file.close();
            } else {
                check(QFile::rename(tile + QStringLiteral(".away"), tile), "moved back");
            }
            check(contents(path) == before, "and there again");
            QThread::msleep(3100);
            check(doc->getTile(3, 0), "also without opening the notebook again");
        }
    }

    static void drawnOverUnreadable()
    {
        const auto files = [](const QString& path) {
            return QDir(path + QStringLiteral("/tiles"))
                .entryList({QStringLiteral("3,0.json.unreadable-*")}, QDir::Files);
        };
        for (const bool elsewhere : {false, true}) {
            for (const bool repaired : {false, true}) {
                QTemporaryDir dir;
                const QString path = dir.filePath(QStringLiteral("n.snb"));
                const QString target = elsewhere ? dir.filePath(QStringLiteral("m.snb")) : path;
                makeEdgeless(path);
                QFile file(path + QStringLiteral("/tiles/3,0.json"));
                check(file.open(QIODevice::ReadOnly), "the tile's file");
                const QByteArray data = file.readAll();
                file.close();
                check(file.open(QIODevice::WriteOnly), "damaged");
                file.write("{\"layers\":[");
                file.close();
                const DocPtr doc = Document::loadBundle(path);
                check(!doc->getTile(3, 0), "it cannot be loaded");
                drawTile(*doc, {3, 0}, QStringLiteral("over"));
                if (repaired) {
                    check(file.open(QIODevice::WriteOnly), "repaired");
                    file.write(data);
                    file.close();
                }
                check(doc->saveBundle(target), "saved");
                const QString found = contents(target);
                check(found.contains(QStringLiteral("over")), "the new stroke is there");
                if (repaired) {
                    check(found.contains(QStringLiteral("old3 over")) && files(target).isEmpty(),
                          "on top of the old one");
                } else {
                    check(files(target).size() == 1, "the damaged file is kept");
                }
                drawTile(*doc, {3, 0}, QStringLiteral("again"));
                check(doc->saveBundle(target) && files(target).size() == (repaired ? 0 : 1)
                          && contents(target).count(QStringLiteral("over")) == 1,
                      "and that is not done again");
            }
        }
    }

    static void unreadablePage()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        makePdf(path);
        DocPtr doc = Document::loadBundle(path);
        const QString page = path + QStringLiteral("/pages/%1.json").arg(doc->pageUuidAt(1));
        check(QFile::exists(page), "a page with ink");
        QFile file(page);
        check(file.open(QIODevice::ReadOnly), "its file");
        const QByteArray data = file.readAll();
        file.close();
        check(file.open(QIODevice::WriteOnly), "damaged");
        file.write("{");
        file.close();
        check(!doc->page(1), "it is not taken for an empty PDF page");
        check(doc->pageReadable(1) == Document::Readable::No, "and says why");
        draw(*doc, 0, QStringLiteral("new0"));
        check(doc->saveBundle(path), "saved meanwhile");
        check(file.open(QIODevice::ReadOnly) && file.readAll() == "{", "its file is left alone");
        file.close();
        check(file.open(QIODevice::WriteOnly), "repaired");
        file.write(data);
        file.close();
        check(contents(path).contains(QStringLiteral("old1")), "and the ink is there");
    }

    static void unlistedFiles()
    {
        QTemporaryDir dir;
        // A crash after new pages and tiles left memory, before the next save
        const QString paged = dir.filePath(QStringLiteral("p.snb"));
        DocPtr doc = makePaged(paged);
        QThread::msleep(20);
        doc->addPage();
        draw(*doc, 6, QStringLiteral("unlisted"));
        doc->evictPage(6);
        doc.reset();
        doc = Document::loadBundle(paged);
        check(doc->pageCount() == 7 && doc->recoveredPageCount() == 1, "the page is at the end");
        check(contents(paged).contains(QStringLiteral("unlisted")), "with its ink");
        check(doc->saveBundle(paged), "saved");
        check(Document::loadBundle(paged)->recoveredPageCount() == 0, "and listed from then on");

        // Leftovers from before the last save are not wanted
        const QString old = paged + QStringLiteral("/pages/%1.json")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        check(QFile::copy(paged + QStringLiteral("/pages/%1.json").arg(doc->pageUuidAt(0)), old), "a leftover");
        QFile leftover(old);
        check(leftover.open(QIODevice::ReadWrite)
                  && leftover.setFileTime(QDateTime::currentDateTime().addDays(-1),
                                          QFileDevice::FileModificationTime), "from yesterday");
        leftover.close();
        check(Document::loadBundle(paged)->pageCount() == 7, "is not taken in");

        const QString edgeless = dir.filePath(QStringLiteral("e.snb"));
        doc = makeEdgeless(edgeless);
        drawTile(*doc, {-5, 9}, QStringLiteral("unlisted"));
        doc->evictTile({-5, 9});
        doc.reset();
        check(contents(edgeless).contains(QStringLiteral("-5,9: unlisted")), "the tile is in its place");
    }

    // ----- Closing without saving -----

    static void discarding()
    {
        for (const bool edgeless : {false, true}) {
            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("n.snb"));
            DocPtr doc = edgeless ? makeEdgeless(path) : makePaged(path);
            const QString before = contents(path);
            QThread::msleep(20);
            // Everything erased from one, something new, and one of them leaves memory
            if (edgeless) {
                doc->getTile(1, 0)->activeLayer()->strokes().clear();
                doc->markTileDirty({1, 0});
                drawTile(*doc, {9, 9}, QStringLiteral("unwanted"));
                drawTile(*doc, {0, 0}, QStringLiteral("unwanted"));
                doc->evictTile({0, 0});
                doc->evictTile({9, 9});
            } else {
                doc->page(3)->activeLayer()->strokes().clear();
                doc->markPageDirty(3);
                doc->addPage();
                draw(*doc, 6, QStringLiteral("unwanted"));
                draw(*doc, 0, QStringLiteral("unwanted"));
                doc->evictPage(0);
                draw(*doc, 0, QStringLiteral("more"));
                doc->evictPage(0);
            }
            check(contents(path) != before, "written early");
            doc->discardUnsaved();
            edgeless ? doc->evictTile({1, 0}) : doc->evictPage(3);
            doc->cleanupOrphanedAssets();
            doc.reset();
            check(contents(path) == before, "the notebook is as it was saved");
            check(!QFileInfo::exists(path + QStringLiteral("/.unsaved")), "and nothing is left over");

            // Saved after all
            doc = Document::loadBundle(path);
            edgeless ? drawTile(*doc, {0, 0}, QStringLiteral("wanted")) : draw(*doc, 0, QStringLiteral("wanted"));
            edgeless ? doc->evictTile({0, 0}) : doc->evictPage(0);
            check(doc->saveBundle(path) && !QFileInfo::exists(path + QStringLiteral("/.unsaved")), "saved");
            doc->discardUnsaved();
            check(contents(path).contains(QStringLiteral("wanted")), "that stays");

            // Saved elsewhere: the original stays as it was
            const QString saved = contents(path);
            doc = Document::loadBundle(path);
            edgeless ? drawTile(*doc, {0, 0}, QStringLiteral("elsewhere"))
                     : draw(*doc, 0, QStringLiteral("elsewhere"));
            edgeless ? doc->evictTile({0, 0}) : doc->evictPage(0);
            const QString other = dir.filePath(QStringLiteral("m.snb"));
            check(doc->saveBundle(other) && contents(other).contains(QStringLiteral("elsewhere")), "Save As");
            check(contents(path) == saved, "leaves the original alone");
        }
    }

    // ----- Unreadable, unfinished, unlisted: what must not be deleted -----

    static void undoneOverUnreadable()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        makeEdgeless(path);
        const QString before = contents(path);
        const QString file = path + QStringLiteral("/tiles/1,0.json");
        check(QFile::rename(file, file + QStringLiteral(".x")) && QDir().mkpath(file), "it can't be read");
        const DocPtr doc = Document::loadBundle(path);
        doc->getTile(1, 0);
        drawTile(*doc, {1, 0}, QStringLiteral("undone"));
        doc->getTile(1, 0)->activeLayer()->strokes().clear();
        doc->removeTileIfEmpty(1, 0);
        check(QDir().rmdir(file) && QFile::rename(file + QStringLiteral(".x"), file), "it can again");
        check(doc->saveBundle(path), "saved");
        check(contents(path) == before, "nothing was lost");
    }

    static std::unique_ptr<ImageObject> picture(const QString& id)
    {
        auto image = std::make_unique<ImageObject>();
        QImage pixels(20, 20, QImage::Format_RGB32);
        pixels.fill(Qt::red);
        image->id = id;
        image->setPixmap(QPixmap::fromImage(pixels));
        return image;
    }

    static void imagesInUse()
    {
        QTemporaryDir dir;
        // A save that counts, with a page that is not in its place yet
        const QString paged = dir.filePath(QStringLiteral("p.snb"));
        DocPtr doc = makePaged(paged);
        const QDir images(paged + QStringLiteral("/assets/images"));
        doc->page(2)->addObject(picture(QStringLiteral("image")));
        doc->markPageDirty(2);
        const QString page = QStringLiteral("/pages/%1.json").arg(doc->pageUuidAt(2));
        BundleSteps::before = [&](const QString& file) { return file != paged + page; };
        check(!doc->saveBundle(paged), "a page is blocked");
        doc = Document::loadBundle(paged);
        doc->cleanupOrphanedAssets();
        doc.reset();
        check(images.entryList(QDir::Files).size() == 1, "its new image is kept");
        const QString half = dir.filePath(QStringLiteral("half.snb"));
        check(!Document::duplicate(paged, half, QStringLiteral("half")), "and it can't be duplicated");
        BundleSteps::before = nullptr;
        const QString copy = dir.filePath(QStringLiteral("copy.snb"));
        check(Document::duplicate(paged, copy, QStringLiteral("before")), "later it can");
        check(contents(copy).contains(QStringLiteral("[image]")) && contents(copy) == contents(paged),
              "with all of it");

        // A damaged tile that was drawn on
        const QString edgeless = dir.filePath(QStringLiteral("e.snb"));
        doc = makeEdgeless(edgeless);
        doc->getTile(1, 0)->addObject(picture(QStringLiteral("image")));
        doc->markTileDirty({1, 0});
        check(doc->saveBundle(edgeless), "saved with an image");
        QFile tile(edgeless + QStringLiteral("/tiles/1,0.json"));
        check(tile.resize(tile.size() - 1), "damaged");
        doc = Document::loadBundle(edgeless);
        doc->getTile(1, 0);
        drawTile(*doc, {1, 0}, QStringLiteral("on top"));
        check(doc->saveBundle(edgeless), "saved");
        doc->cleanupOrphanedAssets();
        check(QDir(edgeless + QStringLiteral("/assets/images")).entryList(QDir::Files).size() == 1,
              "the image of the damaged tile is kept");
    }

    static void recoveredLater()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = makePaged(path);
        QThread::msleep(20);
        doc->addPage();
        draw(*doc, 6, QStringLiteral("unlisted"));
        doc->evictPage(6);
        const QString uuid = doc->pageUuidAt(6);
        doc.reset();
        check(Document::rename(path, QStringLiteral("renamed")), "renamed after the crash");
        const QString copy = dir.filePath(QStringLiteral("copy.snb"));
        check(Document::duplicate(path, copy, QStringLiteral("copy")), "and duplicated");
        for (const QString& bundle : {path, copy}) {
            check(Document::loadBundle(bundle)->recoveredPageCount() == 1, "the page is still offered");
        }

        // Written before the list: a leftover, also in a package
        QFile leftover(path + QStringLiteral("/pages/%1.json").arg(uuid));
        check(leftover.open(QIODevice::ReadWrite)
                  && leftover.setFileTime(QDateTime::currentDateTime().addDays(-1),
                                          QFileDevice::FileModificationTime), "from yesterday");
        leftover.close();
        doc = Document::loadBundle(path);
        NotebookExporter::ExportOptions options;
        options.destPath = dir.filePath(QStringLiteral("n.snbx"));
        check(NotebookExporter::exportPackage(doc.get(), options).success, "packed");
        const auto other = NotebookImporter::importPackage(options.destPath, dir.filePath(QStringLiteral("other")));
        check(other.success && Document::loadBundle(other.extractedSnbPath)->pageCount() == 6,
              "it does not come back");
        check(Document::duplicate(path, copy + QStringLiteral("2"), QStringLiteral("copy"))
                  && Document::loadBundle(copy + QStringLiteral("2"))->pageCount() == 6, "nor in a copy");

        // Unless another device wrote it: then this list is the one that a sync program kept
        doc.reset();
        check(leftover.open(QIODevice::ReadOnly), "the page is there");
        QJsonObject page = QJsonDocument::fromJson(leftover.readAll()).object();
        leftover.close();
        page[QLatin1String(Revision::kBy)] = QStringLiteral("another device");
        const QString at = page[QLatin1String(Revision::kAt)].toString();
        page[QLatin1String(Revision::kKnown)] = QJsonArray{QJsonArray{QStringLiteral("another device"), at, at}};
        check(leftover.open(QIODevice::WriteOnly) && leftover.write(QJsonDocument(page).toJson()) > 0
                  && leftover.flush() && leftover.setFileTime(QDateTime::currentDateTime().addDays(-1),
                                                              QFileDevice::FileModificationTime), "from there");
        leftover.close();
        doc = Document::loadBundle(path);
        check(doc->recoveredPageCount() == 1 && doc->page(6)
                  && doc->page(6)->activeLayer()->strokes().first().id == QLatin1String("unlisted"), "it belongs in here");
        check(doc->removePage(6) && doc->saveBundle(path), "deleted");
        QFile::remove(leftover.fileName());
        check(leftover.open(QIODevice::WriteOnly) && leftover.write(QJsonDocument(page).toJson()) > 0, "an old file of it");
        leftover.close();
        check(Document::loadBundle(path)->pageCount() == 6, "stays deleted");
    }

    static void pdfPageAway()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = makePdf(path);
        const QString before = contents(path);
        const QString file = path + QStringLiteral("/pages/%1.json").arg(doc->pageUuidAt(1));
        check(QFile::rename(file, file + QStringLiteral(".x")), "a page's file is away");
        doc = Document::loadBundle(path);
        doc->page(1);
        check(QFile::rename(file + QStringLiteral(".x"), file), "and back");
        check(doc->saveBundle(path) && contents(path) == before, "saving does not delete it");

        // Over an older version, with a page that is empty by now
        const QString older = dir.filePath(QStringLiteral("older.snb"));
        copyFolder(path, older);
        doc = Document::loadBundle(path);
        doc->page(1)->activeLayer()->strokes().clear();
        doc->markPageDirty(1);
        check(doc->saveBundle(path), "emptied");
        doc = Document::loadBundle(path);
        const QString now = contents(path);
        check(doc->saveBundle(older) && contents(older) == now, "what was erased stays erased");
    }

    static void notices()
    {
        for (const bool edgeless : {false, true}) {
            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("n.snb"));
            edgeless ? makeEdgeless(path) : makePaged(path);
            const DocPtr doc = Document::loadBundle(path);
            QFile file(edgeless ? path + QStringLiteral("/tiles/0,0.json")
                                : path + QStringLiteral("/pages/%1.json").arg(doc->pageUuidAt(0)));
            check(file.open(QIODevice::WriteOnly), "damaged");
            file.close();
            TestCanvas viewWidget;
            DocumentViewport& view = viewWidget.viewport();
            TestCanvas::of(view).resize(700, 700);
            view.setDocument(doc.get());
            TestCanvas::of(view).show();
            view.setZoomLevel(0.5);
            view.setPanOffset(QPointF(-50, -50));
            TestCanvas::of(view).grab();
            const QImage shot = TestCanvas::of(view).grab().toImage();
            if (qEnvironmentVariableIsSet("SPEEDYNOTE_TEST_SHOTS")) {
                shot.save(qEnvironmentVariable("SPEEDYNOTE_TEST_SHOTS")
                          + (edgeless ? QStringLiteral("/tile.png") : QStringLiteral("/page.png")));
            }
            const auto reddish = [&](QPointF at) {
                const QColor c = shot.pixelColor((view.documentToViewport(at)
                                                  * shot.devicePixelRatio()).toPoint());
                return c.red() > c.blue() + 8;
            };
            check(reddish(QPointF(60, 60)), "the damaged one is marked");
            if (edgeless) {
                check(!reddish(QPointF(1100, 60)), "its neighbour is not");
            }
            view.setDocument(nullptr);
        }
    }

    // ----- Copies -----

    static void notesInSaveAs()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const QString target = dir.filePath(QStringLiteral("m.snb"));
        const DocPtr doc = makePaged(path);
        const auto write = [](const QString& folder, const QByteArray& text) {
            QFile note(folder + QStringLiteral("/a.md"));
            return note.open(QIODevice::WriteOnly) && note.write(text) == text.size();
        };
        check(write(doc->notesPath(), "mine"), "a note");
        check(QDir().mkpath(target + QStringLiteral("/assets/notes"))
                  && write(target + QStringLiteral("/assets/notes"), "theirs"), "an older one there");
        check(doc->saveBundle(target), "saved elsewhere");
        QFile note(target + QStringLiteral("/assets/notes/a.md"));
        check(note.open(QIODevice::ReadOnly) && note.readAll() == "mine", "the note is there");
    }

    static void imagesOfMissingPage()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = makePaged(path);
        auto image = std::make_unique<ImageObject>();
        QImage picture(20, 20, QImage::Format_RGB32);
        picture.fill(Qt::red);
        image->setPixmap(QPixmap::fromImage(picture));
        doc->page(2)->addObject(std::move(image));
        doc->markPageDirty(2);
        check(doc->saveBundle(path), "saved with an image");
        const QDir images(path + QStringLiteral("/assets/images"));
        check(images.entryList(QDir::Files).size() == 1, "the image's file");
        const QString page = path + QStringLiteral("/pages/%1.json").arg(doc->pageUuidAt(2));
        check(QFile::rename(page, page + QStringLiteral(".away")), "the page has not arrived");
        doc = Document::loadBundle(path);
        doc->cleanupOrphanedAssets();
        check(images.entryList(QDir::Files).size() == 1, "its image is kept");
    }

    static void movedToAnotherDisk()
    {
        const QTemporaryDir here(QStringLiteral("/var/tmp/sn-XXXXXX"));
        const QTemporaryDir there(QStringLiteral("/dev/shm/sn-XXXXXX"));
        if (!here.isValid() || !there.isValid()) {
            return;  // only Linux is sure to have two
        }
        const QString from = here.filePath(QStringLiteral("n.snb"));
        const QString to = there.filePath(QStringLiteral("n.snb"));
        makePaged(from);
        const QString id = Document::peekBundleId(from);
        QDir().mkpath(there.filePath(QStringLiteral(".n.snb.part/left")));  // by one that was interrupted
        check(BundleSave::moveFolder(from, to), "moved");
        check(!QFileInfo::exists(from) && Document::peekBundleId(to) == id && Document::loadBundle(to), "it is there");
        check(!QFileInfo::exists(to + QStringLiteral("/left"))
                  && QDir(there.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size() == 1, "and nothing else");
        makePaged(from);
        check(!BundleSave::moveFolder(from, to) && Document::peekBundleId(to) == id, "never over another one");
    }

    static void copies()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const QString copy = dir.filePath(QStringLiteral("copy.snb"));
        makePaged(path);
        copyFolder(path, copy);
        check(Document::giveNewId(copy, QStringLiteral("before (Copy)")), "a new id");
        check(Document::peekBundleId(copy) != Document::peekBundleId(path)
                  && !Document::peekBundleId(copy).isEmpty(), "is a different one");
        const QString found = contents(copy);
        const DocPtr doc = Document::loadBundle(path);
        const QString package = dir.filePath(QStringLiteral("n.snbx"));
        NotebookExporter::ExportOptions options;
        options.destPath = package;
        QDir().mkpath(path + QStringLiteral("/.saving"));
        QFile::copy(path + QStringLiteral("/notebook.json"), path + QStringLiteral("/.saving/x.json"));
        qreal last = 0.0;
        bool grows = true;
        int told = 0;
        options.progress = [&](qreal part) {
            grows = grows && part >= last && part <= 1.0;
            last = part;
            return ++told < 3;
        };
        check(!NotebookExporter::exportPackage(doc.get(), options).success && told == 3 && !QFileInfo::exists(package),
              "stopped: there is no file");
        last = 0.0;
        told = -1000;
        check(NotebookExporter::exportPackage(doc.get(), options).success, "packed");
        check(grows && last > 0.0 && told > -997, "it tells how far it is");
        const QString other = dir.filePath(QStringLiteral("other"));
        const auto moved = NotebookImporter::importPackage(package, other);
        check(moved.success && Document::peekBundleId(moved.extractedSnbPath) == doc->id,
              "a package that is not a copy of anything here keeps the id");
        check(!QFileInfo::exists(moved.extractedSnbPath + QStringLiteral("/.saving")),
              "without leftovers of a save");
        NotebookLibrary::instance()->addToRecent(moved.extractedSnbPath);
        const auto twice = NotebookImporter::importPackage(package, other);
        check(twice.success && !Document::peekBundleId(twice.extractedSnbPath).isEmpty()
                  && Document::peekBundleId(twice.extractedSnbPath) != doc->id,
              "the second time it is a copy");
        NotebookLibrary::instance()->removeFromRecent(moved.extractedSnbPath);

        DocumentManager manager;
        Document* open = manager.loadDocument(path);
        const QString id = open->id;
        check(manager.saveDocumentAs(open, dir.filePath(QStringLiteral("as.snb"))) && open->id != id
                  && Document::peekBundleId(path) == id
                  && Document::peekBundleId(open->bundlePath()) == open->id,
              "Save As makes a second notebook");
        const QString saved = open->id;
        check(manager.saveDocument(open) && open->id == saved, "saving it again does not");
        NotebookLibrary::instance()->removeFromRecent(path);
        NotebookLibrary::instance()->removeFromRecent(open->bundlePath());

        check(found.startsWith(QStringLiteral("before (Copy)\n"))
                  && found.section(QLatin1Char('\n'), 1) == contents(path).section(QLatin1Char('\n'), 1),
              "and nothing else changes");
    }

    // ----- Written by older versions (tests/notebooks) -----

    static QMap<QString, QJsonObject> jsonFiles(const QString& bundle)
    {
        QMap<QString, QJsonObject> files;
        QDirIterator it(bundle, {QStringLiteral("*.json")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QFile file(it.next());
            if (file.open(QIODevice::ReadOnly)) {
                files.insert(it.filePath().mid(bundle.size() + 1),
                             QJsonDocument::fromJson(file.readAll()).object());
            }
        }
        return files;
    }

    static void olderNotebooks()
    {
        const QString folder = QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/notebooks/v3");
        for (const QString& name : {QStringLiteral("pages.snb"), QStringLiteral("canvas.snb")}) {
            QTemporaryDir dir;
            copyFolder(folder, dir.path());
            const QString path = dir.filePath(name);
            const auto before = jsonFiles(path);
            check(before.size() >= 5, name + QStringLiteral(" is there"));
            const DocPtr doc = Document::loadBundle(path);
            if (!check(doc != nullptr, name + QStringLiteral(" opens"))) {
                continue;
            }
            for (int i = 0; i < doc->pageCount(); ++i) {
                check(doc->page(i), "every page opens");
                doc->markPageDirty(i);
            }
            for (const auto& tile : doc->allKnownTileCoords()) {
                check(doc->getTile(tile.first, tile.second), "every tile opens");
                doc->markTileDirty(tile);
            }
            check(doc->saveBundle(path), "and is saved");
            const auto after = jsonFiles(path);
            const QJsonObject oldList = before.value(QStringLiteral("document.json"));
            check(QFile::exists(dir.filePath(QStringLiteral("SpeedyNote 1.x copies/%1/document.json").arg(name))),
                  "with a copy for 1.x");
            QStringList files = before.keys();
            files.replaceInStrings(QStringLiteral("document.json"), QStringLiteral("notebook.json"));
            files.sort();
            check(QStringList(after.keys()) == files, "in the same files");
            for (auto it = before.cbegin(); it != before.cend(); ++it) {
                QJsonObject was = it.value();
                QJsonObject is = after.value(it.key());
                if (it.key() == QLatin1String("document.json")) {
                    QJsonObject view;
                    was = NotebookFile::fromV3(oldList, view);
                    is = after.value(QStringLiteral("notebook.json"));
                    // New: how many pages the PDF has, if it was opened
                    QJsonArray pdfs = is.value(QStringLiteral("pdfs")).toArray();
                    for (auto value : pdfs) {
                        QJsonObject pdf = value.toObject();
                        pdf.remove(QStringLiteral("pages"));
                        value = pdf;
                    }
                    if (!pdfs.isEmpty()) {
                        is[QStringLiteral("pdfs")] = pdfs;
                    }
                    // New: which pages of a PDF have a file
                    QJsonArray pages = is.value(QStringLiteral("pages")).toArray();
                    for (auto value : pages) {
                        QJsonObject page = value.toObject();
                        check(page.take(QStringLiteral("has_file")).toBool()
                                  == (page.contains(QStringLiteral("pdf_page"))
                                      && after.contains(QStringLiteral("pages/%1.json").arg(page.value(QStringLiteral("id")).toString()))),
                              "a page's file is noted");
                        value = page;
                    }
                    if (!pages.isEmpty()) {
                        is[QStringLiteral("pages")] = pages;
                    }
                    check(doc->isEdgeless() ? !doc->edgelessLastPosition().isNull()
                                            : doc->lastAccessedPage == view.value(QStringLiteral("last_page")).toInt(),
                          "the position is known");
                } else {
                    // Objects name their layer now
                    const QJsonArray layers = (doc->isEdgeless() ? oldList : was)
                                                  .value(QStringLiteral("layers")).toArray();
                    QJsonArray objects = was.value(QStringLiteral("objects")).toArray();
                    for (auto value : objects) {
                        QJsonObject object = value.toObject();
                        const int number = object.take(QStringLiteral("layerAffinity")).toInt() + 1;
                        object[QStringLiteral("layer")] = number < layers.size()
                            ? layers.at(number).toObject().value(QStringLiteral("id")).toString() : QString();
                        value = object;
                    }
                    if (was.contains(QStringLiteral("objects"))) {
                        was[QStringLiteral("objects")] = objects;
                    }
                }
                for (const char* key : {Revision::kNumber, Revision::kBy, Revision::kAt, Revision::kKnown}) {
                    check(it.key().endsWith(QLatin1String(".ocr.json")) || is.contains(QLatin1String(key)),
                          QStringLiteral("%1 has %2").arg(it.key(), QLatin1String(key)));
                    is.remove(QLatin1String(key));
                }
                is.remove(QStringLiteral("inkForDark"));  // new, of pages of a PDF
                // New: every object lists its files
                QJsonArray objects = is.value(QStringLiteral("objects")).toArray();
                for (int i = 0; i < objects.size(); ++i) {
                    QJsonObject object = objects[i].toObject();
                    const QJsonArray assets = object.take(QStringLiteral("assets")).toArray();
                    for (const auto& file : assets) {
                        check(QFile::exists(path + QLatin1Char('/') + file.toString()), "a file that is listed");
                    }
                    const QString type = object.value(QStringLiteral("type")).toString();
                    check(type != QLatin1String("image") || assets.size() == 1, "an image has its file");
                    objects[i] = object;
                }
                if (is.contains(QStringLiteral("objects"))) {
                    is[QStringLiteral("objects")] = objects;
                }
                if (!check(was == is, QStringLiteral("%1/%2 is the same").arg(name, it.key()))) {
                    qDebug().noquote() << QJsonDocument(was).toJson() << QJsonDocument(is).toJson();
                }
            }
        }
    }

    static void crashWhileUpgrading()
    {
        const QString folder = QStringLiteral(SPEEDYNOTE_SOURCE_DIR "/tests/notebooks/v3/");
        for (const QString& name : {QStringLiteral("pages.snb"), QStringLiteral("canvas.snb")}) {
            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("n.snb"));
            copyFolder(folder + name, path);
            const DocPtr doc = Document::loadBundle(path);
            const QString before = contents(path);
            if (doc->isEdgeless()) {
                drawTile(*doc, {0, 0}, QStringLiteral("new"));
                drawTile(*doc, {9, 9}, QStringLiteral("newest"));
                doc->moveEdgelessLayer(0, doc->edgelessLayerCount() - 1);
            } else {
                draw(*doc, 0, QStringLiteral("new"));
                doc->removePage(2);
                doc->addPage();
            }
            const QStringList copies = crashes(dir, path, [&] { check(doc->saveBundle(path), "upgraded"); });
            const QString after = contents(path);
            int old = 0;
            for (const QString& copy : copies) {
                const QString found = contents(copy);
                old += found == before ? 1 : 0;
                check(found == before || found == after,
                      QStringLiteral("a crash at %1 of %2 leaves:\n%3").arg(copies.indexOf(copy)).arg(copies.size()).arg(found));
                check(QFile::exists(copy + QStringLiteral("/document.json"))
                          != QFile::exists(copy + QStringLiteral("/notebook.json")), "one main file");
                check(NotebookFile::read(copy).old == (found == before), "the old one, or the new one");
            }
            check(before != after && old > 0 && old < copies.size(), "both outcomes happen");
        }
    }

    // ----- For real -----

    static void killed(const QString& how)
    {
        const bool evicting = how == QLatin1String("evict");
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        {
            const DocPtr doc = makePaged(path);
            doc->name = QStringLiteral("0");
            for (int i = 0; i < doc->pageCount(); ++i) {
                doc->page(i)->objects.clear();
                doc->page(i)->activeLayer()->strokes().clear();
                draw(*doc, i, QStringLiteral("0-0"));
            }
            check(doc->saveBundle(path), "the first save");
        }
        int unfinished = 0;
        int last = 0;
        for (int round = 0; round < 40 && s_ok; ++round) {
            QProcess victim;
            victim.setProcessChannelMode(QProcess::ForwardedErrorChannel);
            victim.start(QCoreApplication::applicationFilePath(),
                         {QStringLiteral("--test-bundle-save-victim"), path, how});
            check(victim.waitForStarted(), "started");
            QThread::msleep(150 + QRandomGenerator::global()->bounded(150));
            check(victim.state() == QProcess::Running, "running until killed");
            victim.kill();
            victim.waitForFinished();
            unfinished += QFileInfo::exists(path + QStringLiteral("/.saving")) ? 1 : 0;

            const DocPtr doc = Document::loadBundle(path);
            if (!check(doc && doc->pageCount() == 6, "it opens")) {
                return;
            }
            const int listed = doc->name.toInt();
            QSet<int> found;
            for (int i = 0; i < 6; ++i) {
                const Page* page = doc->page(i);
                if (!check(page && !page->activeLayer()->strokes().isEmpty(), "every page is there")) {
                    return;
                }
                for (const VectorStroke& s : page->activeLayer()->strokes()) {
                    found.insert(s.id.section(QLatin1Char('-'), 0, 0).toInt());
                }
            }
            check(found.size() == 1, "all pages are from the same save");
            const int generation = *found.cbegin();
            check(generation == listed || (evicting && generation == listed + 1),
                  "and so is the list of pages");
            check(generation >= last, "never from an earlier one");
            last = generation;
        }
        check(last > 1, "the other process did save");  // a tablet with Windows gets to 3 to 6
        qDebug() << "  " << last << "saves, killed in the middle of" << unfinished << "of 40";
    }
};
