// ============================================================================
// LinkController - Implementation
// ============================================================================
// R1 Task 6.3. Moved out of DocumentViewport (link object creation, the link
// bar, slot activation/adding/clearing, markdown notes for slots, position link
// pairing and following, PDF link hit-testing and activation) unchanged, with
// the viewport reached through ViewportServices and ObjectHost, and the object
// selection through ObjectSelectController.
// ============================================================================

#include "LinkController.h"

#include "../../core/NewId.h"
#include "ObjectGeometry.h"
#include "ObjectSelectController.h"
#include "../InputRouter.h"
#include "../ObjectLocator.h"
#include "../UndoSink.h"
#include "../ViewportCamera.h"
#include "../../core/Document.h"
#include "../../core/MarkdownNote.h"
#include "../../core/Page.h"
#include "../../objects/LinkObject.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QPointer>
#include <QUrl>

LinkController::LinkController(ViewportServices& services, ObjectHost& host,
                               ObjectSelectController& objects)
    : m_services(services)
    , m_host(host)
    , m_objects(objects)
{
}

LinkController::~LinkController()
{
    // The link bar is the host's and outlives this controller; nothing the user
    // does with it may reach it any more.
    if (m_linkObjectBar) {
        m_linkObjectBar->onSlotActivated = [](int) {};
        m_linkObjectBar->onSlotCleared = [](int) {};
        m_linkObjectBar->onPairingCancelled = [] {};
        m_linkObjectBar->onLinkColor = [](const QColor&) {};
        m_linkObjectBar->onRegionColor = [](const QColor&) {};
        m_linkObjectBar->onRegionStyle = [](int) {};
        m_linkObjectBar->onDescription = [](const QString&) {};
        m_linkObjectBar->onAdjust = [](bool) {};
    }
}

void LinkController::objectGoingAway(const QString& objectId)
{
    // The object is being destroyed, so a pending description edit has nowhere
    // to land.
    closeLinkObjectBarPopups(false);

    // A half-made position link whose origin is being deleted has no other end
    // left to write, so drop it rather than let it strand.
    if (m_positionPairing.active
        && m_positionPairing.originObjectId == objectId) {
        cancelPositionLinkPairing();
    }
}

void LinkController::setDarkMode(bool dark)
{
    m_isDarkMode = dark;
    if (m_linkObjectBar)
        m_linkObjectBar->setDarkMode(dark);
    updateLinkObjectBarGeometry();
}

void LinkController::releaseCaches()
{
    m_linkCache.clear();
    m_linkCache.squeeze();
}

// ============================================================================
// Link objects and the link bar
// ============================================================================

void LinkController::createLinkObjectAtPosition(int pageIndex, const QPointF& pagePos, const QPointF& viewportPos)
{
    // Phase C.4.5: Create empty LinkObject at specified position
    if (!document()) return;
    
    auto linkObj = std::make_unique<LinkObject>();
    linkObj->position = pagePos;
    linkObj->description = QString();  // Empty for manual creation
    
    // Store raw pointer BEFORE std::move
    LinkObject* rawPtr = linkObj.get();
    
    // Track tile coord for undo (edgeless mode)
    Document::TileCoord insertedTileCoord = {0, 0};
    
    if (document()->isEdgeless()) {
        // Edgeless mode: pagePos is already tile-local from ObjectSelectController::press
        // BUG FIX: Use viewportPos from the input event to determine tile coordinate.
        // Previously used QCursor::pos() which gives wrong results for tablet/stylus input
        // (cursor position can differ from tablet event position, causing objects to be
        // placed on the wrong tile - typically 1 tile to the right on leftmost tiles).
        QPointF docPos = camera().viewportToDocument(viewportPos);
        auto coord = document()->tileCoordForPoint(docPos);
        
        Page* targetTile = document()->getOrCreateTile(coord.first, coord.second);
        if (!targetTile) {
            qWarning() << "createLinkObjectAtPosition: Failed to get/create tile";
            return;
        }
        
        // Default affinity based on active layer
        int activeLayer = m_services.edgelessActiveLayer();
        int defaultAffinity = activeLayer - 1;
        linkObj->setLayerAffinity(defaultAffinity);
        
        // Set zOrder so new object appears on top of existing objects with same affinity
        linkObj->zOrder = m_objects.getNextZOrderForAffinity(targetTile, defaultAffinity);
        
        targetTile->addObject(std::move(linkObj));
        document()->markTileDirty(coord);
        insertedTileCoord = coord;
    } else {
        // Paged mode
        Page* page = document()->page(pageIndex);
        if (!page) {
            qWarning() << "createLinkObjectAtPosition: No page at index" << pageIndex;
            return;
        }
        
        // Default affinity based on active layer
        int activeLayer = page->activeLayerIndex;
        int defaultAffinity = activeLayer - 1;
        linkObj->setLayerAffinity(defaultAffinity);
        
        // Set zOrder so new object appears on top of existing objects with same affinity
        linkObj->zOrder = m_objects.getNextZOrderForAffinity(page, defaultAffinity);
        
        // A click near the right/bottom edge would otherwise leave part of the
        // 24pt icon hanging off the page
        linkObj->position = m_objects.clampObjectPositionToPage(pageIndex, linkObj->position, linkObj->size);
        
        page->addObject(std::move(linkObj));
        document()->markPageDirty(pageIndex);
    }
    
    // Push undo action
    m_host.pushObjectInsertUndo(rawPtr, pageIndex, insertedTileCoord);
    
    // Select the new object
    m_objects.deselectAllObjects();
    m_objects.selectObject(rawPtr, false);
    
    m_services.notify(ViewportEvent::DocumentModified);
    // SB2: a brand-new LinkObject adds a scroll-bar marker. Refresh the outline
    // cache for the owning container and notify listeners (scroll bar + notes).
    markLinkContainerDirty(rawPtr);
    m_services.notify(ViewportEvent::LinkObjectListMayHaveChanged);
    m_services.requestRepaint();
    
#ifdef SPEEDYNOTE_DEBUG
    if (document() && document()->isEdgeless()) {
        QPointF docPos = camera().viewportToDocument(viewportPos);
        auto coord = document()->tileCoordForPoint(docPos);
        QPointF tileOrigin(coord.first * Document::EDGELESS_TILE_SIZE,
                           coord.second * Document::EDGELESS_TILE_SIZE);
        qDebug() << "createLinkObjectAtPosition (edgeless): "
                 << "pagePos (stored as position) =" << pagePos
                 << "tile =" << coord.first << "," << coord.second
                 << "docPos from viewportPos =" << docPos
                 << "tileOrigin =" << tileOrigin;
    } else {
    qDebug() << "createLinkObjectAtPosition: Created LinkObject at" << pagePos;
    }
#endif
}

LinkObject* LinkController::insertLink(std::unique_ptr<LinkObject> link, const QPointF& docPoint,
                                       const QVector<UndoAction::ChangedNote>& notes)
{
    Document* const notebook = document();
    if (!notebook || notebook->isReadOnly()) {
        return nullptr;
    }
    LinkObject* const raw = link.get();
    const QPointF corner = docPoint - QPointF(raw->size.width(), raw->size.height()) / 2.0;
    UndoAction action;
    action.type = UndoAction::ObjectInsert;
    Page* page = nullptr;
    if (notebook->isEdgeless()) {
        const Document::TileCoord tile = notebook->tileCoordForPoint(corner);
        page = notebook->getOrCreateTile(tile.first, tile.second);
        raw->position = corner - QPointF(tile.first, tile.second) * Document::EDGELESS_TILE_SIZE;
        raw->setLayerAffinity(m_services.edgelessActiveLayer() - 1);
        action.objectTileCoord = tile;
    } else {
        const int index = camera().pageAtPoint(docPoint);
        page = index >= 0 ? notebook->page(index) : nullptr;
        if (page) {
            raw->position = m_objects.clampObjectPositionToPage(index, corner - camera().pagePosition(index), raw->size);
            raw->setLayerAffinity(page->activeLayerIndex - 1);
        }
        action.objectPageIndex = index;
    }
    if (!page) {
        return nullptr;
    }
    raw->zOrder = m_objects.getNextZOrderForAffinity(page, raw->getLayerAffinity());
    action.objectData = raw->toJson();
    action.objectId = raw->id;
    action.notes = notes;
    page->addObject(std::move(link));
    markLinkContainerDirty(action.objectPageIndex, action.objectTileCoord);
    m_services.undoSink().push(action);
    m_services.notify(ViewportEvent::DocumentModified);
    m_services.notify(ViewportEvent::LinkObjectListMayHaveChanged);
    m_services.requestRepaint();
    return raw;
}

LinkObject* LinkController::selectedLinkForBar() const
{
    if (!document() || m_objects.selectedObjects().size() != 1)
        return nullptr;
    InsertedObject* selected = m_objects.selectedObjects().first();
    if (!selected || selected->type() != QLatin1String("link"))
        return nullptr;
    return static_cast<LinkObject*>(selected);
}

bool LinkController::linkObjectBarHasFocus() const
{
    return m_linkObjectBar && m_linkObjectBar->hasFocus();
}

void LinkController::ensureLinkObjectBar()
{
    if (m_linkObjectBar)
        return;

    m_linkObjectBar = m_services.canvasHost().linkBar();
    if (!m_linkObjectBar)
        return;
    m_linkObjectBar->setDarkMode(m_isDarkMode);
    m_linkObjectBar->onSlotActivated = [this](int slot) { activateLinkSlot(slot); };
    m_linkObjectBar->onSlotCleared = [this](int slot) { clearLinkSlot(slot); };
    m_linkObjectBar->onPairingCancelled = [this] { cancelPositionLinkPairing(); };
    m_linkObjectBar->onLinkColor = [this](const QColor& color) { setSelectedLinkColor(color); };
    m_linkObjectBar->onRegionColor = [this](const QColor& color) { setSelectedLinkRegionColor(color); };
    m_linkObjectBar->onRegionStyle = [this](int style) { setSelectedLinkRegionStyle(style); };
    m_linkObjectBar->onDescription = [this](const QString& text) { setSelectedLinkDescription(text); };
    m_linkObjectBar->onAdjust = [this](bool adjusting) {
        if (adjusting) {
            if (!m_host.beginHighlightAdjust()) {
                // Nothing to adjust; put the toggle back rather than leaving it
                // stuck on with no session behind it.
                syncLinkObjectBar();
            }
        } else {
            m_host.commitHighlightAdjust();
        }
    };
}

void LinkController::syncLinkObjectBar()
{
    LinkObject* link = selectedLinkForBar();
    if (!link) {
        // Discard rather than commit: the selection has already moved on by the
        // time this runs, so confirming here would write the text onto whatever
        // object is selected now. The selection-mutating call sites commit
        // first, while the correct object is still selected.
        closeLinkObjectBarPopups(false);
        if (m_linkObjectBar)
            m_linkObjectBar->setShown(false);
        return;
    }

    ensureLinkObjectBar();
    if (!m_linkObjectBar)
        return;

    static_assert(LinkObject::SLOT_COUNT == CanvasLinkBar::kSlots);
    using SlotState = CanvasLinkBar::Slot;
    CanvasLinkBar::Values values;
    auto& states = values.states;
    for (int i = 0; i < LinkObject::SLOT_COUNT; ++i) {
        switch (link->linkSlots[i].type) {
            case LinkSlot::Type::Empty:    states[i] = SlotState::Empty; break;
            case LinkSlot::Type::Position: states[i] = SlotState::Position; break;
            case LinkSlot::Type::Url:      states[i] = SlotState::Url; break;
            case LinkSlot::Type::Markdown: states[i] = SlotState::Markdown; break;
            case LinkSlot::Type::Unknown:  states[i] = SlotState::Unknown; break;
        }
    }

    // An armed slot is still Empty on disk, so the pending look is applied here
    // rather than being derivable from the slot's type.
    int armedSlot = -1;
    if (isPairingOrigin(link, &armedSlot)
        && armedSlot >= 0 && armedSlot < LinkObject::SLOT_COUNT
        && states[armedSlot] == SlotState::Empty) {
        states[armedSlot] = SlotState::PendingOrigin;
    }

    // Which slots would take a second slot with them if cleared. Read straight
    // off the slot rather than resolving the partner, so selecting an
    // annotation never loads another page just to build its bar; the clear
    // itself does the real verification.
    for (int i = 0; i < LinkObject::SLOT_COUNT; ++i) {
        const LinkSlot& s = link->linkSlots[i];
        values.paired[i] = s.type == LinkSlot::Type::Position
                    && !s.targetObjectId.isEmpty()
                    && s.targetSlotIndex >= 0;
    }

    // hasRegion drives which colour the single swatch edits and whether the
    // style dropdown shows; regionAdjustable additionally requires the object
    // to be unlocked, since Adjust moves the region's bounding box.
    const bool hasRegion = !link->region.isEmpty();
    values.iconColor = link->iconColor;
    values.description = link->description;
    values.regionAdjustable = hasRegion && !link->locked;
    values.adjusting = m_host.highlightAdjustObjectId() == link->id;
    values.hasRegion = hasRegion;
    values.regionColor = link->region.color;
    values.regionStyle = static_cast<int>(link->region.style);
    m_linkObjectBar->setValues(values);
    m_linkObjectBar->setShown(true);
    updateLinkObjectBarGeometry();
}

void LinkController::refreshLinkObjectBar()
{
    syncLinkObjectBar();
}

void LinkController::updateLinkObjectBarGeometry()
{
    if (!m_linkObjectBar || !m_linkObjectBar->isShown())
        return;
    LinkObject* link = selectedLinkForBar();
    if (!link) {
        m_linkObjectBar->setShown(false);
        return;
    }

    const QRectF unrotated = m_objects.objectBoundsInViewport(link);
    if (unrotated.isEmpty())
        return;
    m_host.placeFloatingBar(*m_linkObjectBar,
                     ObjectGeometry::rotatedViewportBounds(unrotated, unrotated.center(),
                                           link->rotation));
}

void LinkController::closeLinkObjectBarPopups(bool acceptPreview)
{
    if (m_linkObjectBar)
        m_linkObjectBar->closePopups(acceptPreview);
}

void LinkController::setSelectedLinkColor(const QColor& color)
{
    LinkObject* link = selectedLinkForBar();
    if (!link || !color.isValid() || link->iconColor == color)
        return;

    link->iconColor = color;
    // Keeps the marker cache in sync so the scroll-bar tick colour survives
    // this page being evicted later.
    markLinkContainerDirty(link);

    m_services.notify(ViewportEvent::DocumentModified);
    m_host.notifyLinkObjectAppearance(link->id, link->description, color);
    m_services.requestRepaint();
}

void LinkController::setSelectedLinkRegionColor(const QColor& color)
{
    LinkObject* link = m_host.selectedHighlightForAppearance();
    if (!link || !color.isValid())
        return;

    QColor stored = color;
    stored.setAlpha(HighlightRegion::DEFAULT_OPACITY);
    if (link->region.color == stored)
        return;

    const HighlightRegion oldRegion = link->region;
    const QColor oldIconColor = link->iconColor;
    link->region.color = stored;
    m_host.finishRegionAppearanceChange(link, oldRegion, oldIconColor);
}

void LinkController::setSelectedLinkRegionStyle(int style)
{
    if (style < static_cast<int>(HighlightRegion::Style::None)
        || style > static_cast<int>(HighlightRegion::Style::DottedUnderline)) {
        return;
    }

    LinkObject* link = m_host.selectedHighlightForAppearance();
    if (!link)
        return;

    const auto newStyle = static_cast<HighlightRegion::Style>(style);
    if (link->region.style == newStyle)
        return;

    const HighlightRegion oldRegion = link->region;
    const QColor oldIconColor = link->iconColor;
    link->region.style = newStyle;
    m_host.finishRegionAppearanceChange(link, oldRegion, oldIconColor);
}

void LinkController::setSelectedLinkDescription(const QString& description)
{
    LinkObject* link = selectedLinkForBar();
    if (!link || link->description == description)
        return;

    link->description = description;
    // This is the only path a user can type a description through, so it is
    // also where the auto-derived / hand-written distinction is recorded.
    // Clearing the text back to empty gives up the claim again.
    link->descriptionUserEdited = !description.isEmpty();
    markLinkContainerDirty(link);

    m_services.notify(ViewportEvent::DocumentModified);
    m_host.notifyLinkObjectAppearance(link->id, description, link->iconColor);
    m_services.requestRepaint();
}

void LinkController::copyAnnotationText()
{
    LinkObject* link = selectedLinkForBar();
    if (!link || link->description.isEmpty()) {
        // An icon-only annotation with no note typed has nothing to copy.
        return;
    }
    QGuiApplication::clipboard()->setText(link->description);
}

void LinkController::markLinkContainerDirty(LinkObject* link)
{
    if (!link || !document()) return;

    Document::TileCoord tileCoord{};
    Page* page = m_host.findPageContainingObject(link, &tileCoord);
    if (!page) return;

    if (document()->isEdgeless()) {
        markLinkContainerDirty(0, tileCoord);
    } else {
        // Use cached UUID→index lookup (O(1) from Phase C.0.2)
        markLinkContainerDirty(document()->pageIndexByUuid(page->uuid), tileCoord);
    }
}

void LinkController::markLinkContainerDirty(int pageIndex,
                                              Document::TileCoord tileCoord)
{
    if (!document()) return;

    if (document()->isEdgeless()) {
        document()->markTileDirty(tileCoord);
    } else if (pageIndex >= 0) {
        document()->markPageDirty(pageIndex);
    }
}

// ============================================================================
// Slots
// ============================================================================

void LinkController::activateLinkSlot(int slotIndex)
{
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "activateLinkSlot: Invalid slot index" << slotIndex;
        #endif
        return;
    }
    
    // Must have exactly one LinkObject selected
    if (m_objects.selectedObjects().size() != 1) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "activateLinkSlot: Need exactly one object selected";
        #endif
        return;
    }
    
    LinkObject* link = dynamic_cast<LinkObject*>(m_objects.selectedObjects()[0]);
    if (!link) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "activateLinkSlot: Selected object is not a LinkObject";
        #endif
        return;
    }
    
    const LinkSlot& slot = link->linkSlots[slotIndex];
    
    if (slot.isEmpty()) {
        // Empty slot - show menu to add link (Phase C.5.3)
        addLinkToSlot(slotIndex);
        return;
    }
    
    // Activate the slot based on type
    switch (slot.type) {
        case LinkSlot::Type::Position:
            followPositionLink(link, slotIndex);
            break;
            
        case LinkSlot::Type::Url:
#ifdef SPEEDYNOTE_DEBUG
            qDebug() << "activateLinkSlot: Opening URL" << slot.url;
#endif
            QDesktopServices::openUrl(QUrl(slot.url));
            break;
            
        case LinkSlot::Type::Markdown:
        {
            // Phase M.2: Open markdown note in sidebar
            QString noteId = slot.markdownNoteId;
            QString notePath = document()->notesPath() + "/" + noteId + ".md";
            
            if (!QFile::exists(notePath)) {
                // The link stays: a sync program may bring the note later. Clearing the
                // slot is up to the user.
                qWarning() << "activateLinkSlot: Markdown note file not found:" << notePath;
                m_host.warnUser(QCoreApplication::translate("DocumentViewport",
                    "The file of this note is missing. If the notebook is synchronized, it may not have arrived yet."));
                return;
            }
            
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "activateLinkSlot: Opening markdown note" << noteId;
            #endif
            m_host.openMarkdownNote(noteId, link->id);
            break;
        }
            
        default:
            break;
    }
}

void LinkController::addLinkToSlot(int slotIndex)
{
    // Phase C.5.3 (TEMPORARY): Simple menu UI for adding links to slots
    // This will be replaced with a proper subtoolbar in the future
    
    if (m_objects.selectedObjects().size() != 1) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "addLinkToSlot: Need exactly one object selected";
        #endif
        return;
    }
    
    LinkObject* link = dynamic_cast<LinkObject*>(m_objects.selectedObjects()[0]);
    if (!link) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "addLinkToSlot: Selected object is not a LinkObject";
        #endif
        return;
    }
    
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "addLinkToSlot: Invalid slot index" << slotIndex;
        #endif
        return;
    }
    
    // The answer can come after a while, and something else be selected by then
    const auto still = [this, id = link->id]() -> LinkObject* {
        LinkObject* selected = selectedLinkForBar();
        return selected && selected->id == id ? selected : nullptr;
    };
    const auto say = [](const char* text) {
        return QCoreApplication::translate("DocumentViewport", text);
    };
    CanvasMenu menu;

    // The position entry depends on whether a link is already half-made, and on
    // whether this is the annotation it was started from. Only one of start /
    // finish is ever offered, so there is no way to link an object to itself.
    if (!m_positionPairing.active) {
        menu.add(say(QT_TRANSLATE_NOOP("DocumentViewport", "Start position link")),
                 [this, still, slotIndex] {
            if (LinkObject* link = still()) {
                beginPositionLinkPairing(link, slotIndex);
            }
        });
    } else {
        if (!isPairingOrigin(link)) {
            const QString from = m_positionPairing.originDescription.trimmed();
            menu.add(from.isEmpty()
                         ? say(QT_TRANSLATE_NOOP("DocumentViewport", "Finish position link here"))
                         : say(QT_TRANSLATE_NOOP("DocumentViewport", "Finish position link from \"%1\""))
                               .arg(from.left(40)),
                     [this, still, slotIndex] {
                if (LinkObject* link = still()) {
                    completePositionLinkPairing(link, slotIndex);
                }
            });
        }
        menu.add(say(QT_TRANSLATE_NOOP("DocumentViewport", "Cancel position link")),
                 [this] { cancelPositionLinkPairing(); });
    }

    menu.add(say(QT_TRANSLATE_NOOP("DocumentViewport", "Add URL Link")), [this, still, say, slotIndex] {
        const QPointer<QObject> alive = m_services.context();
        m_services.canvasHost().askForText(
            say(QT_TRANSLATE_NOOP("DocumentViewport", "Add URL")),
            say(QT_TRANSLATE_NOOP("DocumentViewport", "Enter URL:")),
            [this, alive, still, slotIndex](const QString& url) {
            LinkObject* link = alive && !url.isEmpty() ? still() : nullptr;
            if (!link) {
                return;
            }
            link->linkSlots[slotIndex].type = LinkSlot::Type::Url;
            link->linkSlots[slotIndex].url = url;
            markLinkContainerDirty(link);
            m_services.notify(ViewportEvent::DocumentModified);
            m_services.notify(ViewportEvent::LinkSlotsChanged);
            m_services.requestRepaint();
        });
    });
    menu.add(say(QT_TRANSLATE_NOOP("DocumentViewport", "Add Markdown Note")), [this, still, slotIndex] {
        if (still()) {
            createMarkdownNoteForSlot(slotIndex);
        }
    });

    m_services.canvasHost().showMenu(menu, QCursor::pos(), m_isDarkMode);
}

void LinkController::clearLinkSlot(int slotIndex)
{
    // Phase D: Clear a LinkObject slot content (called from LinkObjectBar)
    
    if (m_objects.selectedObjects().size() != 1) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "clearLinkSlot: Need exactly one object selected";
        #endif
        return;
    }
    
    LinkObject* link = dynamic_cast<LinkObject*>(m_objects.selectedObjects()[0]);
    if (!link) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "clearLinkSlot: Selected object is not a LinkObject";
        #endif
        return;
    }
    
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "clearLinkSlot: Invalid slot index" << slotIndex;
        #endif
        return;
    }
    
    // Check if slot is already empty
    if (link->linkSlots[slotIndex].isEmpty()) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "clearLinkSlot: Slot" << slotIndex << "is already empty";
        #endif
        return;
    }
    
    LinkSlot& slot = link->linkSlots[slotIndex];
    LinkSlot::Type oldType = slot.type;

    // A pairing spends a slot at each end, so releasing one end releases the
    // other: leaving the far half behind would strand a slot on a page the user
    // is not looking at and may not remember. Resolved before the local clear,
    // since it reads this slot's target fields. Loading the partner's page
    // cannot evict this one -- Document::page() only ever loads on demand.
    int partnerSlotIndex = -1;
    int partnerPageIndex = -1;
    Document::TileCoord partnerTile{};
    LinkObject* partner = resolvePositionLinkPartner(
        link, slotIndex, &partnerSlotIndex, &partnerPageIndex, &partnerTile);

    // Phase M.2: If markdown slot, delete the note file
    if (slot.type == LinkSlot::Type::Markdown) {
        QString noteId = slot.markdownNoteId;
        if (!noteId.isEmpty()) {
            document()->deleteNoteFile(noteId);
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "clearLinkSlot: Deleted markdown note file" << noteId;
            #endif
        }
    }
    
    // Clear the slot using LinkSlot::clear() which resets to default state
    slot.clear();

    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "clearLinkSlot: Cleared slot" << slotIndex
             << "(was type" << static_cast<int>(oldType) << ")";
    #endif
    markLinkContainerDirty(link);

    if (partner) {
        partner->linkSlots[partnerSlotIndex].clear();
        // The partner's own container, not the pointer-based helper: the two
        // ends can sit on different pages, and that helper would resolve this
        // one to the current page and lose the edit.
        markLinkContainerDirty(partnerPageIndex, partnerTile);

        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "clearLinkSlot: Also released partner slot"
                 << partnerSlotIndex << "on" << partner->id;
        #endif
    }

    m_services.notify(ViewportEvent::DocumentModified);
    m_services.notify(ViewportEvent::LinkObjectListMayHaveChanged);   // M.7.3: refresh the right sidebar
    m_services.notify(ViewportEvent::LinkSlotsChanged);
    m_services.requestRepaint();
}

void LinkController::createMarkdownNoteForSlot(int slotIndex)
{
    // Phase M.2: Create a new markdown note for an empty LinkSlot
    
    // Validate selection - need exactly one LinkObject selected
    if (m_objects.selectedObjects().size() != 1) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "createMarkdownNoteForSlot: Need exactly one object selected";
        #endif
        return;
    }
    
    LinkObject* link = dynamic_cast<LinkObject*>(m_objects.selectedObjects()[0]);
    if (!link) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "createMarkdownNoteForSlot: Selected object is not a LinkObject";
        #endif
        return;
    }
    
    // Validate slot index
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "createMarkdownNoteForSlot: Invalid slot index" << slotIndex;
        #endif
        return;
    }
    
    // Check slot is empty
    if (!link->linkSlots[slotIndex].isEmpty()) {
        #ifdef SPEEDYNOTE_DEBUG
        qDebug() << "createMarkdownNoteForSlot: Slot" << slotIndex << "is not empty";
        #endif
        return;
    }
    
    // Check document is saved (needed for file path)
    QString notesDir = document()->notesPath();
    if (notesDir.isEmpty()) {
        qWarning() << "createMarkdownNoteForSlot: Cannot create note - document not saved";
        m_host.warnUser(QCoreApplication::translate("DocumentViewport", "Cannot create note: please save the document first."));
        return;
    }
    
    // Generate note ID
    QString noteId = NewId::make();
    
    // Create note with default title from LinkObject description
    MarkdownNote note;
    note.id = noteId;
    note.title = link->description.isEmpty() 
        ? QCoreApplication::translate("DocumentViewport", "Untitled Note") 
        : link->description.left(50);
    note.content = "";
    
    // Save note file
    if (!document()->saveNote(note)) {
        qWarning() << "createMarkdownNoteForSlot: Failed to create note file:" << noteId;
        m_host.warnUser(QCoreApplication::translate("DocumentViewport", "Failed to create note file. Check disk space and permissions."));
        return;
    }
    
    // Update slot
    link->linkSlots[slotIndex].type = LinkSlot::Type::Markdown;
    link->linkSlots[slotIndex].markdownNoteId = noteId;
    
    #ifdef SPEEDYNOTE_DEBUG
    qDebug() << "createMarkdownNoteForSlot: Created note" << noteId 
             << "for slot" << slotIndex << "title:" << note.title;
    #endif
    markLinkContainerDirty(link);

    m_services.notify(ViewportEvent::DocumentModified);
    // Emitted before requestOpenMarkdownNote so the slot buttons are already
    // correct if the sidebar handler spins a nested event loop.
    m_services.notify(ViewportEvent::LinkSlotsChanged);
    m_host.openMarkdownNote(noteId, link->id);
    
    m_services.requestRepaint();
}

// ============================================================================
// Position links
// ============================================================================

void LinkController::followPositionLink(LinkObject* source, int slotIndex)
{
    if (!source || !document()) return;
    if (slotIndex < 0 || slotIndex >= source->linkSlots.size()) return;

    // Copied out before navigating: bringing the destination into view can
    // evict the source's page, which would leave `source` dangling. The
    // container is recorded for the same reason, so the repair below can find
    // its way back without assuming the source is still on the current page.
    const LinkSlot slot = source->linkSlots[slotIndex];
    const QString sourceId = source->id;
    int sourcePageIndex = -1;
    Document::TileCoord sourceTile{};
    m_host.locateObjectContainer(sourceId, sourcePageIndex, sourceTile);

    if (slot.isEdgelessTarget) {
        // Save current position before jumping (Phase 4)
        m_services.pushPositionHistory();
        m_services.navigateToEdgelessPosition(slot.edgelessTileX, slot.edgelessTileY,
                                   slot.targetPosition);
    } else {
        m_services.navigateToPosition(slot.targetPageUuid, slot.targetPosition);
    }

    // A bare coordinate, which is every link written before pairing existed and
    // every back-link made by copying an annotation. Nothing to correct against.
    if (slot.targetObjectId.isEmpty()) return;

    Page* targetContainer = nullptr;
    Document::TileCoord targetTile{};
    int targetPageIndex = -1;
    if (slot.isEdgelessTarget) {
        targetTile = {slot.edgelessTileX, slot.edgelessTileY};
        targetContainer = document()->getTile(targetTile.first, targetTile.second);
        targetPageIndex = 0;
    } else {
        targetPageIndex = document()->pageIndexByUuid(slot.targetPageUuid);
        if (targetPageIndex >= 0) targetContainer = document()->page(targetPageIndex);
    }
    if (!targetContainer) return;

    auto* target =
        dynamic_cast<LinkObject*>(targetContainer->objectById(slot.targetObjectId));
    if (!target) return;  // Deleted, or moved off this container.

    // Where the target is now, in the space the slot stores.
    QPointF centre = target->position + QPointF(target->size.width() / 2.0,
                                                target->size.height() / 2.0);
    if (slot.isEdgelessTarget) {
        centre += QPointF(targetTile.first * Document::EDGELESS_TILE_SIZE,
                          targetTile.second * Document::EDGELESS_TILE_SIZE);
    }

    if (QLineF(centre, slot.targetPosition).length() > POSITION_LINK_DRIFT_SLOP) {
        // Re-aim, then repair the slot so the drift is not re-measured on every
        // future jump.
        if (slot.isEdgelessTarget) {
            m_services.navigateToEdgelessPosition(targetTile.first, targetTile.second, centre);
        } else {
            m_services.navigateToPosition(slot.targetPageUuid, centre);
        }

        Page* sourceContainer =
            document()->isEdgeless()
                ? document()->getTile(sourceTile.first, sourceTile.second)
                : (sourcePageIndex >= 0 ? document()->page(sourcePageIndex) : nullptr);
        auto* freshSource = sourceContainer
            ? dynamic_cast<LinkObject*>(sourceContainer->objectById(sourceId))
            : nullptr;
        if (freshSource) {
            freshSource->linkSlots[slotIndex].targetPosition = centre;
            markLinkContainerDirty(sourcePageIndex, sourceTile);
            m_services.notify(ViewportEvent::DocumentModified);
        }
    }

    // Selecting the destination surfaces its bar with the return slot on it, so
    // the pairing is visible and the way back is one click.
    m_objects.selectObject(target, false);
}

bool LinkController::isPairingOrigin(const LinkObject* link, int* slotIndex) const
{
    if (!m_positionPairing.active || !link) return false;
    if (link->id != m_positionPairing.originObjectId) return false;
    if (slotIndex) *slotIndex = m_positionPairing.originSlotIndex;
    return true;
}

void LinkController::beginPositionLinkPairing(LinkObject* origin, int slotIndex)
{
    if (!origin || !document()) return;
    if (slotIndex < 0 || slotIndex >= LinkObject::SLOT_COUNT) return;
    if (!origin->linkSlots[slotIndex].isEmpty()) return;

    int pageIndex = -1;
    Document::TileCoord tileCoord{};
    Page* container = m_host.locateObjectContainer(origin->id, pageIndex, tileCoord);
    if (!container) {
        // With nowhere recorded to come back to, arming would strand the link.
        m_host.warnUser(QCoreApplication::translate("DocumentViewport", "Cannot start a position link from this annotation."));
        return;
    }

    m_positionPairing.clear();
    m_positionPairing.originObjectId = origin->id;
    m_positionPairing.originSlotIndex = slotIndex;
    m_positionPairing.originIsEdgeless = document()->isEdgeless();
    if (!m_positionPairing.originIsEdgeless) {
        m_positionPairing.originPageUuid = container->uuid;
    }
    m_positionPairing.originTileCoord = tileCoord;
    m_positionPairing.originDescription = origin->description;
    m_positionPairing.active = true;

    // Repaints the armed slot in its accent colour, which is the only standing
    // sign that a link is half-made.
    syncLinkObjectBar();
    m_services.requestRepaint();
}

void LinkController::cancelPositionLinkPairing()
{
    if (!m_positionPairing.active) return;

    m_positionPairing.clear();
    syncLinkObjectBar();
    m_services.requestRepaint();
}

LinkObject* LinkController::resolvePairingOrigin(int* pageIndex,
                                                  Document::TileCoord* tileCoord)
{
    if (!m_positionPairing.active || !document()) return nullptr;

    Page* container = nullptr;
    if (m_positionPairing.originIsEdgeless) {
        container = document()->getTile(m_positionPairing.originTileCoord.first,
                                       m_positionPairing.originTileCoord.second);
        if (pageIndex) *pageIndex = 0;
        if (tileCoord) *tileCoord = m_positionPairing.originTileCoord;
    } else {
        const int idx =
            document()->pageIndexByUuid(m_positionPairing.originPageUuid);
        if (idx < 0) return nullptr;
        // Lazily reloads the page: the user had to navigate away to find the
        // other end, which normally evicted it.
        container = document()->page(idx);
        if (pageIndex) *pageIndex = idx;
        if (tileCoord) *tileCoord = {0, 0};
    }
    if (!container) return nullptr;

    return dynamic_cast<LinkObject*>(
        container->objectById(m_positionPairing.originObjectId));
}

void LinkController::setPositionTarget(LinkSlot& slot, const LinkObject* target,
                                         int targetSlotIndex,
                                         const QString& pageUuid,
                                         Document::TileCoord tileCoord) const
{
    if (!target) return;

    slot.type = LinkSlot::Type::Position;
    slot.targetObjectId = target->id;
    slot.targetSlotIndex = targetSlotIndex;

    const QPointF centre =
        target->position + QPointF(target->size.width() / 2.0,
                                   target->size.height() / 2.0);

    if (document() && document()->isEdgeless()) {
        slot.isEdgelessTarget = true;
        slot.edgelessTileX = tileCoord.first;
        slot.edgelessTileY = tileCoord.second;
        // Object positions are tile-local but edgeless navigation takes
        // document space, so the tile origin has to be folded in.
        slot.targetPosition =
            centre + QPointF(tileCoord.first * Document::EDGELESS_TILE_SIZE,
                             tileCoord.second * Document::EDGELESS_TILE_SIZE);
    } else {
        slot.isEdgelessTarget = false;
        slot.targetPageUuid = pageUuid;
        slot.targetPosition = centre;
    }
}

LinkObject* LinkController::resolvePositionLinkPartner(
    const LinkObject* source, int slotIndex, int* partnerSlotIndex,
    int* partnerPageIndex, Document::TileCoord* partnerTile)
{
    if (!source || !document()) return nullptr;
    if (slotIndex < 0 || slotIndex >= source->linkSlots.size()) return nullptr;

    const LinkSlot& slot = source->linkSlots.at(slotIndex);
    if (slot.type != LinkSlot::Type::Position) return nullptr;
    if (slot.targetObjectId.isEmpty()) return nullptr;
    if (slot.targetSlotIndex < 0) return nullptr;

    // The slot records where its target lives, so the partner is reachable even
    // when its page is not currently loaded.
    Page* container = nullptr;
    int pageIndex = -1;
    Document::TileCoord tileCoord{};
    if (slot.isEdgelessTarget) {
        tileCoord = {slot.edgelessTileX, slot.edgelessTileY};
        container = document()->getTile(tileCoord.first, tileCoord.second);
        pageIndex = 0;
    } else {
        pageIndex = document()->pageIndexByUuid(slot.targetPageUuid);
        if (pageIndex >= 0) container = document()->page(pageIndex);
    }
    if (!container) return nullptr;

    auto* partner =
        dynamic_cast<LinkObject*>(container->objectById(slot.targetObjectId));
    if (!partner) return nullptr;

    // The agreement has to hold in the other direction too. Without this a slot
    // the user re-pointed by hand, or a stale half left by an earlier teardown,
    // would be cleared as though it were still part of this pair.
    const LinkSlot back = partner->linkSlots.value(slot.targetSlotIndex);
    if (back.type != LinkSlot::Type::Position
        || back.targetObjectId != source->id
        || back.targetSlotIndex != slotIndex) {
        return nullptr;
    }

    if (partnerSlotIndex) *partnerSlotIndex = slot.targetSlotIndex;
    if (partnerPageIndex) *partnerPageIndex = pageIndex;
    if (partnerTile) *partnerTile = tileCoord;
    return partner;
}

void LinkController::completePositionLinkPairing(LinkObject* target,
                                                   int targetSlotIndex)
{
    if (!m_positionPairing.active || !target || !document()) return;
    if (targetSlotIndex < 0 || targetSlotIndex >= LinkObject::SLOT_COUNT) return;

    // A link from an object to itself would navigate nowhere. The menu never
    // offers it; this guards the programmatic path.
    if (target->id == m_positionPairing.originObjectId) return;

    int originPageIndex = -1;
    Document::TileCoord originTile{};
    LinkObject* origin = resolvePairingOrigin(&originPageIndex, &originTile);
    if (!origin) {
        m_host.warnUser(QCoreApplication::translate("DocumentViewport", "The other end of this link no longer exists."));
        cancelPositionLinkPairing();
        return;
    }

    const int originSlotIndex = m_positionPairing.originSlotIndex;
    if (originSlotIndex < 0 || originSlotIndex >= LinkObject::SLOT_COUNT
        || !origin->linkSlots[originSlotIndex].isEmpty()
        || !target->linkSlots[targetSlotIndex].isEmpty()) {
        m_host.warnUser(QCoreApplication::translate("DocumentViewport", "That link slot is no longer free."));
        cancelPositionLinkPairing();
        return;
    }

    int targetPageIndex = -1;
    Document::TileCoord targetTile{};
    Page* targetContainer =
        m_host.locateObjectContainer(target->id, targetPageIndex, targetTile);
    if (!targetContainer) {
        m_host.warnUser(QCoreApplication::translate("DocumentViewport", "Cannot finish the position link here."));
        return;
    }

    // Each end names the other by object and by slot, so either one navigates
    // to its partner and either one can release the pair.
    setPositionTarget(origin->linkSlots[originSlotIndex], target, targetSlotIndex,
                      targetContainer->uuid, targetTile);
    setPositionTarget(target->linkSlots[targetSlotIndex], origin, originSlotIndex,
                      m_positionPairing.originPageUuid,
                      m_positionPairing.originTileCoord);

    // Two objects that can sit on two different pages, so both containers have
    // to be marked; the pointer-based helper would resolve both to the current
    // page and quietly lose the origin's edit.
    markLinkContainerDirty(originPageIndex, originTile);
    markLinkContainerDirty(targetPageIndex, targetTile);

    m_positionPairing.clear();

    m_services.notify(ViewportEvent::DocumentModified);
    m_services.notify(ViewportEvent::LinkObjectListMayHaveChanged);
    m_services.notify(ViewportEvent::LinkSlotsChanged);
    m_services.requestRepaint();
}

// ============================================================================
// PDF links
// ============================================================================

void LinkController::loadLinksForPage(int pageIndex)
{
    // Already cached? (check both index and non-empty, consistent with loadTextBoxesForPage)
    // Note: empty cache with valid index means the page has no links, which is valid
    if (pageIndex == m_linkCachePageIndex && pageIndex >= 0) {
        return;
    }
    
    m_linkCache.clear();
    m_linkCachePageIndex = -1;
    
    if (!document() || pageIndex < 0 || pageIndex >= document()->pageCount()) {
        return;
    }
    
    Page* page = document()->page(pageIndex);
    if (!page || page->backgroundType != Page::BackgroundType::PDF) {
        return;
    }
    
    // Resolve the page's own PDF source (empty id = primary) so links resolve for
    // imported/non-primary PDF-backed pages too. providerPage is in provider-document
    // space (original page for external files, mini-PDF index for bundled sources).
    QString srcId;
    int pdfPageIdx = -1;
    if (!document()->pdfBindingForNotebookPage(pageIndex, srcId, pdfPageIdx)) {
        return;
    }
    // Resolve first: it may drop a provider whose PDF changed on disk.
    const int providerPage = document()->resolveSourcePageIndex(srcId, pdfPageIdx);
    const PdfProvider* pdf = document()->providerForSource(srcId);
    if (!pdf || !pdf->supportsLinks() || providerPage < 0) {
        return;
    }

    m_linkCache = pdf->links(providerPage);
    m_linkCachePageIndex = pageIndex;
}

void LinkController::clearLinkCache()
{
    m_linkCache.clear();
    m_linkCachePageIndex = -1;
}

const PdfLink* LinkController::findLinkAtPoint(const QPointF& pagePos, int pageIndex)
{
    loadLinksForPage(pageIndex);
    
    if (m_linkCache.isEmpty()) return nullptr;
    
    // Page was already validated in loadLinksForPage, use cached page size
    // Link cache is only populated if page exists and is PDF, so this is safe
    Page* page = document()->page(pageIndex);
    if (!page) return nullptr;  // Defensive check (shouldn't happen if cache is populated)
    
    // Link areas are normalized (0-1), convert pagePos to normalized coords
    const QSizeF& pageSize = page->size;
    const qreal normX = pagePos.x() / pageSize.width();
    const qreal normY = pagePos.y() / pageSize.height();
    
    for (const PdfLink& link : m_linkCache) {
        if (link.area.contains(QPointF(normX, normY))) {
            return &link;
        }
    }
    return nullptr;
}

void LinkController::activatePdfLink(const PdfLink& link, int fromPageIndex)
{
    switch (link.type) {
        case PdfLinkType::Goto:
            {
                // Resolve the destination within the SAME source as the clicked page.
                // link.targetPage is in provider-document space; convert it back to an
                // original page number, then find the notebook page showing that
                // (source, original page). Unresolved -> no-op (e.g. the destination
                // page was not imported into this document).
                QString srcId;
                int fromPdfPage = -1;
                int notebookPageIndex = -1;
                if (document()->pdfBindingForNotebookPage(fromPageIndex, srcId, fromPdfPage)) {
                    const int origTarget = document()->originalPageForProviderIndex(srcId, link.targetPage);
                    if (origTarget >= 0) {
                        notebookPageIndex = document()->notebookPageIndexForSourcePage(srcId, origTarget);
                    }
                }
                if (notebookPageIndex >= 0) {
                    #ifdef SPEEDYNOTE_DEBUG
                    qDebug() << "PDF link: navigating to PDF page" << link.targetPage 
                             << "(notebook page" << notebookPageIndex << ")";
                    #endif
                    m_services.scrollToPage(notebookPageIndex);
                } else {
                    qWarning() << "PDF link: target PDF page" << link.targetPage 
                               << "not found in notebook";
                }
            }
            break;
        case PdfLinkType::Uri:
            if (!link.uri.isEmpty()) {
                #ifdef SPEEDYNOTE_DEBUG
                qDebug() << "PDF link: opening URL" << link.uri;
                #endif
                QDesktopServices::openUrl(QUrl(link.uri));
            }
            break;
        default:
            #ifdef SPEEDYNOTE_DEBUG
            qDebug() << "PDF link: unsupported type" << static_cast<int>(link.type);
            #endif
            break;
    }
}
