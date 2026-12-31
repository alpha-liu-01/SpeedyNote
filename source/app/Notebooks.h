#pragma once

// ============================================================================
// Notebooks - what both UIs do with an open notebook
// ============================================================================

#include "../core/Document.h"

#include <QPixmap>
#include <QString>

class DocumentViewport;

namespace Notebooks {

/// Gives a notebook just created the paper from the settings.
void usePaper(Document& notebook);

/// Notes in the notebook where the user is in it, without changing it.
/// @return true if that is somewhere else than before.
bool notePosition(Document& notebook, DocumentViewport& view);
/// Also stores it on this device (DeviceStore).
void keepPosition(Document& notebook, DocumentViewport& view);

/// What is darkened of it. @p dark: the app is.
DarkMode darkMode(const Document* notebook, bool dark);

// Pages of PDFs in the dark: the notebook's own choice, or the one in the settings
bool invertsPdf(const Document* notebook);
bool invertsImages(const Document* notebook);

/// For the launcher: the first page, or the part of a canvas where the user was.
QPixmap preview(Document& notebook, qreal dpr);
/// The same of one that nobody has opened, into a PNG file. For a background thread.
bool makePreview(const QString& bundlePath, const QString& file);

/// For the user. Empty if there is no problem.
QString problemText(Document::SaveProblem problem);

} // namespace Notebooks
