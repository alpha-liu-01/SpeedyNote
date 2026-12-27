#pragma once

// ============================================================================
// NotebookIndexTests - what is on which page, without opening the pages
// ============================================================================
// Command: speedynote --test-notebook-index
//
// Also what else must not depend on the number of pages: notebooks from PDFs,
// where a page of a PDF is, whether imported PDF pages are in the notebook.
// How far tiles reach is tested in EdgelessBorderTests.
// ============================================================================

#include "../viewport/CanvasWidget.h"
#include "ContainerFile.h"
#include "DeviceStore.h"
#include "Document.h"
#include "DocumentManager.h"
#include "DocumentViewport.h"
#include "NotebookFile.h"
#include "NotebookIndex.h"
#include "Page.h"
#include "../objects/ImageObject.h"
#include "../objects/LinkObject.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QPainter>
#include <QPdfWriter>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>

#include <functional>
#include <memory>

class NotebookIndexTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; void (*fn)(); };
        const Test tests[] = {
            {"a file is read without its strokes", withoutStrokes},
            {"the same from memory, from the file, and kept", sameContent},
            {"links are found without loading pages", linksOfUnloaded},
            {"links of a canvas", linksOfCanvas},
            {"links follow their page", linksFollowPages},
            {"only what changed is read again", onlyChanged},
            {"a file with an older time is read again", olderTime},
            {"a damaged index doesn't matter", damagedIndex},
            {"what is saved meanwhile counts more", savedMeanwhile},
            {"the viewport reads it in the background", inBackground},
            {"Save As while it is being read", saveAsMeanwhile},
            {"bookmarks", bookmarks},
            {"unused images are deleted, others not", unusedImages},
            {"nothing is deleted if in doubt", inDoubt},
            {"an image that is in use since the last look", usedMeanwhile},
            {"closing cleans up in the background", closing},
            {"a cleanup is stopped by what comes next", stopped},
            {"nothing is left of a deleted notebook", deletedNotebook},
            {"a notebook from a PDF", fromPdf},
            {"a long PDF doesn't fill the memory", longPdf},
            {"where a page of a PDF is", pagesOfPdf},
            {"imported PDF pages", importedPages},
        };
        bool all = true;
        for (const Test& test : tests) {
            s_ok = true;
            QElapsedTimer time;
            time.start();
            QTemporaryDir store;
            DeviceStore::setRoot(store.filePath(QStringLiteral("devicestore")));
            test.fn();
            IndexWork::finish();
            DeviceStore::setRoot({});
            qDebug() << (s_ok ? "PASS:" : "FAIL:") << test.name << time.elapsed() << "ms";
            all = all && s_ok;
        }
        qDebug() << (all ? "All notebook index tests passed" : "SOME NOTEBOOK INDEX TESTS FAILED");
        return all;
    }

private:
    using DocPtr = std::unique_ptr<Document>;
    using Content = NotebookIndex::Content;
    static inline bool s_ok = true;

    static bool check(bool ok, const QString& what)
    {
        if (!ok) {
            s_ok = false;
            qDebug().noquote() << "  FAILED:" << what;
        }
        return ok;
    }

    // ----- Notebooks -----

    static QByteArray bytes(const QString& file)
    {
        QFile f(file);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }

    static void write(const QString& file, const QByteArray& data)
    {
        QFile f(file);
        check(f.open(QIODevice::WriteOnly) && f.write(data) == data.size(), "wrote " + file);
    }

    static VectorStroke stroke()
    {
        VectorStroke s;
        s.id = QStringLiteral("a \"stroke\" with } and ] in its \\ name");
        s.baseThickness = 4.0;
        for (int i = 0; i < 20; ++i) {
            StrokePoint point;
            point.pos = QPointF(i * 3, i * 5);
            s.points.append(point);
        }
        s.updateBoundingBox();
        return s;
    }

    static std::unique_ptr<LinkObject> link(const QString& id, qreal y, const QString& note = {})
    {
        auto object = std::make_unique<LinkObject>();
        object->id = id;
        object->position = QPointF(40, y);
        object->description = QStringLiteral("about ") + id;
        object->iconColor = QColor(1, 2, 3, 44);
        if (note.isEmpty()) {
            object->descriptionUserEdited = true;
        } else {
            object->linkSlots[1].type = LinkSlot::Type::Markdown;
            object->linkSlots[1].markdownNoteId = note;
        }
        return object;
    }

    static std::unique_ptr<ImageObject> image(QRgb colour)
    {
        auto object = std::make_unique<ImageObject>();
        QImage pixels(20, 20, QImage::Format_RGB32);
        pixels.fill(colour);
        object->setPixmap(QPixmap::fromImage(pixels));
        object->position = QPointF(200, 200);
        object->size = QSizeF(20, 20);
        return object;
    }

    /// @p count pages with a stroke each
    static DocPtr paged(const QString& path, int count)
    {
        DocPtr doc = Document::createNew(QStringLiteral("Index"));
        while (doc->pageCount() < count) {
            doc->addPage();
        }
        for (int i = 0; i < count; ++i) {
            doc->page(i)->activeLayer()->addStroke(stroke());
        }
        check(doc->saveBundle(path), "saved");
        return doc;
    }

    static void put(Document& doc, int page, std::unique_ptr<InsertedObject> object)
    {
        doc.page(page)->addObject(std::move(object));
        doc.markPageDirty(page);
    }

    static QString pageFile(const Document& doc, int page)
    {
        return doc.bundlePath() + QStringLiteral("/pages/%1.json").arg(doc.pageUuidAt(page));
    }

    static QString indexFile(const Document& doc)
    {
        return DeviceStore::folder(doc.id, doc.bundlePath(), false) + QStringLiteral("/index.json");
    }

    static int loadedPages(const Document& doc) { return static_cast<int>(doc.loadedPageIndices().size()); }

    static QStringList images(const QString& bundle)
    {
        return QDir(bundle + QStringLiteral("/assets/images")).entryList(QDir::Files);
    }

    static QString markers(const Document& doc)
    {
        QStringList list;
        for (const auto& marker : doc.pageLinkMarkers()) {
            list.append(QStringLiteral("%1:%2").arg(marker.pageIndex).arg(marker.localY));
        }
        return list.join(QLatin1Char(' '));
    }

    static QString outline(const Document& doc)
    {
        QStringList list;
        for (const auto& entry : doc.enumerateLinkOutline()) {
            list.append(doc.isEdgeless()
                            ? QStringLiteral("%1@%2,%3").arg(entry.linkObjectId).arg(entry.tileX).arg(entry.tileY)
                            : QStringLiteral("%1@%2").arg(entry.linkObjectId).arg(entry.pageIndex));
        }
        return list.join(QLatin1Char(' '));
    }

    static bool same(const Content& a, const Content& b)
    {
        const auto text = [](const Content& content) {
            NotebookIndex index;
            index.set(QStringLiteral("x"), {1, 2}, content);
            return index.toData();
        };
        return text(a) == text(b);
    }

    // ----- The index itself -----

    static void withoutStrokes()
    {
        const auto look = [](const QByteArray& data, bool& ok) { return ContainerFile::withoutStrokes(data, ok); };
        Page page;
        page.activeLayer()->addStroke(stroke());
        page.addObject(link(QStringLiteral("a"), 10));
        const QJsonObject json = page.toJson();
        QJsonObject expected = json;
        expected[QStringLiteral("layers")] = QJsonArray();
        for (const auto format : {QJsonDocument::Compact, QJsonDocument::Indented}) {
            bool ok = false;
            check(look(QJsonDocument(json).toJson(format), ok) == expected && ok, "all but the strokes");
        }
        struct Case { QByteArray data; bool ok; QByteArray expected; };
        const Case cases[] = {
            {R"({"objects":[{"layers":[1]}],"layers":[2],"z":3})", true,
             R"({"objects":[{"layers":[1]}],"layers":[],"z":3})"},
            {R"({"a":"\"layers\":[","layers":{"x":"]}"},"b":[]})", true,
             R"({"a":"\"layers\":[","layers":[],"b":[]})"},
            {R"({})", true, R"({})"},
            {R"({"a":1})", true, R"({"a":1})"},
            {R"({"layers":[{"strokes":[{"points":[)", false, {}},
            {R"({"layers":[],"objects":[{"id":)", false, {}},
            {R"([1,2])", false, {}},
            {"", false, {}},
            {QByteArray(200, '\0'), false, {}},
        };
        for (const Case& c : cases) {
            bool ok = !c.ok;
            const QJsonObject result = look(c.data, ok);
            check(ok == c.ok && (!ok || result == QJsonDocument::fromJson(c.expected).object()),
                  QStringLiteral("case ") + QString::fromUtf8(c.data.left(60)));
        }
    }

    static void sameContent()
    {
        for (const bool isTile : {false, true}) {
            Page page;
            check(Content::of(page, isTile).isEmpty(), "nothing on it");
            page.activeLayer()->addStroke(stroke());
            page.isBookmarked = true;
            check(!Content::of(page, isTile).bookmark.isNull(), "a bookmark without a label");
            page.bookmarkLabel = QStringLiteral("chapter");
            page.addObject(link(QStringLiteral("a"), 10, QStringLiteral("note")));
            page.addObject(link(QStringLiteral("b"), 20));
            auto plain = link(QStringLiteral("c"), 30);
            plain->descriptionUserEdited = false;
            page.addObject(std::move(plain));
            auto picture = image(qRgb(1, 2, 3));
            picture->imagePath = QStringLiteral("x.png");
            picture->size = QSizeF(5000, 20);
            page.addObject(std::move(picture));

            const Content live = Content::of(page, isTile);
            check(live.links.size() == 3 && live.links[0].markdownSlots.size() == 1
                      && live.links[0].hasContent && live.links[1].hasContent && !live.links[2].hasContent
                      && live.files == QStringList({QStringLiteral("assets/notes/note.md"),
                                                    QStringLiteral("assets/images/x.png")})
                      && live.reach.isNull() != isTile && live.bookmark == QStringLiteral("chapter"),
                  "everything is found");
            check(same(live, Content::of(page.toJson(), isTile)), "the same from the file");

            NotebookIndex index;
            index.set(QStringLiteral("k"), {1234567890123, 42}, live);
            index.set(QStringLiteral("empty"), {5, 6}, {});
            const NotebookIndex kept = NotebookIndex::fromData(index.toData());
            check(kept.size() == 2 && kept.contents().size() == 1
                      && same(kept.content(QStringLiteral("k")), live)
                      && kept.stamp(QStringLiteral("k")) == NotebookIndex::Stamp{1234567890123, 42}
                      && kept.stamp(QStringLiteral("empty")) == NotebookIndex::Stamp{5, 6}
                      && !kept.stamp(QStringLiteral("other")).exists(),
                  "kept as it was");
            const LinkOutlineEntry entry = kept.content(QStringLiteral("k")).links.value(0);
            check(entry.description == QStringLiteral("about a") && entry.iconColor == QColor(1, 2, 3, 44)
                      && entry.docPos == QPointF(40, 10) && entry.markdownSlots.value(0).slotIndex == 1,
                  "with all of a link");
        }
    }

    // ----- Links -----

    static void linksOfUnloaded()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        {
            const DocPtr doc = paged(path, 6);
            put(*doc, 1, link(QStringLiteral("a"), 300));
            put(*doc, 1, link(QStringLiteral("b"), 200, QStringLiteral("note-b")));
            put(*doc, 4, link(QStringLiteral("c"), 100, QStringLiteral("note-c")));
            check(markers(*doc) == QStringLiteral("1:200 4:100"), "before it is saved");
            check(doc->saveBundle(path), "saved with links");
        }
        const DocPtr doc = Document::loadBundle(path);
        check(!doc->isIndexReady() && markers(*doc).isEmpty(), "not known yet");
        doc->page(4);
        check(markers(*doc) == QStringLiteral("4:100"), "that of a loaded page is");
        doc->readIndex();
        check(doc->isIndexReady() && markers(*doc) == QStringLiteral("1:200 4:100"), "all are");
        check(outline(*doc) == QStringLiteral("b@1 c@4"), "those with notes");
        check(loadedPages(*doc) == 1 && !doc->modified, "without loading or changing any");

        // Not saved, and then out of memory
        put(*doc, 2, link(QStringLiteral("d"), 50));
        doc->page(1)->removeObject(QStringLiteral("b"));
        doc->markPageDirty(1);
        check(markers(*doc) == QStringLiteral("1:300 2:50 4:100"), "changes count at once");
        for (int i = 0; i < 6; ++i) {
            doc->evictPage(i);
        }
        check(loadedPages(*doc) == 0 && markers(*doc) == QStringLiteral("1:300 2:50 4:100"),
              "and after leaving memory");
    }

    static void linksOfCanvas()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("e.snb"));
        {
            const DocPtr doc = Document::createNew(QStringLiteral("Index"), Document::Mode::Edgeless);
            doc->getOrCreateTile(3, -2)->addObject(link(QStringLiteral("far"), 10, QStringLiteral("n1")));
            doc->getOrCreateTile(-1, 0)->addObject(link(QStringLiteral("near"), 20, QStringLiteral("n2")));
            check(doc->saveBundle(path), "saved");
        }
        const DocPtr doc = Document::loadBundle(path);
        doc->readIndex();
        const auto links = doc->enumerateLinkOutline();
        check(outline(*doc) == QStringLiteral("near@-1,0 far@3,-2") && doc->tileCount() == 0, "both are found");
        check(links.size() == 2 && links[1].docPos == QPointF(3 * 1024 + 40, -2 * 1024 + 10)
                  && links[1].pageIndex == -1, "at their place on the canvas");
        doc->getTile(3, -2)->removeObject(QStringLiteral("far"));
        doc->markTileDirty({3, -2});
        doc->removeTileIfEmpty(3, -2);
        check(outline(*doc) == QStringLiteral("near@-1,0"), "gone with its tile");
    }

    static void linksFollowPages()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        {
            const DocPtr doc = paged(path, 5);
            put(*doc, 1, link(QStringLiteral("a"), 1, QStringLiteral("a")));
            put(*doc, 3, link(QStringLiteral("b"), 3, QStringLiteral("b")));
            check(doc->saveBundle(path), "saved");
        }
        const DocPtr doc = Document::loadBundle(path);
        doc->readIndex();
        doc->insertPage(0);
        check(markers(*doc) == QStringLiteral("2:1 4:3") && outline(*doc) == QStringLiteral("a@2 b@4"), "inserted");
        doc->movePage(4, 1);
        check(markers(*doc) == QStringLiteral("1:3 3:1") && outline(*doc) == QStringLiteral("b@1 a@3"), "moved");
        const QJsonObject page = doc->page(1)->toJson();
        doc->removePage(1);
        check(markers(*doc) == QStringLiteral("2:1"), "removed");
        doc->restorePageFromSnapshot(3, page);
        check(markers(*doc) == QStringLiteral("2:1 3:3"), "and brought back");
        check(doc->saveBundle(path), "saved");
        doc->evictPage(3);
        check(!doc->isPageLoaded(3) && markers(*doc) == QStringLiteral("2:1 3:3"), "still after saving");
    }

    // ----- Keeping it, and what other programs do -----

    static void onlyChanged()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        {
            const DocPtr doc = paged(path, 4);
            put(*doc, 1, link(QStringLiteral("a"), 111));
            put(*doc, 2, link(QStringLiteral("b"), 222));
            check(doc->saveBundle(path), "saved");
        }
        DocPtr doc = Document::loadBundle(path);
        doc->readIndex();
        const QString file = indexFile(*doc);
        check(QFile::exists(file), "it is kept");
        // Something only the index says
        QByteArray data = bytes(file);
        data.replace("\"y\":111", "\"y\":555");
        data.replace("\"y\":222", "\"y\":666");
        write(file, data);
        const QDateTime before = QFileInfo(file).lastModified();
        doc = Document::loadBundle(path);
        doc->readIndex();
        check(markers(*doc) == QStringLiteral("1:555 2:666"), "no file is read again");
        check(QFileInfo(file).lastModified() == before, "nor is the index written");

        QByteArray page = bytes(pageFile(*doc, 1));
        page.replace("\"y\":111", "\"y\":1110");
        write(pageFile(*doc, 1), page);
        doc = Document::loadBundle(path);
        doc->readIndex();
        check(markers(*doc) == QStringLiteral("1:1110 2:666"), "only the changed one is");
        check(bytes(file).contains("\"y\":1110"), "and kept");
        check(QFile::remove(pageFile(*doc, 2)), "a page is gone");
        doc = Document::loadBundle(path);
        doc->readIndex();
        check(markers(*doc) == QStringLiteral("1:1110"), "and so is its link");
    }

    static void olderTime()
    {
        // Sync programs give files the time they have on the other device
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = paged(path, 2);
        put(*doc, 1, link(QStringLiteral("a"), 111));
        check(doc->saveBundle(path), "saved");
        doc = Document::loadBundle(path);
        doc->readIndex();
        QByteArray page = bytes(pageFile(*doc, 1));
        page.replace("\"y\":111", "\"y\":222");  // as long as before
        QFile file(pageFile(*doc, 1));
        check(file.open(QIODevice::WriteOnly) && file.write(page) == page.size() && file.flush()
                  && file.setFileTime(QDateTime::currentDateTime().addDays(-3), QFile::FileModificationTime),
              "changed by another device, three days ago");
        file.close();
        doc = Document::loadBundle(path);
        doc->readIndex();
        check(markers(*doc) == QStringLiteral("1:222"), "it is noticed");
    }

    static void damagedIndex()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = paged(path, 2);
        put(*doc, 1, link(QStringLiteral("a"), 111));
        check(doc->saveBundle(path), "saved");
        doc = Document::loadBundle(path);
        doc->readIndex();
        const QString file = indexFile(*doc);
        const QByteArray whole = bytes(file);
        QByteArray newer = whole;
        newer.replace("\"version\":1", "\"version\":2");
        for (const QByteArray& data : {QByteArray(), whole.left(whole.size() / 2), QByteArray("[]"), newer}) {
            write(file, data);
            doc = Document::loadBundle(path);
            doc->readIndex();
            check(markers(*doc) == QStringLiteral("1:111") && bytes(file) == whole, "it is made again");
        }
    }

    static void savedMeanwhile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = paged(path, 5);
        put(*doc, 1, link(QStringLiteral("a"), 111));
        put(*doc, 2, link(QStringLiteral("b"), 222));
        put(*doc, 3, image(qRgb(9, 9, 9)));
        check(doc->saveBundle(path), "saved");
        doc = Document::loadBundle(path);
        IndexCheck old = doc->indexCheck();
        old.run(false);
        doc->page(1)->removeObject(QStringLiteral("a"));
        doc->markPageDirty(1);
        put(*doc, 4, link(QStringLiteral("c"), 444));
        doc->removePage(2);
        check(doc->saveBundle(path), "saved before the index was there");
        for (int i = 0; i < 4; ++i) {
            doc->evictPage(i);
        }
        doc->takeIndex(old);
        check(loadedPages(*doc) == 0 && markers(*doc) == QStringLiteral("3:444"), "the files were older");
        doc->cleanUpInBackground();
        IndexWork::finish();
        doc = Document::loadBundle(path);
        doc->readIndex();
        check(markers(*doc) == QStringLiteral("3:444") && images(path).size() == 1, "the same later");

        IndexCheck cancelled = doc->indexCheck();
        cancelled.run(true);
        check(!cancelled.complete && !cancelled.allSeen, "not complete if it was cancelled");
    }

    static void waitFor(const std::function<bool()>& done, const QString& what)
    {
        QDeadlineTimer limit(20000);
        while (!done() && !limit.hasExpired()) {
            QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 20);
        }
        check(done(), what);
    }

    static void inBackground()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        {
            const DocPtr doc = paged(path, 30);
            put(*doc, 25, link(QStringLiteral("a"), 111));
            check(doc->saveBundle(path), "saved");
        }
        const DocPtr doc = Document::loadBundle(path);
        CanvasWidget viewportWidget;
        DocumentViewport& viewport = viewportWidget.viewport();
        QSignalSpy indexed(&viewport, &DocumentViewport::documentIndexed);
        viewport.setDocument(doc.get());
        waitFor([&] { return doc->isIndexReady(); }, "it is read");
        check(indexed.count() == 1 && markers(*doc) == QStringLiteral("25:111") && !doc->isPageLoaded(25),
              "and whoever shows it is told");
        viewport.setDocument(nullptr);
        // Closed before it could be read
        const DocPtr again = Document::loadBundle(path);
        viewport.setDocument(again.get());
        viewport.setDocument(nullptr);
        QCoreApplication::processEvents();
        check(!again->isIndexReady() && indexed.count() == 1, "not for a notebook that is closed");
        again->cleanUpInBackground();
    }

    static void saveAsMeanwhile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const QString other = dir.filePath(QStringLiteral("other.snb"));
        {
            const DocPtr doc = paged(path, 4);
            put(*doc, 2, link(QStringLiteral("a"), 111));
            check(doc->saveBundle(path), "saved");
        }
        const DocPtr doc = Document::loadBundle(path);
        CanvasWidget viewportWidget;
        DocumentViewport& viewport = viewportWidget.viewport();
        viewport.setDocument(doc.get());
        check(doc->saveBundle(other), "saved elsewhere at once");
        waitFor([&] { return doc->isIndexReady(); }, "it is read from there");
        check(markers(*doc) == QStringLiteral("2:111"), "with the link");
        viewport.setDocument(nullptr);
    }

    static void bookmarks()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        {
            const DocPtr doc = paged(path, 6);
            doc->setBookmark(1, QStringLiteral("one"));
            doc->setBookmark(4);
            check(doc->saveBundle(path), "saved");
        }
        const DocPtr doc = Document::loadBundle(path);
        doc->readIndex();
        const auto all = doc->getBookmarks();
        check(all.size() == 2 && all[0].pageIndex == 1 && all[0].label == QStringLiteral("one")
                  && all[1].pageIndex == 4 && all[1].label == QStringLiteral("Bookmark 5"), "they are saved");
        check(doc->nextBookmark(1) == 4 && doc->nextBookmark(4) == 1 && doc->prevBookmark(1) == 4
                  && doc->prevBookmark(4) == 1 && doc->bookmarkCount() == 2, "and found in turn");
        check(loadedPages(*doc) == 0, "without loading pages");
    }

    // ----- Cleaning up -----

    /// Images on pages 1 and 2, and one on none
    static DocPtr withImages(const QString& path)
    {
        DocPtr doc = paged(path, 4);
        put(*doc, 1, image(qRgb(200, 0, 0)));
        put(*doc, 2, image(qRgb(0, 200, 0)));
        put(*doc, 3, image(qRgb(0, 0, 200)));
        check(doc->saveBundle(path) && images(path).size() == 3, "three images");
        doc->page(3)->objects.clear();
        doc->markPageDirty(3);
        check(doc->saveBundle(path) && images(path).size() == 3, "all are kept for undo");
        return doc;
    }

    static QString imageOf(Document& doc, int page)
    {
        return static_cast<ImageObject*>(doc.page(page)->objects.front().get())->imagePath;
    }

    static void unusedImages()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = withImages(path);
        const QStringList used{imageOf(*doc, 1), imageOf(*doc, 2)};
        doc->cleanupOrphanedAssets();
        QStringList left = images(path);
        check(left.size() == 2 && left.contains(used[0]) && left.contains(used[1]), "only the third is deleted");
        // Without anything in memory, and with what is kept on the device
        for (int i = 0; i < 2; ++i) {
            write(path + QStringLiteral("/assets/images/leftover.png"), "x");
            doc = Document::loadBundle(path);
            doc->cleanupOrphanedAssets();
            check(images(path) == left && loadedPages(*doc) == 0, "a leftover of a crash is deleted");
        }
        // The page went with its image
        doc->removePage(1);
        check(doc->saveBundle(path), "saved without the page");
        doc->cleanupOrphanedAssets();
        check(images(path) == QStringList{used[1]}, "its image, too");
    }

    static void inDoubt()
    {
        QTemporaryDir dir;
        const auto kept = [&](const QString& name, const std::function<void(const QString&, Document&)>& prepare) {
            const QString path = dir.filePath(name + QStringLiteral(".snb"));
            DocPtr doc = withImages(path);
            doc->cleanUpInBackground();
            IndexWork::stop(path);  // whatever it got to
            write(path + QStringLiteral("/assets/images/perhaps.png"), "x");
            const int before = static_cast<int>(images(path).size());
            prepare(path, *doc);
            doc = Document::loadBundle(path);
            if (check(doc != nullptr, name + ": opened")) {
                doc->readIndex();
                doc->cleanupOrphanedAssets();
            }
            check(images(path).size() == before, name + ": nothing is deleted");
        };
        kept(QStringLiteral("damaged"), [](const QString&, Document& doc) {
            const QByteArray data = bytes(pageFile(doc, 2));
            write(pageFile(doc, 2), data.left(data.size() / 2));
        });
        kept(QStringLiteral("empty"), [](const QString&, Document& doc) { write(pageFile(doc, 2), {}); });
        kept(QStringLiteral("missing"), [](const QString&, Document& doc) {
            check(QFile::remove(pageFile(doc, 2)), "a page has yet to arrive");
        });
        kept(QStringLiteral("unreadable"), [](const QString&, Document& doc) {
            const QString file = pageFile(doc, 0);
            check(QFile::remove(file) && QDir().mkpath(file), "a page can't be opened");
        });
        // Two devices: the page is there, the list that has it isn't yet
        QTemporaryDir other;
        const QString path = other.filePath(QStringLiteral("n.snb"));
        DocPtr doc = withImages(path);
        doc->cleanupOrphanedAssets();
        const QString late = QUuid::createUuid().toString(QUuid::WithoutBraces);
        QByteArray page = bytes(pageFile(*doc, 1));
        page.replace(imageOf(*doc, 1).toUtf8(), "late.png");
        write(path + QStringLiteral("/pages/%1.json").arg(late), page);
        write(path + QStringLiteral("/assets/images/late.png"), "x");
        write(path + QStringLiteral("/assets/images/unused.png"), "x");
        doc->cleanupOrphanedAssets();
        check(images(path).contains(QStringLiteral("late.png"))
                  && !images(path).contains(QStringLiteral("unused.png")), "the image of an unlisted page is kept");
    }

    static void usedMeanwhile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        DocPtr doc = withImages(path);
        doc = Document::loadBundle(path);
        doc->readIndex();
        write(path + QStringLiteral("/assets/images/new.png"), "x");
        // Another device put it on page 0, whose file the index has already seen
        QByteArray page = bytes(pageFile(*doc, 1));
        page.replace(imageOf(*doc, 1).toUtf8(), "new.png");
        page.replace(doc->pageUuidAt(1).toUtf8(), doc->pageUuidAt(0).toUtf8());
        write(pageFile(*doc, 0), page);
        doc->evictPage(1);
        doc->cleanUpInBackground();
        IndexWork::finish();
        check(images(path).size() == 3 && images(path).contains(QStringLiteral("new.png")),
              "it is looked at again before anything is deleted");
    }

    static void closing()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        withImages(path).reset();
        QString index;
        {
            DocumentManager manager;
            Document* doc = manager.loadDocument(path);
            if (!check(doc != nullptr, "opened")) {
                return;
            }
            doc->readIndex();
            index = indexFile(*doc);
            manager.closeDocument(doc);
            IndexWork::finish();
            check(images(path).size() == 2, "the unused one is deleted");

            // Nothing happened
            const QDateTime before = QFileInfo(index).lastModified();
            doc = manager.loadDocument(path);
            doc->readIndex();
            manager.closeDocument(doc);
            IndexWork::finish();
            check(QFileInfo(index).lastModified() == before, "nothing to do the next time");

            // Without saving: undoing it is up to the files
            doc = manager.loadDocument(path);
            doc->readIndex();
            doc->page(1)->objects.clear();
            doc->markPageDirty(1);
            manager.closeDocument(doc);
            IndexWork::finish();
            check(images(path).size() == 2, "discarded changes delete nothing");

            doc = manager.loadDocument(path);
            doc->readIndex();
            put(*doc, 0, link(QStringLiteral("a"), 111));
            check(manager.saveDocument(doc), "saved");
        }
        // The app ended with it open
        check(bytes(index).contains("\"y\":111"), "the index is kept at the end");
        const DocPtr doc = Document::loadBundle(path);
        const IndexCheck known = [&] {
            IndexCheck check = doc->indexCheck();
            check.run(false);
            return check;
        }();
        check(known.complete && !known.unusedImages, "and nothing is left to do");
    }

    static void stopped()
    {
        const QString path = QStringLiteral("/nowhere/n.snb");
        std::atomic_int seen = 0;
        const auto untilCancelled = [&](const std::atomic_bool& cancelled) {
            QDeadlineTimer limit(20000);
            while (!cancelled && !limit.hasExpired()) {
                QThread::msleep(1);
            }
            seen += cancelled ? 1 : 100;
        };
        IndexWork::start(path, untilCancelled);
        IndexWork::stop(QStringLiteral("/nowhere/other.snb"));
        check(seen == 0, "not by another notebook");
        IndexWork::start(path, untilCancelled);
        check(seen == 1, "by the next one of the same");
        IndexWork::stop(QStringLiteral("/nowhere/./x/../n.snb"));
        check(seen == 2, "by its name in another way");

        // Opening waits for it
        QTemporaryDir dir;
        const QString bundle = dir.filePath(QStringLiteral("n.snb"));
        paged(bundle, 1);
        IndexWork::start(bundle, untilCancelled);
        const DocPtr doc = Document::loadBundle(bundle);
        check(doc && seen == 3, "opening the notebook stops it");
        IndexWork::start(path, [&](const std::atomic_bool&) { QThread::msleep(50); seen = 50; });
        IndexWork::finish();
        check(seen == 50, "at the end it is waited for");
    }

    static void deletedNotebook()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        for (const bool wait : {false, true}) {
            DocPtr doc = withImages(path);
            const QString id = doc->id;
            doc->cleanUpInBackground();
            doc.reset();
            if (wait) {
                IndexWork::finish();
            }
            // As Launcher::deleteNotebooks() does
            IndexWork::stop(path);
            DeviceStore::remove(id, path);
            check(QDir(path).removeRecursively(), "deleted");
            check(DeviceStore::folder(id, path, false).isEmpty(), "nothing is left on the device");
            QDirIterator files(DeviceStore::root(), {QStringLiteral("index.json")}, QDir::Files,
                               QDirIterator::Subdirectories);
            check(!files.hasNext(), "no index anywhere");
        }
    }

    // ----- PDFs -----

    static QString pdf(const QTemporaryDir& dir, const QString& name, int pages)
    {
        const QString path = dir.filePath(name);
        QPdfWriter writer(path);
        writer.setPageSize(QPageSize(QSizeF(300, 400), QPageSize::Point));
        QPainter painter(&writer);
        for (int i = 0; i < pages; ++i) {
            if (i > 0) {
                writer.setPageSize(QPageSize(QSizeF(300 + i, 400), QPageSize::Point));
                writer.newPage();
            }
            painter.fillRect(QRect(100, 100, 500 + i * 100, 500), Qt::blue);
        }
        painter.end();
        return path;
    }

    static void fromPdf()
    {
        QTemporaryDir dir;
        const DocPtr doc = Document::createForPdf(QStringLiteral("PDF"), pdf(dir, QStringLiteral("a.pdf"), 12));
        check(doc->pageCount() == 12 && loadedPages(*doc) == 0 && !doc->modified, "no page is made yet");
        const QSizeF size = doc->pageSizeAt(7);
        check(qAbs(size.width() - 307 * 96.0 / 72.0) < 1.5, "but the sizes are known");
        const Page* page = doc->page(7);
        check(page && page->backgroundType == Page::BackgroundType::PDF && page->pdfPageNumber == 7
                  && page->size == size && page->uuid == doc->pageUuidAt(7) && loadedPages(*doc) == 1,
              "it is made when it is looked at");
        check(!doc->isPageDirty(7), "which is no change");
        doc->page(3)->activeLayer()->addStroke(stroke());
        doc->markPageDirty(3);
        doc->evictPage(3);
        doc->evictPage(7);
        check(doc->isPageLoaded(3) && !doc->isPageLoaded(7), "only what can be made again leaves memory");
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        check(doc->saveBundle(path), "saved");
        check(QDir(path + QStringLiteral("/pages")).entryList(QDir::Files).size() == 1, "one page has a file");
        const DocPtr again = Document::loadBundle(path);
        check(again->pageCount() == 12 && again->page(3)->activeLayer()->strokes().size() == 1
                  && again->page(11)->pdfPageNumber == 11 && again->pageSizeAt(11) == doc->pageSizeAt(11),
              "and all of them are there");
    }

    static void longPdf()
    {
        QTemporaryDir dir;
        const DocPtr doc = Document::createForPdf(QStringLiteral("PDF"), pdf(dir, QStringLiteral("a.pdf"), 80));
        doc->page(3)->activeLayer()->addStroke(stroke());
        doc->markPageDirty(3);
        CanvasWidget viewportWidget;
        DocumentViewport& viewport = viewportWidget.viewport();
        CanvasWidget::of(viewport).resize(600, 500);
        viewport.setDocument(doc.get());
        for (int i = 0; i < 80; i += 2) {
            viewport.setVerticalScrollFraction(i / 80.0);  // as the scroll bar does
            CanvasWidget::of(viewport).grab();
            QCoreApplication::processEvents();
        }
        waitFor([&] { return loadedPages(*doc) < 12; }, "when the view rests, only pages around it are in memory");
        check(doc->isPageLoaded(viewport.currentPageIndex()) && viewport.currentPageIndex() > 70,
              "among them the one that is shown");
        check(doc->isPageLoaded(3), "what was written on one stays");
        viewport.setDocument(nullptr);
    }

    static void pagesOfPdf()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const DocPtr source = Document::createForPdf(QStringLiteral("S"), pdf(dir, QStringLiteral("b.pdf"), 5));
        DocPtr doc = Document::createForPdf(QStringLiteral("PDF"), pdf(dir, QStringLiteral("a.pdf"), 8));
        // Compared with looking at every page
        const auto right = [&](const QString& when) {
            QMap<std::pair<QString, int>, int> first;
            QStringList sources{QString(), QStringLiteral("none")};
            for (int i = doc->pageCount() - 1; i >= 0; --i) {
                QString id;
                int page = -1;
                if (doc->pdfBindingWithoutLoading(i, id, page)) {
                    first[{id, page}] = i;
                    sources.append(id);
                }
            }
            for (const QString& id : std::as_const(sources)) {
                for (int page = -1; page < 10; ++page) {
                    if (!check(doc->notebookPageIndexForSourcePage(id, page) == first.value({id, page}, -1),
                               QStringLiteral("%1: page %2 of '%3'").arg(when).arg(page).arg(id))) {
                        return;
                    }
                }
                check(!id.isEmpty() || doc->notebookPageIndexForPdfPage(4) == first.value({id, 4}, -1), when);
            }
        };
        right(QStringLiteral("at first"));
        doc->insertPage(2);
        right(QStringLiteral("inserted"));
        doc->movePage(6, 0);
        right(QStringLiteral("moved"));
        const QJsonObject page = doc->page(4)->toJson();
        doc->removePage(4);
        right(QStringLiteral("removed"));
        doc->restorePageFromSnapshot(7, page);
        right(QStringLiteral("brought back"));
        QStringList pages;
        for (int i = 0; i < 5; ++i) {
            pages.append(source->pageUuidAt(i));
        }
        doc->importPagesFrom(source.get(), pages, 3);
        doc->importPagesFrom(source.get(), pages.mid(1, 2), 0);  // twice: the first one counts
        right(QStringLiteral("imported"));
        check(doc->sourceRuns().size() == 4, "in turns");
        check(doc->saveBundle(path), "saved");
        right(QStringLiteral("saved"));
        doc = Document::loadBundle(path);
        right(QStringLiteral("opened"));

        const auto runs = doc->sourceRuns();
        QVector<int> slotOf(doc->pageCount(), -1);
        for (const auto& run : runs) {
            for (int i = run.firstPage; i <= run.lastPage; ++i) {
                slotOf[i] = run.slot;
            }
        }
        for (int i = 0; i < doc->pageCount(); ++i) {
            QString id;
            int number = -1;
            const bool isPdf = doc->pdfBindingWithoutLoading(i, id, number);
            check(slotOf[i] == (isPdf ? doc->paletteSlotForSource(id) : -1), "its colour on the scroll bar");
        }
        check(loadedPages(*doc) == 0, "no page was loaded for any of it");
    }

    static void importedPages()
    {
        PdfSource map;
        map.pageMap = {{10, 0}, {20, 1}, {30, 1}};
        check(map.originalAt(0) == 10 && map.originalAt(1) == -1 && map.originalAt(2) == -1, "which page it was");
        const PdfSource copy = map;
        map.pageMap.remove(30);
        check(map.originalAt(1) == 20 && copy.originalAt(1) == -1 && map.pageMapToJson().size() == 2
                  && copy.pageMapToJson().size() == 3, "after a change, too");

        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("n.snb"));
        const DocPtr source = Document::createForPdf(QStringLiteral("S"), pdf(dir, QStringLiteral("b.pdf"), 6));
        {
            const DocPtr doc = Document::createNew(QStringLiteral("N"));
            check(doc->saveBundle(path) && !doc->needsMaterialization(), "nothing is imported");
            doc->importPagesFrom(source.get(), {source->pageUuidAt(4), source->pageUuidAt(2)}, 1);
            doc->importPagesFrom(source.get(), {source->pageUuidAt(4)}, 1);  // the same page twice
            check(doc->saveBundle(path) && doc->needsMaterialization(), "pages of another PDF");
        }
        DocPtr doc = Document::loadBundle(path);
        check(doc->needsMaterialization() && loadedPages(*doc) == 0, "without loading them");
        check(doc->saveBundle(path, /*finalize=*/true) && !doc->needsMaterialization(), "they are taken in");
        check(loadedPages(*doc) == 0, "without loading them either");
        doc = Document::loadBundle(path);
        check(!doc->needsMaterialization(), "for good");
        const QByteArray list = bytes(path + QStringLiteral("/notebook.json"));
        check(doc->saveBundle(path, /*finalize=*/true) && bytes(path + QStringLiteral("/notebook.json")) == list,
              "a page that is there twice isn't taken in again");
        doc->importPagesFrom(source.get(), {source->pageUuidAt(0)}, 0);
        check(doc->needsMaterialization(), "until there is another one");
    }
};
