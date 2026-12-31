// ============================================================================
// AppWindow - open notebooks that are moved, renamed, marked or deleted (beta1 2.4)
// ============================================================================
// Shelf says what is to be done. Here is what it means for the tabs. A notebook that is
// moved on the same disk stays open, with its undo steps; nothing may read or write its
// files between aboutToMove() and hasMoved(), so all of that happens at once.
// ============================================================================

#include "AppWindow.h"

#include "FindModel.h"
#include "NotebookOptions.h"
#include "PagesModel.h"
#include "QuickCards.h"
#include "Shelf.h"
#include "Talk.h"
#include "../CanvasItem.h"
#include "../../app/AppState.h"
#include "../../app/Notebooks.h"
#include "../../app/Search.h"
#include "../../core/Document.h"
#include "../../core/DocumentManager.h"
#include "../../core/DocumentViewport.h"
#include "../../library/PlaceNames.h"

#include <QFileInfo>

#include <algorithm>

namespace {
/// The user waits meanwhile. Closed notebooks have more time (NotebookMover).
constexpr int kWaitForSyncMs = 1000;
}

int AppWindow::indexOfPath(const QString& path) const
{
    int found = -1;
    for (size_t i = 0; i < m_open.size(); ++i) {
        const Open& open = m_open[i];
        if (PlaceNames::isSamePath(open.notebook ? m_documents->documentPath(open.notebook) : open.path, path)) {
            if (open.notebook) {
                return indexOf(open.notebook);  // of two tabs, the other may be only a name so far
            }
            found = found < 0 ? int(i) : found;
        }
    }
    return found;
}

bool AppWindow::isLoaded(const QString& path) const
{
    const int index = indexOfPath(path);
    return index >= 0 && m_open[size_t(index)].notebook;
}

void AppWindow::saveTabs(const QStringList& paths, std::function<void()> then)
{
    for (const QString& path : paths) {
        const int index = indexOfPath(path);
        Document* notebook = index >= 0 ? m_open[size_t(index)].notebook : nullptr;
        if (!notebook || notebook->isReadOnly()) {
            continue;
        }
        m_notebookOptions->finishPaper(notebook);
        commitWords(notebook);
        notebook->finishSaving();
        if (m_documents->hasUnsavedChanges(notebook) && !m_documents->saveInPlace(notebook)) {
            if (!waitsForCopy(notebook, [this, paths, then] { saveTabs(paths, then); }) && !m_documents->wasSaveCancelled()) {
                m_talk->tell(tr("\"%1\" is not saved").arg(notebook->displayName()),
                             Notebooks::problemText(notebook->saveProblem()) + QStringLiteral("\n\n") + tr("So nothing else was done."));
            }
            return;
        }
    }
    then();
}

void AppWindow::closeTabs(const QStringList& paths, std::function<void()> then)
{
    for (const QString& path : paths) {
        int index = indexOfPath(path);
        while (index >= 0 && !m_open[size_t(index)].notebook) {
            closeTab(index);
            index = indexOfPath(path);
        }
        if (index < 0) {
            continue;
        }
        Document* notebook = m_open[size_t(index)].notebook;
        commitWords(notebook);
        saveFirst(notebook, [this, notebook, paths, then](bool lost) {
            if (lost) {
                m_documents->discardChanges(notebook);
            }
            finish(notebook);
            closeTabs(paths, then);
        });
        return;
    }
    then();
}

void AppWindow::parkTabs(const QStringList& paths, std::function<void()> then, std::function<void()> instead)
{
    for (const QString& path : paths) {
        const int index = indexOfPath(path);
        if (index < 0 || !m_open[size_t(index)].notebook) {
            continue;
        }
        Document* notebook = m_open[size_t(index)].notebook;
        commitWords(notebook);
        keepPosition(notebook);
        if (m_asksToClose) {
            instead();
            return;
        }
        m_instead = instead;
        saveFirst(notebook, [this, notebook, path, paths, then, instead](bool) {
            m_instead = nullptr;
            const QString name = notebook->displayName();
            for (Open* open : viewsOf(notebook)) {
                if ((open->shown || open == current()) && m_atNotebook) {
                    showLauncher();
                }
                open->name = name;
                open->path = path;
                release(*open);
            }
            parkTabs(paths, then, instead);
        });
        return;
    }
    then();
}

bool AppWindow::aboutToMove(const QString& path)
{
    const int index = indexOfPath(path);
    if (index < 0 || !m_open[size_t(index)].notebook) {
        return true;
    }
    Document* notebook = m_open[size_t(index)].notebook;
    for (const Open* open : viewsOf(notebook)) {
        open->canvas->viewport().cancelPdfTileRequests();
    }
    m_find->search().stop();
    cardsInUse()->close();  // what is being written goes to its file
    m_pages->leave(notebook);
    return m_documents->aboutToMove(notebook);
}

void AppWindow::hasMoved(const QString& path, const QString& to, const QHash<QString, QString>& pdfs)
{
    const int index = indexOfPath(path);
    if (index < 0 || !m_open[size_t(index)].notebook) {
        return;
    }
    Document* notebook = m_open[size_t(index)].notebook;
    if (path == to) {
        notebook->pdfsMoved({});  // opens them again
    } else if (!m_documents->moved(notebook, to, pdfs)) {
        return;
    }
    for (const Open* open : viewsOf(notebook)) {
        open->canvas->viewport().update();
    }
    m_pages->useNotebook();
    keepSession();
    emit tabsChanged();
    emit changed();
}

NotebookMover::Result AppWindow::moveOpen(NotebookMover::Move move)
{
    Document* notebook = m_open[size_t(indexOfPath(move.from))].notebook;
    move.open = true;
    move.onlyHere = true;
    move.waitMs = kWaitForSyncMs;
    if (!aboutToMove(move.from)) {
        hasMoved(move.from, move.from);
        return {NotebookMover::Problem::Failed, move.from, {}};
    }
    const NotebookMover::Result result = NotebookMover::move(move);
    if (result.ok() && !move.name.isEmpty()) {
        m_documents->setName(notebook, move.name);
    }
    hasMoved(move.from, result.path, result.pdfs);
    return result;
}

void AppWindow::tabsMoved(const QHash<QString, QString>& places)
{
    bool any = false;
    for (Open& open : m_open) {
        if (const auto to = places.constFind(open.path); !open.notebook && to != places.cend()) {
            open.path = *to;
            open.name = QFileInfo(*to).completeBaseName();
            any = true;
        }
    }
    if (any) {
        keepSession();
        emit tabsChanged();
    }
}

void AppWindow::follow(const QString& from, const QString& to)
{
    if (isLoaded(from)) {
        m_open[size_t(indexOfPath(from))].notebook->closePdfs();
        hasMoved(from, to);
        m_documents->saveAllSoon();  // what couldn't be saved while its folder was gone
    } else {
        tabsMoved({{from, to}});
    }
}

bool AppWindow::setMarks(const QString& path, const QList<int>& marks)
{
    const int index = indexOfPath(path);
    Document* notebook = index >= 0 ? m_open[size_t(index)].notebook : nullptr;
    if (!notebook) {
        return false;
    }
    if (notebook->marks != marks) {
        notebook->marks = marks;
        if (!notebook->isOldFormat() && !notebook->isReadOnly()) {
            notebook->markModified();
        }
    }
    return true;
}
