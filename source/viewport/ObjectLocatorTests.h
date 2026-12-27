#pragma once

// ============================================================================
// ObjectLocatorTests - the object-id -> container index (R1 Task 6.0)
// ============================================================================
// Run with: speedynote --test-object-locator
//
// The locator must give the same answer as walking the loaded containers,
// stay right when objects move or pages shift, and not walk again for an
// object it already found - in particular not once per frame for a selection.
// ============================================================================

#include "CanvasWidget.h"
#include "ObjectLocator.h"
#include "../core/Document.h"
#include "../core/DocumentViewport.h"
#include "../core/Page.h"
#include "../objects/ImageObject.h"

#include <QDebug>

#include <functional>
#include <memory>

class ObjectLocatorTests {
public:
    static bool runAllTests()
    {
        struct Test { const char* name; std::function<bool()> fn; };
        const Test tests[] = {
            {"paged: found, remembered, follows moves and page shifts", testPaged},
            {"edgeless: found, remembered, follows a tile change", testEdgeless},
            {"the pointer overload only matches that object", testPointerIdentity},
            {"frames with a selection do not walk the containers", testNoWalkPerFrame},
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

    static InsertedObject* addImage(Page* page, QPointF pos, const QString& id = QString())
    {
        auto image = std::make_unique<ImageObject>();
        if (!id.isEmpty()) {
            image->id = id;
        }
        image->position = pos;
        image->size = QSizeF(80, 60);
        InsertedObject* raw = image.get();
        page->addObject(std::move(image));
        return raw;
    }

    static bool testPaged()
    {
        auto doc = Document::createNew(QStringLiteral("LocatorPaged"));
        while (doc->pageCount() < 4) {
            doc->addPage();
        }
        InsertedObject* obj = addImage(doc->page(2), QPointF(100, 100));
        const QString id = obj->id;

        ObjectLocator locator;
        locator.setDocument(doc.get());
        ObjectLocator::Location where = locator.locate(id);
        check(where && where.pageIndex == 2 && where.object == obj
                  && where.container == doc->page(2),
              "found on page 2");
        const int walks = locator.walkCount();
        for (int i = 0; i < 10; ++i) {
            where = locator.locate(id);
        }
        check(where.pageIndex == 2 && locator.walkCount() == walks, "remembered: no more walks");

        // Moved to page 3: the remembered page no longer holds it
        doc->page(3)->addObject(doc->page(2)->extractObject(id));
        where = locator.locate(id);
        check(where && where.pageIndex == 3 && where.object == obj, "follows a move to page 3");

        // A page inserted before it shifts its index
        doc->insertPage(0);
        where = locator.locate(id);
        check(where && where.pageIndex == 4 && where.container == doc->page(4),
              QStringLiteral("follows the page shift (page %1)").arg(where.pageIndex));

        doc->page(4)->removeObject(id);
        check(!locator.locate(id), "a removed object is not found");
        check(!locator.locate(QStringLiteral("no-such-id")), "an unknown id is not found");
        return true;
    }

    static bool testEdgeless()
    {
        auto doc = Document::createNew(QStringLiteral("LocatorEdgeless"), Document::Mode::Edgeless);
        Page* tile = doc->getOrCreateTile(2, -3);
        InsertedObject* obj = addImage(tile, QPointF(10, 10));
        const QString id = obj->id;

        ObjectLocator locator;
        locator.setDocument(doc.get());
        ObjectLocator::Location where = locator.locate(id);
        check(where && where.tile == Document::TileCoord(2, -3) && where.pageIndex == -1
                  && where.object == obj,
              "found in tile (2, -3)");
        const int walks = locator.walkCount();
        where = locator.locate(id);
        check(locator.walkCount() == walks, "remembered: no second walk");

        Page* other = doc->getOrCreateTile(-1, 4);
        other->addObject(tile->extractObject(id));
        where = locator.locate(id);
        check(where && where.tile == Document::TileCoord(-1, 4) && where.container == other,
              "follows a tile change");

        locator.setDocument(nullptr);
        check(!locator.locate(id), "no document, no answer");
        return true;
    }

    static bool testPointerIdentity()
    {
        auto doc = Document::createNew(QStringLiteral("LocatorIdentity"));
        doc->addPage();
        InsertedObject* obj = addImage(doc->page(1), QPointF(50, 50));
        ImageObject stranger;  // Same id, not in the document
        stranger.id = obj->id;

        ObjectLocator locator;
        locator.setDocument(doc.get());
        check(locator.locate(obj).pageIndex == 1, "the object itself is found");
        check(!locator.locate(&stranger), "another object with its id is not");
        return true;
    }

    static bool testNoWalkPerFrame()
    {
        auto doc = Document::createNew(QStringLiteral("LocatorFrames"));
        while (doc->pageCount() < 3) {
            doc->addPage();
        }
        InsertedObject* obj = addImage(doc->page(0), QPointF(200, 150));

        CanvasWidget viewWidget;
        DocumentViewport& view = viewWidget.viewport();
        CanvasWidget::of(view).resize(800, 600);
        view.setDocument(doc.get());
        view.setCurrentTool(ToolType::ObjectSelect);
        view.selectObject(obj, false);
        CanvasWidget::of(view).grab();
        const int walks = view.m_objectLocator.walkCount();
        for (int i = 0; i < 5; ++i) {
            CanvasWidget::of(view).grab();
        }
        check(view.m_objectLocator.walkCount() == walks,
              QStringLiteral("5 frames walked %1 times")
                  .arg(view.m_objectLocator.walkCount() - walks));
        view.setDocument(nullptr);
        return true;
    }
};
