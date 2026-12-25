#pragma once

// ============================================================================
// HistoryDialog - earlier versions of a page or of the whole notebook
// ============================================================================
// Shows what they looked like and lets the user choose one. Restoring it is up to the
// caller, as the notebook has to be closed for that.
// ============================================================================

#include "../../core/NotebookHistory.h"
#include "../NotebookPreview.h"

#include <QDialog>
#include <QPointF>

#include <memory>

class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QToolButton;

class HistoryDialog : public QDialog {
    Q_OBJECT

public:
    struct Notebook {
        QString id;
        QString path;
        QString name;
        QString pageId;       ///< Where the user is; empty for a canvas
        QPointF center;       ///< The same on a canvas
        bool mayRestore = true;
    };
    explicit HistoryDialog(const Notebook& notebook, QWidget* parent = nullptr);
    ~HistoryDialog() override;

    /// After exec() returned Accepted.
    qint64 chosenPoint() const { return m_point; }
    /// Empty: the whole notebook.
    QString chosenPage() const { return m_page; }

    /// For the user: when, and what is special about it.
    static QString timeText(qint64 time);
    static QString kindText(NotebookHistory::Kind kind);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    enum Scope { OfPage, OfNotebook };
    void fillList();
    void showVersion();
    void showPage();
    void fitPicture();
    void turnTo(int step);
    void restore(bool onlyPage);
    bool isCanvas() const { return m_notebook.pageId.isEmpty(); }

    Notebook m_notebook;
    NotebookHistory m_history;
    std::unique_ptr<NotebookPreview::Version> m_version;
    QPixmap m_picture;
    int m_shownPage = 0;
    qint64 m_point = 0;
    QString m_page;

    QComboBox* m_scope;
    QListWidget* m_list;
    QLabel* m_preview;
    QLabel* m_pageLabel;
    QToolButton* m_previous;
    QToolButton* m_next;
    QPushButton* m_restorePage;
    QPushButton* m_restoreNotebook;
};
