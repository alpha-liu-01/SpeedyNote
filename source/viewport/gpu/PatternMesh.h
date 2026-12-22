#pragma once

// ============================================================================
// PatternMesh - a paper template's curves and dots as triangles (R4 Task 4.3)
// ============================================================================
// For the items that are not upright rectangles or images. Drawn like ink, in
// page units, so pan and zoom cost nothing. Made once per PageBackground.
// ============================================================================

#include "InkMesh.h"
#include "../../core/PageBackground.h"

#include <QVector>

struct PatternMesh {
    struct Part {
        int firstRun = 0;      ///< In mesh.runs
        int runs = 0;
        bool hairline = false; ///< Widths are logical pixels
    };

    InkMesh mesh;
    QVector<Part> parts;       ///< One per item of the background; empty for others

    static PatternMesh of(const PageBackground& background);
};
