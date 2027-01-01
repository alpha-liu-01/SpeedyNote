#pragma once

// ============================================================================
// OldRecognizedText - what SpeedyNote did with handwriting until 2.0.0-beta1
// ============================================================================
// Recognized text was in boxes on the page. What was locked there, so that reading
// again leaves it alone, becomes what was typed for the strokes (Says). Ink that wasn't
// to be read any more becomes "no writing". The rest is only read again.
//
// Everything happens when a page or tile is loaded, and is saved with its next change.
// ============================================================================

#include <QJsonObject>
#include <QVector>

class Page;

namespace OldRecognizedText {

bool isBox(const QJsonObject& object);

/// To be called with the boxes of a file when its strokes are there, before
/// Page::noteFileContent().
void adoptBoxes(Page& page, const QVector<QJsonObject>& boxes, bool isTile);

/// Reads Page::inkText from the .ocr.json, if there is one. Of any version
void readSidecar(Page& page, const QJsonObject& sidecar, bool isTile);

} // namespace OldRecognizedText
