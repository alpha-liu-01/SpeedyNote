#pragma once

// ============================================================================
// NotebookText - what the handwriting in a whole notebook says
// ============================================================================
// For the command line. Nothing is changed in the notebook: what nobody has read yet is
// read for this once.
//
// However many pages there are, only one more than before is in memory.
// ============================================================================

#include "../core/Document.h"
#include "InkReader.h"

#include <functional>

class NotebookText {
public:
    struct Part {
        int page = -1;             ///< From 0. Of a canvas, which has one part, -1
        QVector<InkLine> lines;    ///< In the order of reading. On a canvas with places in the document
    };
    struct Result {
        int notRead = 0;           ///< Pages or tiles with ink that nobody has read
        QString failure;           ///< Why one of them couldn't be read
        bool isComplete = true;    ///< Not stopped by @p tell
    };
    /// @param reader Reads what wasn't read yet. May be null
    /// @param page Only this one, or -1
    /// @param tell Gets them one after the other. False ends it
    static Result of(Document& document, InkReader* reader, int page, const std::function<bool(const Part&)>& tell);

private:
    static Result ofCanvas(Document& document, InkReader* reader, const std::function<bool(const Part&)>& tell);
};
