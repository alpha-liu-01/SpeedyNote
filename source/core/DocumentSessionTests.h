#pragma once

// ============================================================================
// DocumentSessionTests - what the views of a document share
// ============================================================================
// Run with: speedynote --test-document-session (debug-output builds)
// ============================================================================

#include "../viewport/CanvasWidget.h"
#include "AutoSave.h"
#include "Document.h"
#include "DocumentManager.h"
#include "DocumentSession.h"
#include "DocumentViewport.h"
#include "Page.h"
#include "../MainWindow.h"
#include "../app/Ocr.h"
#include "../layers/VectorLayer.h"
#include "../objects/OcrTextObject.h"
#include "../objects/TextBoxObject.h"
#include "../ocr/OcrWorker.h"
#include "../ui/sidebars/LayerPanel.h"
#include "../ui/panels/InlineTextBoxEditor.h"
#include "../viewport/tools/LassoController.h"
#include "../viewport/tools/ObjectSelectController.h"
#include "../viewport/tools/TextBoxController.h"

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <functional>
#include <memory>
#include <random>

class DocumentSessionTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<bool()> fn; };
        const Test tests[] = {
            {"a stroke drawn in one view shows in the other", testStrokeInBoth},
            {"two zooms don't take the painted strokes from each other", testTwoZooms},
            {"a layer hidden in one view only", testLayersShown},
            {"one history: either view undoes, both know", testOneHistory},
            {"the history outlives a view, not the document", testHistoryLives},
            {"undo finishes the text typed in another view first", testUndoFinishesOther},
            {"an object removed in one view leaves the other's selection", testObjectGone},
            {"a lasso selection goes when another view changes its page", testLassoElsewhere},
            {"a page stays loaded as long as any view needs it", testPagesNeeded},
            {"a tile stays loaded as long as any view needs it", testTilesNeeded},
            {"undo finds its page after pages moved, came and went", testUndoAfterPageMoves},
            {"pages that were moved go back, wherever the others are by now", testPagesMoved},
            {"new pages can be undone, with what was written on them", testPagesInserted},
            {"moving, adding, copying and deleting at random, back and forth", testPagesAtRandom},
            {"thousands of pages deleted, and back while others moved", testManyPagesReturn},
            {"copies of pages have their own notes and stay where the links lead", testPagesDuplicated},
            {"undo finds its layer after layers moved, came and went", testUndoAfterLayerMoves},
            {"what is gone stays noted when its page or tile comes back", testDeletedStayNoted},
            {"deleted pages come back where they were", testDeletedPagesReturn},
            {"both views follow the list of pages", testPageListInBoth},
            {"the page one looks at stays in place while others come and go", testPlaceStays},
            {"every change is reported, with its place and origin", testReports},
            {"text recognition is told pages, not numbers", testOcrDirty},
            {"the paper of all pages: saved, and unloaded again", testPaperPages},
            {"the paper of a canvas: tiles that aren't loaded too", testPaperTiles},
            {"the paper in parts, while pages come and go", testPaperInParts},
            {"the manager tells of changes, whoever makes them", testManager},
            {"the app: layers of a page are saved, the tab is marked", testAppLayers},
            {"the app: reading a whole notebook, a few pages at a time", testAppReadsAll},
        };
        int passed = 0;
        int failed = 0;
        for (const Test& t : tests) {
            s_failures = 0;
            const bool ok = t.fn() && s_failures == 0;
            qDebug().noquote() << (ok ? "  PASS" : "  FAIL") << t.name;
            ok ? ++passed : ++failed;
        }
        qDebug().noquote() << QStringLiteral("=== Results: %1 passed, %2 failed ===")
                                  .arg(passed).arg(failed);
        return failed == 0;
    }

private:
    static inline int s_failures = 0;

    static bool check(bool condition, const QString& what)
    {
        if (!condition) {
            ++s_failures;
            qWarning().noquote() << "    check failed:" << what;
        }
        return condition;
    }

    using View = CanvasWidget::Owned;

    static View viewOf(Document* doc)
    {
        View view = CanvasWidget::createOwned();
        CanvasWidget::of(view)->resize(800, 600);
        view->setDocument(doc);
        CanvasWidget::of(view)->grab();
        QCoreApplication::processEvents();  // it fits the width first
        view->setZoomLevel(1.0);
        view->setPanOffset(QPointF(-20, -20));
        return view;
    }

    /// A document with two views.
    struct Two {
        std::unique_ptr<Document> doc;
        View a;
        View b;

        explicit Two(int pages = 3, Document::Mode mode = Document::Mode::Paged)
            : doc(Document::createNew(QStringLiteral("Two views"), mode))
        {
            while (!doc->isEdgeless() && doc->pageCount() < pages) doc->addPage();
            a = viewOf(doc.get());
            b = viewOf(doc.get());
        }
        ~Two()
        {
            a.reset();
            b.reset();
        }
        DocumentSession& session() const { return *a->session(); }
        QVector<VectorStroke>& strokes(int page = 0) const
        {
            return doc->page(page)->activeLayer()->strokes();
        }
    };

    static PointerEvent event(const DocumentViewport& view, PointerEvent::Type type, QPointF at, int page)
    {
        PointerEvent pe;
        pe.type = type;
        pe.source = PointerEvent::Stylus;
        pe.viewportPos = view.document()->isEdgeless() ? view.documentToViewport(at)
                                                       : view.pageToViewport(page, at);
        pe.pageHit = view.viewportToPage(pe.viewportPos);
        pe.button = Qt::LeftButton;
        pe.buttons = type == PointerEvent::Release ? Qt::NoButton : Qt::LeftButton;
        pe.pressure = 1.0;
        return pe;
    }

    static void drag(DocumentViewport& view, const QVector<QPointF>& path, int page = 0)
    {
        view.handlePointerEvent(event(view, PointerEvent::Press, path.first(), page));
        for (int i = 1; i < path.size(); ++i) {
            for (int s = 1; s <= 6; ++s) {
                view.handlePointerEvent(event(view, PointerEvent::Move,
                    path[i - 1] + (path[i] - path[i - 1]) * (s / 6.0), page));
            }
        }
        view.handlePointerEvent(event(view, PointerEvent::Release, path.last(), page));
    }

    static void draw(DocumentViewport& view, QPointF from, QPointF to, int page = 0)
    {
        view.setCurrentTool(ToolType::Pen);
        drag(view, {from, to}, page);
    }

    static VectorStroke line(QPointF from, QPointF to)
    {
        VectorStroke s;
        s.color = Qt::black;
        s.baseThickness = 4.0;
        for (int i = 0; i <= 10; ++i) {
            StrokePoint pt;
            pt.pos = from + (to - from) * (i / 10.0);
            pt.pressure = 1.0;
            s.points.append(pt);
        }
        s.updateBoundingBox();
        return s;
    }

    static TextBoxObject* addTextBox(DocumentViewport& view, int page, const QString& text)
    {
        auto box = std::make_unique<TextBoxObject>();
        box->position = QPointF(100, 100);
        box->size = QSizeF(200, 60);
        box->text = text;
        TextBoxObject* const raw = box.get();
        view.document()->page(page)->addObject(std::move(box));
        view.document()->markPageDirty(page);
        view.pushObjectInsertUndo(raw, page);
        return raw;
    }

    static std::unique_ptr<Document> saved(const QTemporaryDir& dir, int pages, bool edgeless = false)
    {
        const QString path = dir.filePath(QStringLiteral("saved.snb"));
        auto doc = Document::createNew(QStringLiteral("Saved"), edgeless ? Document::Mode::Edgeless
                                                                         : Document::Mode::Paged);
        for (int i = 0; i < pages; ++i) {
            if (edgeless) {
                doc->getOrCreateTile(i, 0)->activeLayer()->addStroke(line({100, 100}, {500, 400}));
                doc->markTileDirty({i, 0});
            } else {
                if (i > 0) doc->addPage();
                doc->page(i)->activeLayer()->addStroke(line({100, 100}, {500, 400}));
                doc->markPageDirty(i);
            }
        }
        check(doc->saveBundle(path), "saved");
        doc.reset();
        return Document::loadBundle(path);
    }

    // ----- Two views -----

    static bool testStrokeInBoth()
    {
        for (const auto mode : {Document::Mode::Paged, Document::Mode::Edgeless}) {
            Two t(2, mode);
            check(t.a->session() == t.b->session(), "they share a session");
            const QImage before = CanvasWidget::of(t.b)->grab().toImage();
            QSignalSpy modified(t.a.get(), &DocumentViewport::documentModified);
            draw(*t.a, {150, 150}, {400, 300});
            check(modified.count() == 1, "the view it was drawn in tells the app");
            const QImage after = CanvasWidget::of(t.b)->grab().toImage();
            check(after != before, "the other one shows it");
            check(after == CanvasWidget::of(t.a)->grab().toImage(), "the same as the one it was drawn in");
            t.b->undo();
            check(CanvasWidget::of(t.a)->grab().toImage() == before && CanvasWidget::of(t.b)->grab().toImage() == before,
                  "undone in the other, it is gone from both");
        }
        return true;
    }

    /// Without the GPU a layer has one picture of its strokes, for one zoom.
    static bool testTwoZooms()
    {
        for (const qreal other : {0.5, 1.0, 6.0}) {
            Two t(2);
            t.b->setZoomLevel(other);
            t.b->setPanOffset(other > 1 ? QPointF(85, 85) : QPointF(20, 20));
            for (int i = 0; i < 50; ++i) t.strokes() << line({30.0 + i * 5, 60}, {90.0 + i * 5, 400});
            CanvasWidget* const a = CanvasWidget::of(t.a);
            CanvasWidget* const b = CanvasWidget::of(t.b);
            const VectorLayer* const layer = t.doc->page(0)->activeLayer();
            b->grab();
            a->grab();
            check(layer->isCacheValidForZoom(1.0), "painted for the view that came last");
            draw(*t.a, {100, 100}, {160, 130});
            const auto part = [](CanvasWidget* view, QImage& into, const QRect& rect) {
                QPainter painter(&into);
                view->render(&painter, rect.topLeft(), QRegion(rect));
            };
            const QRect inB = QRectF(t.b->pageToViewport(0, {90, 90}), t.b->pageToViewport(0, {180, 140})).toAlignedRect()
                              & QRect(0, 0, 390, 290);
            QImage picture(b->size(), QImage::Format_RGB32);
            part(b, picture, inB);
            check(layer->isCacheValidForZoom(1.0), QStringLiteral("the other view, at %1, leaves it alone").arg(other));
            const QImage whole = b->grab().toImage().convertToFormat(QImage::Format_RGB32);
            int differ = 0;
            for (int y = inB.top() + 1; y < inB.bottom(); ++y) {
                for (int x = inB.left() + 1; x < inB.right(); ++x) {
                    differ += qAbs(qGray(picture.pixel(x, y)) - qGray(whole.pixel(x, y))) > 40;
                }
            }
            check(!inB.isEmpty() && differ * 100 <= inB.width() * inB.height(), QStringLiteral("and shows the same, %1 pixels differ").arg(differ));
        }
        return true;
    }

    static bool testLayersShown()
    {
        for (const auto mode : {Document::Mode::Paged, Document::Mode::Edgeless}) {
            Two t(1, mode);
            const bool canvas = t.doc->isEdgeless();
            const QImage empty = CanvasWidget::of(t.a)->grab().toImage();
            canvas ? void(t.doc->addEdgelessLayer(QStringLiteral("Answers"))) : void(t.doc->page(0)->addLayer(QStringLiteral("Answers")));
            for (DocumentViewport* view : {t.a.get(), t.b.get()}) {
                canvas ? view->setEdgelessActiveLayerIndex(1) : void(t.doc->page(0)->activeLayerIndex = 1);
            }
            draw(*t.a, {150, 150}, {400, 300});
            auto box = std::make_unique<TextBoxObject>();
            box->position = QPointF(200, 350);
            box->size = QSizeF(200, 60);
            box->text = QStringLiteral("42");
            box->setLayerAffinity(0);
            Page* const on = canvas ? t.doc->getTile(0, 0) : t.doc->page(0);
            on->addObject(std::move(box));
            const QPointF there = canvas ? QPointF(300, 380) : t.a->pagePosition(0) + QPointF(300, 380);
            const QImage with = CanvasWidget::of(t.a)->grab().toImage();
            check(with != empty && CanvasWidget::of(t.b)->grab().toImage() == with, "both show it");
            check(t.b->objectAtPoint(there), "the text can be taken");
            const QString id = canvas ? t.doc->edgelessLayers()[1].id : on->layer(1)->name;
            QSignalSpy modified(t.b.get(), &DocumentViewport::documentModified);
            t.b->setLayersShown({{id, false}});
            check(CanvasWidget::of(t.b)->grab().toImage() == empty, "hidden in one of them, with the text on it");
            check(CanvasWidget::of(t.a)->grab().toImage() == with, "the other one still shows it");
            check(!t.b->objectAtPoint(there) && t.a->objectAtPoint(there), "what isn't seen can't be taken");
            check(on->layer(1)->visible && modified.isEmpty(), "the notebook is as it was");
            // And the other way round: shown although the notebook hides it
            canvas ? t.doc->setEdgelessLayerVisible(1, false) : void(on->layer(1)->visible = false);
            t.b->setLayersShown({{id, true}});
            t.a->update();
            check(CanvasWidget::of(t.b)->grab().toImage() == with && CanvasWidget::of(t.a)->grab().toImage() == empty, "shown in one only");
        }
        return true;
    }

    static bool testOneHistory()
    {
        Two t;
        QVector<bool> undoA, undoB, redoB;
        QObject::connect(t.a.get(), &DocumentViewport::undoAvailableChanged, [&](bool on) { undoA << on; });
        QObject::connect(t.b.get(), &DocumentViewport::undoAvailableChanged, [&](bool on) { undoB << on; });
        QObject::connect(t.b.get(), &DocumentViewport::redoAvailableChanged, [&](bool on) { redoB << on; });
        draw(*t.a, {100, 100}, {300, 100});
        check(!undoA.isEmpty() && undoA.last() && !undoB.isEmpty() && undoB.last(),
              "both can undo it");
        draw(*t.b, {100, 200}, {300, 200});
        check(t.strokes().size() == 2, "two strokes");
        const QString first = t.strokes().first().id;
        t.a->undo();
        check(t.strokes().size() == 1 && t.strokes().first().id == first,
              "the last one goes first, wherever it was drawn");
        check(!redoB.isEmpty() && redoB.last() && t.b->canRedo(), "and either can redo it");
        t.b->redo();
        check(t.strokes().size() == 2 && !t.a->canRedo(), "which it does");

        // It goes where the change is, the other one stays
        draw(*t.a, {100, 300}, {300, 300});
        t.b->scrollToPage(2);
        t.a->scrollToPage(1);
        const QPointF stays = t.a->panOffset();
        check(!t.b->visiblePages().contains(0), "page 1 isn't in view");
        t.b->undo();
        check(t.b->visiblePages().contains(0), "undo goes there");
        check(t.a->panOffset() == stays, "in this view only");
        return true;
    }

    static bool testHistoryLives()
    {
        QTemporaryDir dir;
        DocumentManager manager;
        Document* doc = manager.createDocument();
        View a = viewOf(doc);
        draw(*a, {100, 100}, {300, 100});
        a.reset();
        View b = viewOf(doc);
        check(b->canUndo(), "another view can undo it");
        b->undo();
        check(doc->page(0)->activeLayer()->strokeCount() == 0 && b->canRedo(), "and does");
        const std::weak_ptr<DocumentSession> session = DocumentSession::of(doc);
        b->setDocument(nullptr);
        check(!b->canUndo() && !b->canRedo() && !session.expired(), "the document is still open");
        manager.closeDocument(doc);
        check(session.expired(), "and now it is closed");

        // A view that is still there when the document goes
        auto own = Document::createNew(QStringLiteral("Gone first"));
        View c = viewOf(own.get());
        draw(*c, {100, 100}, {300, 100});
        own.reset();
        check(!c->canUndo() && !c->session()->document(), "it has no history left");
        c->undo();
        c.reset();
        return true;
    }

    static bool testUndoFinishesOther()
    {
        Two t;
        TextBoxObject* box = addTextBox(*t.a, 0, QStringLiteral("Before"));
        const QString id = box->id;
        t.b->startInlineTextEdit(box, false);
        check(t.b->m_textBoxes->hasActiveInlineTextEdit(), "typing in the second view");
        CanvasWidget::of(t.b)->textEditorWidget()->editor()->setPlainText(QStringLiteral("After"));
        draw(*t.a, {100, 300}, {300, 300});
        t.a->undo();
        check(!t.b->m_textBoxes->hasActiveInlineTextEdit(), "undo in the first ends that");
        const auto text = [&] {
            auto* now = dynamic_cast<TextBoxObject*>(t.doc->page(0)->objectById(id));
            return now ? now->text : QString();
        };
        check(text() == QLatin1String("Before") && t.strokes().size() == 1,
              "what was finished last is undone first");
        t.a->redo();
        check(text() == QLatin1String("After"), "and nothing typed is lost");
        return true;
    }

    static bool testObjectGone()
    {
        Two t;
        TextBoxObject* box = addTextBox(*t.a, 0, QStringLiteral("Box"));
        const QString id = box->id;
        for (DocumentViewport* view : {t.a.get(), t.b.get()}) {
            view->setCurrentTool(ToolType::ObjectSelect);
            view->selectObject(box);
        }
        t.b->m_objectTool->m_hoveredObject = box;
        QSignalSpy told(t.b.get(), &DocumentViewport::objectSelectionChanged);
        t.session().setActiveView(t.a.get());
        t.a->m_objectTool->deleteSelectedObjects();
        check(!t.doc->page(0)->objectById(id), "deleted in the first view");
        check(!t.b->hasSelectedObjects() && !t.b->m_objectTool->hoveredObject() && told.count() == 1,
              "the second has no pointer to it");
        CanvasWidget::of(t.b)->grab();

        t.a->undo();
        InsertedObject* back = t.doc->page(0)->objectById(id);
        if (!check(back, "it is back")) return false;
        t.b->selectObject(back);
        t.a->undo();  // its insertion
        check(!t.b->hasSelectedObjects() && !t.doc->page(0)->objectById(id),
              "undoing its insertion does the same");
        t.a->redo();
        t.b->selectObject(t.doc->page(0)->objectById(id));
        t.a->deletePagesWithUndo({0});
        check(!t.b->hasSelectedObjects(), "and so does deleting its page");
        CanvasWidget::of(t.b)->grab();
        return true;
    }

    static void lassoAround(DocumentViewport& view, const QRectF& r, int page)
    {
        view.setCurrentTool(ToolType::Lasso);
        drag(view, {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft(), r.topLeft()}, page);
    }

    static bool testLassoElsewhere()
    {
        Two t;
        t.strokes(0) << line({120, 120}, {300, 140});
        t.doc->markPageDirty(0);
        lassoAround(*t.b, {90, 90, 260, 90}, 0);
        check(t.b->hasLassoSelection(), "selected in the second view");
        {
            const DocumentSession::ChangeFrom from(t.session(), DocumentChange::Origin::Ocr);
            t.doc->markPageDirty(0);
        }
        t.session().setActiveView(t.a.get());
        t.doc->markPageDirty(1);
        check(t.b->hasLassoSelection(), "recognized text and other pages don't matter");
        draw(*t.a, {120, 300}, {300, 300});
        check(!t.b->hasLassoSelection(), "a stroke on its page does");

        lassoAround(*t.b, {90, 90, 260, 90}, 0);
        t.b->recolorLassoSelection(Qt::red);
        check(t.b->hasLassoSelection(), "its own changes don't");
        t.b->undo();
        check(t.b->hasLassoSelection(), "nor does undoing them");
        t.session().appendPage();
        check(t.b->hasLassoSelection(), "nor a page behind it");
        t.session().insertPage(0);
        check(!t.b->hasLassoSelection(), "but a page before it");
        return true;
    }

    // ----- What stays in memory -----

    static bool testPagesNeeded()
    {
        QTemporaryDir dir;
        auto doc = saved(dir, 30);
        {
            View a = viewOf(doc.get());
            View b = viewOf(doc.get());
            b->scrollToPage(20);
            b->preloadStrokeCaches();
            a->preloadStrokeCaches();
            check(doc->isPageLoaded(0) && doc->isPageLoaded(20), "each view has its pages");
            const int both = doc->loadedPageCount();
            check(both <= 14, QStringLiteral("and there are no others: %1").arg(both));

            doc->evictPage(20);
            doc->evictPage(0);
            check(doc->isPageLoaded(0) && doc->isPageLoaded(20), "nobody can unload those");
            doc->page(10);
            doc->evictPage(10);
            check(!doc->isPageLoaded(10), "but one nobody needs");

            // Selected in one view, unloaded by the other
            TextBoxObject* box = addTextBox(*a, 0, QStringLiteral("Box"));
            a->selectObject(box);
            a->scrollToPage(20);
            a->preloadStrokeCaches();
            check(!doc->isPageLoaded(0) && !a->hasSelectedObjects(), "unloaded, and no pointer left");
            check(doc->isPageLoaded(20) && doc->isPageLoaded(21), "both are here now");
            a->scrollToPage(5);
            a->preloadStrokeCaches();
            check(doc->isPageLoaded(20), "one leaves, the other still needs it");
            b.reset();
            a->preloadStrokeCaches();
            check(!doc->isPageLoaded(20), "until it is gone");
        }
        doc->evictPage(5);
        check(!doc->isPageLoaded(5), "without a view nothing is needed");
        return true;
    }

    static bool testTilesNeeded()
    {
        QTemporaryDir dir;
        auto doc = saved(dir, 20, true);
        View a = viewOf(doc.get());
        View b = viewOf(doc.get());
        const int size = Document::EDGELESS_TILE_SIZE;
        b->setPanOffset(QPointF(15 * size, 0));
        CanvasWidget::of(a)->grab();
        CanvasWidget::of(b)->grab();
        a->evictDistantTiles();
        check(doc->isTileLoaded({0, 0}), "the first view's tile");
        b->evictDistantTiles();
        a->evictDistantTiles();
        check(doc->isTileLoaded({0, 0}) && doc->isTileLoaded({15, 0}), "each has its tiles");
        doc->evictTile({15, 0});
        check(doc->isTileLoaded({15, 0}), "nobody can unload those");
        b->setPanOffset(QPointF(0, 0));
        CanvasWidget::of(b)->grab();
        b->evictDistantTiles();
        check(!doc->isTileLoaded({15, 0}) && doc->isTileLoaded({0, 0}), "until the view moves on");
        a.reset();
        b.reset();
        return true;
    }

    // ----- Pages -----

    static bool testUndoAfterPageMoves()
    {
        Two t(5);
        Document& doc = *t.doc;
        const QString page = doc.pageUuidAt(3);
        const auto strokesThere = [&] {
            const Page* p = doc.page(doc.pageIndexByUuid(page));
            return p ? p->activeLayer()->strokeCount() : -1;
        };
        const auto strokesAnywhere = [&] {
            int count = 0;
            for (int i = 0; i < doc.pageCount(); ++i) {
                for (const auto& layer : doc.page(i)->vectorLayers) count += layer->strokeCount();
            }
            return count;
        };
        t.a->scrollToPage(3);
        draw(*t.a, {100, 100}, {300, 100}, 3);
        check(strokesThere() == 1, "drawn on page 4");

        // Not by the session, so that they are no steps: this is what a sync does
        doc.insertPage(0);
        check(t.a->canUndo(), "a new page before it leaves the history alone");
        doc.movePage(4, 1);
        check(doc.pageIndexByUuid(page) == 1, "and it is moved");
        t.a->undo();
        check(strokesThere() == 0 && strokesAnywhere() == 0, "undone on the page it was drawn on");
        t.a->redo();
        check(strokesThere() == 1 && strokesAnywhere() == 1, "and redone");

        // Under a deletion, which is a step itself
        t.a->deletePagesWithUndo({0, 1});
        check(doc.pageIndexByUuid(page) < 0, "its page is deleted");
        t.b->undo();
        check(doc.pageIndexByUuid(page) == 1 && strokesThere() == 1, "back with the stroke");
        t.b->undo();
        check(strokesThere() == 0, "which can still be undone");
        t.b->redo();
        t.b->redo();
        check(doc.pageIndexByUuid(page) < 0, "all the way forward again");
        return true;
    }

    static bool testPagesMoved()
    {
        Two t(8);
        Document& doc = *t.doc;
        const QStringList before = doc.pageOrder();
        const auto order = [&] {
            QString is;
            for (const QString& uuid : doc.pageOrder()) is += QString::number(before.indexOf(uuid));
            return is;
        };
        check(t.session().movePages({5, 1, 2}, 7) == 4 && order() == QLatin1String("03461257"), "three together: " + order());
        const auto back = t.session().undo();
        check(order() == QLatin1String("01234567") && back && back->pageList && back->focusPage == 1, "in one step");
        const auto forth = t.session().redo();
        check(order() == QLatin1String("03461257") && forth && forth->focusPage == 4, "and again");
        t.session().undo();
        check(t.session().movePages({0, 1}, 8) == 6 && order() == QLatin1String("23456701"), "to the end");
        check(t.session().movePages({6, 7}, 0) == 0 && order() == QLatin1String("01234567"), "to the start");
        check(t.session().movePage(2, 4) && order() == QLatin1String("01342567"), "one page, by where it is then");
        t.session().undo();
        const int steps = int(t.session().m_undoStack.size());
        check(t.session().movePages({2, 3}, 3) == 2 && t.session().movePages({2, 3}, 2) == 2
              && t.session().movePages({2, 3}, 4) == 2 && int(t.session().m_undoStack.size()) == steps,
              "nothing to do is no step");
        check(t.session().movePages({}, 3) < 0 && t.session().movePages({99}, 3) < 0, "nothing to move");

        // Others come and go without being steps, as with a sync
        t.session().clearHistory();
        t.session().movePages({3, 4}, 0);
        check(order() == QLatin1String("34012567"), "two at the start");
        doc.movePage(doc.pageIndexByUuid(before[2]), 0);
        doc.removePage(doc.pageIndexByUuid(before[7]));
        doc.removePage(doc.pageIndexByUuid(before[4]));
        t.session().undo();
        check(order() == QLatin1String("230156"), "after the page they were after: " + order());
        t.session().redo();
        check(order() == QLatin1String("320156"), "and at the start again: " + order());
        t.session().undo();
        doc.removePage(doc.pageIndexByUuid(before[0]));
        t.session().clearHistory();
        t.session().movePages({doc.pageIndexByUuid(before[5])}, 0);
        doc.removePage(doc.pageIndexByUuid(before[1]));
        t.session().undo();
        check(doc.pageCount() == 4 && order().size() == 4, "the page before it is gone: none is lost");
        return true;
    }

    static bool testPagesInserted()
    {
        Two t(3);
        Document& doc = *t.doc;
        t.session().appendPage();
        check(doc.pageCount() == 4 && t.a->canUndo(), "added");
        const QString page = doc.pageUuidAt(3);
        doc.page(3)->activeLayer()->addStroke(line({100, 100}, {300, 100}));  // no step
        doc.markPageDirty(3);
        t.a->undo();
        check(doc.pageCount() == 3 && doc.pageIndexByUuid(page) < 0, "gone");
        t.a->redo();
        check(doc.pageIndexByUuid(page) == 3 && doc.page(3)->activeLayer()->strokeCount() == 1, "back, with what was on it");
        t.session().insertPage(1);
        t.session().insertPage(2);
        t.a->undo();
        t.a->undo();
        check(doc.pageCount() == 4 && doc.pageIndexByUuid(page) == 3, "two in between");
        doc.movePage(3, 0);
        t.a->redo();
        t.a->redo();
        check(doc.pageCount() == 6 && doc.pageIndexByUuid(page) == 0, "again");
        return true;
    }

    static bool testPagesAtRandom()
    {
        std::mt19937 random(20261229);
        const auto below = [&](int n) { return int(random() % quint32(n)); };
        for (int round = 0; round < 40; ++round) {
            const std::unique_ptr<Document> doc = Document::createNew(QStringLiteral("R"), Document::Mode::Paged);
            const std::shared_ptr<DocumentSession> session = DocumentSession::of(doc.get());
            for (int i = 1 + below(12); i > 0; --i) doc->addPage();
            QList<QStringList> states{doc->pageOrder()};
            const auto some = [&] {
                QList<int> pages;
                for (int i = 1 + below(4); i > 0; --i) pages.append(below(doc->pageCount()));
                return pages;
            };
            for (int step = 0; step < 40; ++step) {
                switch (below(5)) {
                case 0: session->insertPage(below(doc->pageCount() + 1)); break;
                case 1: session->duplicatePages(some()); break;
                case 2: session->deletePages(some()); break;
                default: session->movePages(some(), below(doc->pageCount() + 1)); break;
                }
                if (doc->pageOrder() != states.last()) states.append(doc->pageOrder());
            }
            int at = int(states.size()) - 1;
            for (int step = 0; step < 200; ++step) {
                const bool back = below(2) || at == int(states.size()) - 1;
                if (back ? at == 0 : at == int(states.size()) - 1) continue;
                back ? session->undo() : session->redo();
                at += back ? -1 : 1;
                if (!check(doc->pageOrder() == states[at], QStringLiteral("round %1, state %2").arg(round).arg(at))) return false;
            }
            while (session->canUndo()) session->undo();
            if (!check(doc->pageOrder() == states.first(), "all the way back")) return false;
            while (session->canRedo()) session->redo();
            if (!check(doc->pageOrder() == states.last(), "all the way forward")) return false;
        }
        return true;
    }

    static bool testManyPagesReturn()
    {
        const std::unique_ptr<Document> doc = Document::createNew(QStringLiteral("Many"), Document::Mode::Paged);
        const std::shared_ptr<DocumentSession> session = DocumentSession::of(doc.get());
        while (doc->pageCount() < 3000) doc->addPage();
        const QStringList before = doc->pageOrder();
        QList<int> some;
        for (int i = 0; i < 3000; ++i) {
            if (i % 5 < 3) some.append(i);
        }
        check(session->deletePages(some) >= 0 && doc->pageCount() == 1200, "deleted");
        const QStringList left = doc->pageOrder();
        session->undo();
        check(doc->pageOrder() == before, "all where they were");
        session->redo();
        check(doc->pageOrder() == left, "and gone again");
        // No step: a sync does that
        doc->movePage(600, 0);
        session->undo();
        QStringList moved = before;
        const int first = int(moved.indexOf(left[600]));
        check(doc->pageCount() == 3000 && doc->pageOrder().indexOf(before[first + 1 < 3000 ? first + 1 : first]) >= 0
              && QSet<QString>(doc->pageOrder().cbegin(), doc->pageOrder().cend()).size() == 3000, "none is lost or there twice");
        int after = 0;
        const QStringList now = doc->pageOrder();
        for (int i = 1; i < 3000; ++i) after += now.indexOf(before[i]) == now.indexOf(before[i - 1]) + 1;
        check(after >= 2996, QStringLiteral("%1 are behind the page they were behind").arg(after));
        return true;
    }

    static bool testPagesDuplicated()
    {
        QTemporaryDir dir;
        const std::unique_ptr<Document> doc = saved(dir, 4);
        const std::shared_ptr<DocumentSession> session = DocumentSession::of(doc.get());
        MarkdownNote note;
        note.id = QStringLiteral("0b7c8f7e-7f53-4c55-9d5c-2f2a3f1c0001");
        note.title = QStringLiteral("Mine");
        note.content = QStringLiteral("Text");
        check(doc->saveNote(note), "a note");
        auto link = std::make_unique<LinkObject>();
        link->linkSlots[0].type = LinkSlot::Type::Markdown;
        link->linkSlots[0].markdownNoteId = note.id;
        link->linkSlots[1].type = LinkSlot::Type::Position;
        link->linkSlots[1].targetPageUuid = doc->pageUuidAt(3);
        link->linkSlots[2].type = LinkSlot::Type::Position;
        link->linkSlots[2].targetPageUuid = doc->pageUuidAt(1);
        doc->page(1)->addObject(std::move(link));
        doc->markPageDirty(1);
        doc->setBookmark(1);

        check(session->duplicatePages({0, 1}) == 2 && doc->pageCount() == 6, "two copies behind the two");
        const auto linkOn = [&](int page) {
            const Page* p = doc->page(page);
            return p->objects.empty() ? nullptr : dynamic_cast<const LinkObject*>(p->objects.front().get());
        };
        const LinkObject* copy = linkOn(3);
        const LinkObject* original = linkOn(1);
        if (!check(copy && original && copy->id != original->id, "the link too")) return false;
        const QString id = copy->linkSlots[0].markdownNoteId;
        check(original->linkSlots[0].markdownNoteId == note.id && id != note.id && !id.isEmpty(), "a note of its own");
        check(MarkdownNote::loadFromFile(doc->notesPath() + QLatin1Char('/') + id + QStringLiteral(".md")).content == note.content,
              "with the same text");
        check(copy->linkSlots[1].targetPageUuid == doc->pageUuidAt(5), "leads to the same page");
        check(copy->linkSlots[2].targetPageUuid == doc->pageUuidAt(3), "or to the copy of it");
        check(doc->hasBookmark(1) && !doc->hasBookmark(3), "the bookmark stays with the original");
        check(doc->page(3)->activeLayer()->strokeCount() == 1, "and what was written");
        session->undo();
        check(doc->pageCount() == 4, "undone in one step");
        session->redo();
        check(doc->pageCount() == 6 && linkOn(3) && linkOn(3)->linkSlots[0].markdownNoteId == id, "and back");
        return true;
    }

    static bool testUndoAfterLayerMoves()
    {
        for (const bool edgeless : {false, true}) {
            const char* where = edgeless ? "canvas" : "pages";
            const std::unique_ptr<Document> doc =
                Document::createNew(QStringLiteral("L"), edgeless ? Document::Mode::Edgeless : Document::Mode::Paged);
            Page* page = edgeless ? doc->getOrCreateTile(0, 0) : doc->page(0);
            for (const char* name : {"B", "C"}) {
                edgeless ? void(doc->addEdgelessLayer(QLatin1String(name))) : void(page->addLayer(QLatin1String(name)));
            }
            CanvasWidget viewWidget;
            DocumentViewport& view = viewWidget.viewport();
            view.setDocument(doc.get());
            const QString c = page->layer(2)->id;
            const auto stroke = [&](const QString& id) {
                VectorStroke s;
                s.id = id;
                s.points = {{QPointF(10, 10), 1.0}, {QPointF(50, 50), 1.0}};
                s.updateBoundingBox();
                return s;
            };
            const auto erased = [&](const VectorStroke& s) {
                page->layer(2)->removeStroke(s.id);
                UndoAction action;
                action.type = UndoAction::RemoveStroke;
                action.layerIndex = 2;
                UndoAction::StrokeSegment segment;
                segment.pageIndex = edgeless ? -1 : 0;
                segment.stroke = s;
                action.segments.append(segment);
                DocumentSession::of(doc.get())->push(action);
            };
            const auto remove = [&](int i) { edgeless ? doc->removeEdgelessLayer(i) : page->removeLayer(i); };
            const auto layerOf = [&](const QString& id) {
                QStringList found;
                for (int i = 0; i < page->layerCount(); ++i) {
                    for (const VectorStroke& s : page->layer(i)->strokes()) if (s.id == id) found << page->layer(i)->id;
                }
                return found;
            };
            page->layer(1)->addStroke(stroke(QStringLiteral("keeps the tile")));
            page->layer(2)->addStroke(stroke(QStringLiteral("s")));
            erased(stroke(QStringLiteral("s")));
            remove(0);
            view.undo();
            check(page->layerCount() == 2 && layerOf(QStringLiteral("s")) == QStringList{c},
                  QStringLiteral("%1: back on its layer, which is another number now").arg(QLatin1String(where)));
            view.redo();
            check(layerOf(QStringLiteral("s")).isEmpty(), QStringLiteral("%1: and gone again").arg(QLatin1String(where)));
            remove(1);
            view.undo();
            check(page->layerCount() == 1 && layerOf(QStringLiteral("s")) == QStringList{page->layer(0)->id},
                  QStringLiteral("%1: its layer is gone: on the one that is left").arg(QLatin1String(where)));
        }
        return true;
    }

    /// For the merge: another device may still have the strokes.
    static bool testDeletedStayNoted()
    {
        const auto line = [](const QString& id) {
            VectorStroke s;
            s.id = id;
            s.points = {{QPointF(10, 10), 1.0}, {QPointF(50, 50), 1.0}};
            s.updateBoundingBox();
            return s;
        };
        const auto notes = [](const QString& file) {
            QFile f(file);
            return f.open(QIODevice::ReadOnly) && f.readAll().contains("\"deleted\"");
        };
        QTemporaryDir dir;
        {
            const QString path = dir.filePath(QStringLiteral("canvas.snb"));
            const auto doc = Document::createNew(QStringLiteral("C"), Document::Mode::Edgeless);
            doc->getOrCreateTile(0, 0)->activeLayer()->addStroke(line(QStringLiteral("first")));
            doc->markTileDirty({0, 0});
            check(doc->saveBundle(path) && !notes(path + QStringLiteral("/tiles/0,0.json")), "nothing gone yet");
            doc->getTile(0, 0)->activeLayer()->removeStroke(QStringLiteral("first"));
            doc->removeTileIfEmpty(0, 0);
            check(doc->saveBundle(path), "the tile is empty");
            doc->getOrCreateTile(0, 0)->activeLayer()->addStroke(line(QStringLiteral("second")));
            doc->markTileDirty({0, 0});
            check(doc->saveBundle(path) && notes(path + QStringLiteral("/tiles/0,0.json")),
                  "drawn on again: the first stroke is noted");
        }
        {
            const QString path = dir.filePath(QStringLiteral("pages.snb"));
            const auto doc = Document::createNew(QStringLiteral("P"));
            doc->addPage();
            doc->page(1)->activeLayer()->addStroke(line(QStringLiteral("first")));
            doc->page(1)->activeLayer()->addStroke(line(QStringLiteral("second")));
            const QString file = path + QStringLiteral("/pages/") + doc->pageUuidAt(1) + QStringLiteral(".json");
            doc->markPageDirty(1);
            check(doc->saveBundle(path) && !notes(file), "nothing gone yet");
            CanvasWidget viewWidget;
            DocumentViewport& view = viewWidget.viewport();
            view.setDocument(doc.get());
            doc->page(1)->activeLayer()->removeStroke(QStringLiteral("first"));
            doc->markPageDirty(1);
            view.deletePagesWithUndo({1});
            check(doc->saveBundle(path), "the page is gone");
            view.undo();
            check(doc->saveBundle(path) && notes(file), "back by undo: the first stroke is noted");
        }
        return true;
    }

    static bool testDeletedPagesReturn()
    {
        Two t(6);
        Document& doc = *t.doc;
        const auto order = [&] {
            QStringList list;
            for (int i = 0; i < doc.pageCount(); ++i) list << doc.pageUuidAt(i);
            return list;
        };
        const QStringList before = order();
        check(!t.a->deletePagesWithUndo({0, 1, 2, 3, 4, 5}), "one page has to stay");
        check(t.a->deletePagesWithUndo({4, 0, 3, 3, 99}), "three pages deleted");
        check(doc.pageCount() == 3, "in one step");
        t.a->undo();
        check(order() == before, "undo brings back the order");
        t.a->redo();
        // Now a page comes in before them, not as a step
        doc.insertPage(1);
        const QString added = doc.pageUuidAt(1);
        t.a->undo();
        QStringList expected = before;
        expected.insert(expected.indexOf(before.at(1)) + 1, added);
        check(order() == expected, "they follow the page they followed");
        return true;
    }

    static bool testPageListInBoth()
    {
        Two t(6);
        t.b->scrollToPage(5);
        check(t.b->currentPageIndex() == 5, "the second view is at the end");
        QSignalSpy moved(t.b.get(), &DocumentViewport::currentPageChanged);
        QVector<int> firstPages;
        QObject::connect(&t.session(), &DocumentSession::changed, [&](const DocumentChange& change) {
            if (change.kind == DocumentChange::Kind::PageList) firstPages << change.firstPage;
        });
        const qreal height = t.b->totalContentSize().height();
        t.a->deletePagesWithUndo({2, 3, 4, 5});
        check(firstPages == QVector<int>{2}, "four pages, one report");
        check(t.b->currentPageIndex() == 1 && moved.count() == 1, "it is on a page that exists");
        check(t.b->totalContentSize().height() < height / 2, "and knows how long the document is");
        CanvasWidget::of(t.b)->grab();
        t.a->undo();
        check(firstPages.size() == 2 && qAbs(t.b->totalContentSize().height() - height) < 1,
              "undo in the first view reaches it too");
        t.doc->setPageSize(0, QSizeF(500, 2000));
        check(t.b->totalContentSize().height() > height, "and a page that grows");
        return true;
    }

    static bool testPlaceStays()
    {
        using Flow = PageLayout::Flow;
        using Across = PageLayout::Across;
        for (const PageLayout layout : {PageLayout::column(), PageLayout::twoColumns(), PageLayout{Flow::Sideways},
                                        PageLayout{Flow::Single}, PageLayout{Flow::Down, Across::Two, true}}) {
            for (const bool rightToLeft : {false, true}) {
                Two t(12);
                Document& doc = *t.doc;
                doc.setPageSize(2, QSizeF(700, 900));
                t.a->setPageLayout(layout);
                t.a->setRightToLeft(rightToLeft);
                t.a->scrollToPage(6);
                const QString page = doc.pageUuidAt(6);
                const QString name = QStringLiteral("%1 %2: ").arg(layout.toString()).arg(rightToLeft);
                const auto place = [&] { return t.a->pageToViewport(doc.pageIndexByUuid(page), {0, 0}); };
                const QPointF before = place();
                const auto stays = [&](const char* after) {
                    const QPointF now = place();
                    check(doc.pageUuidAt(t.a->currentPageIndex()) == page || layout.across == Across::Two,
                          name + QStringLiteral("the same page: ") + QLatin1String(after));
                    // Two beside each other: it may be on the other side now
                    const bool down = layout.flow == Flow::Down;
                    check(qAbs(now.y() - before.y()) < 1 && (down || qAbs(now.x() - before.x()) < 1),
                          name + QStringLiteral("in the same place: %1 (%2,%3 -> %4,%5)").arg(QLatin1String(after))
                              .arg(before.x()).arg(before.y()).arg(now.x()).arg(now.y()));
                };
                t.session().insertPage(0);
                stays("a page before it");
                t.session().deletePages({1, 2, 3});
                stays("three pages gone");
                t.session().movePages({0, 1}, doc.pageCount());
                stays("two moved behind it");
                t.session().movePages({doc.pageIndexByUuid(page)}, 0);
                t.session().undo();
                stays("moved itself, and back");
                t.session().appendPage();
                stays("a page behind it");
                while (t.session().canUndo()) t.session().undo();
                stays("all undone");
            }
        }
        return true;
    }

    // ----- Reports -----

    static bool testReports()
    {
        using Kind = DocumentChange::Kind;
        using Origin = DocumentChange::Origin;
        Two t;
        QVector<DocumentChange> seen;
        QObject::connect(&t.session(), &DocumentSession::changed,
                         [&](const DocumentChange& change) { seen << change; });
        const auto only = [&](Kind kind, Origin origin, const DocumentViewport* view, int page) {
            bool good = !seen.isEmpty();
            for (const DocumentChange& c : std::as_const(seen)) {
                good &= c.kind == kind && c.origin == origin && c.view == view
                    && (kind != Kind::Content || c.page == page);
            }
            seen.clear();
            return good;
        };
        draw(*t.b, {100, 100}, {300, 100});
        check(only(Kind::Content, Origin::View, t.b.get(), 0), "drawing");
        t.a->undo();
        check(only(Kind::Content, Origin::Undo, t.a.get(), 0), "undo");
        t.doc->setBookmark(2, QStringLiteral("Here"));
        check(only(Kind::Content, Origin::View, t.a.get(), 2), "a bookmark");
        t.doc->markModified();
        check(only(Kind::Settings, Origin::View, t.a.get(), -1), "a setting");
        t.doc->addPage();
        check(only(Kind::PageList, Origin::View, t.a.get(), -1), "a page, without anybody's help");
        t.doc->clearModified();
        {
            const DocumentSession::ChangeFrom from(t.session(), Origin::Sync);
            t.doc->markPageDirty(1);
            check(only(Kind::Content, Origin::Sync, nullptr, 1), "from another device");
        }
        check(t.doc->modified, "and the document counts as changed");
        t.doc->markPageDirty(1);
        check(only(Kind::Content, Origin::View, t.a.get(), 1), "and then as before");

        Two canvas(0, Document::Mode::Edgeless);
        QObject::connect(&canvas.session(), &DocumentSession::changed,
                         [&](const DocumentChange& change) { seen << change; });
        draw(*canvas.a, {100, 100}, {300, 100});
        check(!seen.isEmpty() && seen.last().kind == Kind::Content
                  && seen.last().tile == Document::TileCoord(0, 0), "a tile");
        seen.clear();
        canvas.a->undo();
        check(!seen.isEmpty() && canvas.doc->tileCount() == 0, "one that is empty again");
        seen.clear();
        canvas.doc->addEdgelessLayer(QStringLiteral("Second"));
        check(!seen.isEmpty(), "a layer of the canvas");
        return true;
    }

    static bool testOcrDirty()
    {
        Two t(4);
        t.a->scrollToPage(2);
        draw(*t.a, {100, 100}, {300, 100}, 2);
        t.doc->movePage(2, 0);
        check(t.session().takeOcrDirtyPages() == std::set<int>{0}, "where the page is now");
        check(t.session().takeOcrDirtyPages().empty(), "once");
        t.b->undo();
        check(t.session().takeOcrDirtyPages() == std::set<int>{0}, "undo changes the text too");
        return true;
    }

    // ----- The paper of all pages -----

    static bool testPaperPages()
    {
        QTemporaryDir dir;
        constexpr int kPages = 130;
        auto doc = saved(dir, kPages);
        {
            View view = viewOf(doc.get());
            int most = 0;
            int told = 0;
            view->session()->setPaperOfAllPages(
                {Page::BackgroundType::Grid, QColor(250, 240, 200), QColor(10, 20, 30), 40, 50},
                [&](int done, int total) {
                    told += done <= total && total == kPages;
                    most = std::max(most, doc->loadedPageCount());
                });
            check(told == 2 && most <= 6, "it tells how far it is, with few pages in memory");
            check(doc->loadedPageCount() <= 6,
                  QStringLiteral("%1 pages in memory afterwards").arg(doc->loadedPageCount()));
            check(doc->modified, "the document counts as changed");
        }
        const QString path = doc->bundlePath();
        check(doc->saveBundle(path), "saved");
        doc = Document::loadBundle(path);
        int right = 0;
        for (int i = 0; i < kPages; ++i) {
            const Page* p = doc->page(i);
            right += p->backgroundType == Page::BackgroundType::Grid
                && p->backgroundColor == QColor(250, 240, 200) && p->gridColor == QColor(10, 20, 30)
                && p->gridSpacing == 40 && p->lineSpacing == 50
                && p->activeLayer()->strokeCount() == 1;
        }
        check(right == kPages, QStringLiteral("%1 pages have it after opening it again").arg(right));
        check(doc->defaultBackgroundType == Page::BackgroundType::Grid, "and new ones will");
        return true;
    }

    static bool testPaperTiles()
    {
        QTemporaryDir dir;
        auto doc = saved(dir, 70, true);
        View view = viewOf(doc.get());
        CanvasWidget::of(view)->grab();
        const int before = doc->tileCount();
        view->session()->setPaperOfAllPages({Page::BackgroundType::Lines, Qt::white, Qt::blue, 32, 24});
        check(doc->tileCount() == before, "the same tiles in memory as before");
        view.reset();
        const QString path = doc->bundlePath();
        check(doc->saveBundle(path), "saved");
        doc = Document::loadBundle(path);
        int right = 0;
        for (const Document::TileCoord& coord : doc->allKnownTileCoords()) {
            right += doc->getTile(coord.first, coord.second)->backgroundType == Page::BackgroundType::Lines;
        }
        check(right == 70, QStringLiteral("%1 tiles have it").arg(right));
        return true;
    }

    static bool testPaperInParts()
    {
        QTemporaryDir dir;
        const auto doc = saved(dir, 130);
        const std::shared_ptr<DocumentSession> session = DocumentSession::of(doc.get());
        DocumentSession::PaperChange change;
        change.paper = {Page::BackgroundType::Grid, Qt::white, Qt::blue, 40, 50};
        int parts = 0;
        while (session->changePaper(change)) {
            switch (++parts) {
            case 1: doc->removePage(129); break;
            case 2: for (int i = 0; i < 100; ++i) doc->removePage(doc->pageCount() - 1); break;
            default: break;
            }
            if (!check(parts < 20, "it ends")) return false;
        }
        check(parts >= 1 && doc->pageCount() == 29, "in several parts");
        for (int i = 0; i < doc->pageCount(); ++i) {
            check(doc->page(i)->backgroundType == Page::BackgroundType::Grid, "all that are left have it");
        }
        doc->addPage();
        check(doc->page(doc->pageCount() - 1)->backgroundType == Page::BackgroundType::Grid, "and new ones");
        return true;
    }

    // ----- The app -----

    static bool testManager()
    {
        DocumentManager manager;
        Document* doc = manager.createDocument();
        Document* other = manager.createDocument();
        QVector<Document*> told;
        QObject::connect(&manager, &DocumentManager::documentModified,
                         [&](Document* d) { told << d; });
        doc->clearModified();
        doc->markPageDirty(0);
        check(told == QVector<Document*>{doc} && manager.hasUnsavedChanges(doc), "a marked page is enough");
        other->addPage();
        check(told.last() == other, "or a new one");
        manager.closeDocument(other);
        manager.closeDocument(doc);
        check(manager.documentCount() == 0, "closed");
        return true;
    }

    static bool testAppLayers()
    {
        struct ByHand {  // then the tab tells what isn't saved
            ByHand() { AutoSave::setOn(false); }
            ~ByHand() { AutoSave::setOn(true); }
        } const byHand;
        QTemporaryDir dir;
        QString path;
        {
            auto doc = saved(dir, 3);
            path = doc->bundlePath();
        }
        {
            MainWindow window;
            window.openFileInNewTab(path);
            auto* view = window.findChild<DocumentViewport*>();
            auto* panel = window.findChild<LayerPanel*>();
            Document* doc = view ? view->document() : nullptr;
            if (!check(doc && panel && panel->currentPage() == doc->page(0), "the notebook is open")) {
                return false;
            }
            auto* tabs = window.findChild<TabManager*>();
            check(tabs && !tabs->isTabModified(0), "nothing changed yet");
            // As the panel does it
            doc->page(0)->addLayer(QStringLiteral("Second"));
            emit panel->layerAdded(1);
            check(doc->isPageDirty(0), "a new layer changes its page");
            check(tabs && tabs->isTabModified(0), "and the tab says so");
            check(doc->saveBundle(path), "saved");
            tabs->markTabModified(0, false);

            window.applyBackgroundSettings(Page::BackgroundType::Grid, Qt::white, Qt::red, 32, 32);
            check(tabs->isTabModified(0), "another paper too");
            check(doc->saveBundle(path), "saved");

            // The panel's page goes away
            view->deletePagesWithUndo({0});
            view->undo();
            check(panel->currentPage() == doc->page(view->currentPageIndex()), "the panel has the new one");
            check(doc->saveBundle(path), "saved");
        }
        QCoreApplication::processEvents();
        auto doc = Document::loadBundle(path);
        check(doc && doc->page(0)->layerCount() == 2
                  && doc->page(2)->backgroundType == Page::BackgroundType::Grid,
              "both are there after opening it again");
        return true;
    }

    /// Reads "word" wherever there is ink.
    struct FakeOcr final : OcrEngine {
        QVector<VectorStroke> strokes;
        QString engineId() const override { return QStringLiteral("fake"); }
        bool isAvailable() const override { return true; }
        QStringList availableLanguages() const override { return {}; }
        void setLanguage(const QString&) override {}
        QString language() const override { return {}; }
        void addStrokes(const QVector<VectorStroke>& more) override { strokes += more; }
        void removeStrokes(const QVector<QString>&) override {}
        void clearStrokes() override { strokes.clear(); }
        QVector<Result> analyze() override
        {
            if (strokes.isEmpty()) return {};
            Result result;
            result.text = QStringLiteral("word");
            result.boundingRect = strokes.first().boundingBox;
            result.sourceStrokeIds = {strokes.first().id};
            return {result};
        }
    };

    static bool testAppReadsAll()
    {
        for (const bool edgeless : {false, true}) {
            QTemporaryDir dir;
            constexpr int kPages = 60;
            QString path;
            {
                auto doc = saved(dir, kPages, edgeless);
                path = doc->bundlePath();
            }
            MainWindow window;
            QMetaObject::invokeMethod(window.m_ocr->m_worker, [&] {
                window.m_ocr->m_worker->setEngine(std::make_unique<FakeOcr>());
            }, Qt::BlockingQueuedConnection);
            window.openFileInNewTab(path);
            auto* view = window.findChild<DocumentViewport*>();
            Document* doc = view ? view->document() : nullptr;
            if (!check(doc, "the notebook is open")) return false;
            const auto inMemory = [&] { return edgeless ? doc->tileCount() : doc->loadedPageCount(); };
            const auto run = [&] {
                int most = 0;
                QElapsedTimer limit;
                limit.start();
                while (window.m_ocr->m_run.waiting && !limit.hasExpired(20000)) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                    most = std::max(most, inMemory());
                }
                QCoreApplication::processEvents();
                return most;
            };
            window.ocr()->readAll();
            window.ocr()->readAll();  // again: only this one counts
            const int most = run();
            check(!window.m_ocr->m_run.waiting && window.m_ocr->m_run.withText == kPages
                      && window.m_ocr->m_run.read == kPages,
                  QStringLiteral("%1 pages have text").arg(window.m_ocr->m_run.withText));
            check(most <= 16, QStringLiteral("at most %1 pages in memory").arg(most));
            check(!doc->modified, "reading is no change");
            int found = 0;
            for (int i = 0; i < kPages; ++i) {
                const Page* page = edgeless ? doc->getTile(i, 0) : doc->page(i);
                found += page && page->ocrTextBlocks.size() == 1
                    && page->ocrTextBlocks.first().text == QLatin1String("word");
            }
            check(found == kPages, QStringLiteral("%1 pages keep their text").arg(found));

            // Closed in the middle
            window.ocr()->readAll();
            view->setDocument(nullptr);
            window.m_documentManager->closeDocument(doc);
            QElapsedTimer limit;
            limit.start();
            while (window.m_ocr->m_run.waiting && !limit.hasExpired(20000)) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            }
            check(!window.m_ocr->m_run.waiting, "closing the notebook ends it");
        }
        return true;
    }
};
