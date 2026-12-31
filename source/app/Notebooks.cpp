// ============================================================================
// Notebooks - Implementation
// ============================================================================

#include "Notebooks.h"

#include "Settings.h"
#include "../core/DocumentViewport.h"
#include "../core/Page.h"
#include "../library/NotebookPreview.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>

namespace {

constexpr int kPreviewWidth = 180;     // of a card in the launcher
constexpr qreal kPreviewMostDpr = 2.0; // for a reasonable file size

QString text(const char* source) { return QCoreApplication::translate("MainWindow", source); }

} // namespace

void Notebooks::usePaper(Document& notebook)
{
    const Settings::Paper paper = Settings::paper();
    notebook.defaultBackgroundType = Page::BackgroundType(paper.type);
    notebook.defaultBackgroundColor = paper.color;
    notebook.defaultGridColor = paper.gridColor;
    notebook.defaultGridSpacing = paper.gridSpacing;
    notebook.defaultLineSpacing = paper.lineSpacing;
    if (notebook.isEdgeless()) {
        return;
    }
    notebook.defaultPageSize = paper.size;
    if (notebook.pageCount() > 0) {
        // Not Page::size: the notebook knows the sizes of pages that aren't loaded, too
        notebook.setPageSize(0, paper.size);
        if (Page* first = notebook.page(0)) {
            first->backgroundType = notebook.defaultBackgroundType;
            first->backgroundColor = paper.color;
            first->gridColor = paper.gridColor;
            first->gridSpacing = paper.gridSpacing;
            first->lineSpacing = paper.lineSpacing;
        }
    }
}

bool Notebooks::notePosition(Document& notebook, DocumentViewport& view)
{
    notebook.lockedZoom = view.zoomLocked() ? view.zoomLevel() : 0.0;
    if (notebook.isEdgeless()) {
        return view.syncPositionToDocument();
    }
    notebook.pageLayout = view.pageLayout();
    notebook.pageFit = view.pageFit();
    notebook.centerLocked = view.centerLocked();
    const int page = view.currentPageIndex();
    const bool moved = notebook.lastAccessedPage != page;
    notebook.lastAccessedPage = page;
    return moved;
}

void Notebooks::keepPosition(Document& notebook, DocumentViewport& view)
{
    notePosition(notebook, view);
    notebook.saveView();
}

DarkMode Notebooks::darkMode(const Document* notebook, bool dark)
{
    const bool darkens = dark && !(notebook && notebook->asOnPaper);
    return {darkens, darkens && invertsPdf(notebook)};
}

bool Notebooks::invertsPdf(const Document* notebook)
{
    return notebook && notebook->pdfInvertDarkOverride >= 0 ? notebook->pdfInvertDarkOverride == 1
                                                            : Settings::get(Option::pdfDarkMode);
}

bool Notebooks::invertsImages(const Document* notebook)
{
    return notebook && notebook->pdfInvertIncludeImagesOverride >= 0 ? notebook->pdfInvertIncludeImagesOverride == 1
                                                                     : Settings::get(Option::skipImageMasking);
}

QPixmap Notebooks::preview(Document& notebook, qreal dpr)
{
    dpr = qMin(dpr, kPreviewMostDpr);
    if (notebook.isEdgeless()) {
        // One tile around where the user was: that keeps it legible
        return NotebookPreview::canvas(notebook, notebook.edgelessLastPosition(), Document::EDGELESS_TILE_SIZE,
                                       kPreviewWidth, dpr);
    }
    return notebook.pageCount() > 0 ? NotebookPreview::page(notebook, 0, kPreviewWidth, dpr) : QPixmap();
}

bool Notebooks::makePreview(const QString& bundlePath, const QString& file)
{
    const QImage picture = NotebookPreview::ofUnopened(bundlePath, kPreviewWidth, kPreviewMostDpr);
    QSaveFile out(file);
    return !picture.isNull() && QDir().mkpath(QFileInfo(file).path()) && out.open(QIODevice::WriteOnly)
        && picture.save(&out, "PNG") && out.commit();
}

QString Notebooks::problemText(Document::SaveProblem problem)
{
    switch (problem) {
    case Document::SaveProblem::None:
        return {};
    case Document::SaveProblem::NoSpace:
        return text(QT_TRANSLATE_NOOP("MainWindow", "Not saved: the disk is full."));
    case Document::SaveProblem::FolderGone:
        return text(QT_TRANSLATE_NOOP("MainWindow", "Not saved: the notebook's folder isn't there any more."));
    case Document::SaveProblem::NoPermission:
        return text(QT_TRANSLATE_NOOP("MainWindow", "Not saved: SpeedyNote may not write to the notebook's folder."));
    case Document::SaveProblem::NoOldCopy:
        return text(QT_TRANSLATE_NOOP("MainWindow", "Not saved: the copy for SpeedyNote 1.x could not be made."));
    case Document::SaveProblem::Other:
        break;
    }
    return text(QT_TRANSLATE_NOOP("MainWindow", "Not saved: the files could not be written."));
}
