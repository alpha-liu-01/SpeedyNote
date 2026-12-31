#pragma once

// ============================================================================
// DocumentListener - what a Document tells the DocumentSession it is open in
// ============================================================================
// Every change of a document passes one of its mark...() functions or changes the
// list of pages, or it would not be saved. The document reports it from there, so
// no caller has to remember to.
// ============================================================================

#include <utility>

class Page;

class DocumentListener {
public:
    using TileCoord = std::pair<int, int>;

    /// Something on this page or tile. The change may still be going on.
    /// @p onlyInk: strokes, nothing else
    virtual void pageChanged(int index, bool onlyInk) = 0;
    virtual void tileChanged(TileCoord coord, bool onlyInk) = 0;
    /// Pages were added, removed, moved or got another size, from @p firstChanged on.
    virtual void pageListChanged(int firstChanged) = 0;
    /// Something that isn't on a page: settings, layers of the canvas, bookmarks.
    virtual void settingsChanged() = 0;

    /// Whether it has to stay in memory.
    virtual bool isPageNeeded(int index) const = 0;
    virtual bool isTileNeeded(TileCoord coord) const = 0;
    /// Something that has unsaved changes is to leave memory. True if a save is about to
    /// start: then it stays until that is done. False if it has to be written now.
    virtual bool willSaveSoon() = 0;
    /// It is about to be freed, with its layers and objects.
    virtual void containerGoingAway(Page* container) = 0;
    virtual void documentGoingAway() = 0;

protected:
    ~DocumentListener() = default;
};
