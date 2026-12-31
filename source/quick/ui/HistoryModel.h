#pragma once

// ============================================================================
// HistoryModel - `History` in QML: earlier versions of the notebook in use (beta1 3.7)
// ============================================================================
// Versions of the page in use, or of the whole notebook, the latest first. The one chosen
// is shown as a picture, drawn in the background from the files it had then: the notebook
// goes on as it is until the user goes back to a version (AppWindow::restoreVersion).
// ============================================================================

#include "../../core/NotebookHistory.h"

#include <QImage>
#include <QObject>
#include <QPointF>
#include <QStringList>
#include <QThreadPool>
#include <QVariantList>

#include <atomic>
#include <memory>

class AppState;
class AppWindow;
class QQuickImageProvider;
class Talk;

class HistoryModel final : public QObject
{
    Q_OBJECT
    /// There are pages, so there are versions of one page
    Q_PROPERTY(bool paged READ isPaged NOTIFY changed)
    Q_PROPERTY(bool ofPage READ isOfPage WRITE setOfPage NOTIFY changed)
    /// `when`, `why` (often empty)
    Q_PROPERTY(QVariantList points READ points NOTIFY changed)
    /// The one that is shown. -1: there are none
    Q_PROPERTY(int at READ at WRITE setAt NOTIFY changed)
    /// Of that version, from 1. 0: it isn't known yet, or there is none
    Q_PROPERTY(int page READ page NOTIFY pictureChanged)
    Q_PROPERTY(int pageCount READ pageCount NOTIFY pictureChanged)
    /// Its address. Empty: there is none, see `loading`
    Q_PROPERTY(QString picture READ picture NOTIFY pictureChanged)
    Q_PROPERTY(bool loading READ isLoading NOTIFY pictureChanged)
    Q_PROPERTY(bool mayRestore READ mayRestore NOTIFY changed)

public:
    HistoryModel(AppWindow* window, AppState* app, Talk* talk, QObject* parent);
    ~HistoryModel() override;

    /// For the engine, which then has it.
    QQuickImageProvider* provider();

    bool isPaged() const { return !m_pageId.isEmpty(); }
    bool isOfPage() const { return m_ofPage; }
    void setOfPage(bool ofPage);
    QVariantList points() const;
    int at() const { return m_at; }
    void setAt(int at);
    int page() const { return m_shown.pages.isEmpty() ? 0 : m_shown.index + 1; }
    int pageCount() const { return int(m_shown.pages.size()); }
    QString picture() const;
    bool isLoading() const { return m_loading; }
    bool mayRestore() const { return m_mayRestore; }

    /// Reads what there is. With the sheet.
    Q_INVOKABLE void begin();
    Q_INVOKABLE void end();
    Q_INVOKABLE void turn(int by);
    /// At once: the page it was before is a version then.
    Q_INVOKABLE void restorePage();
    /// Asks first.
    Q_INVOKABLE void restoreNotebook();

    static QString timeText(qint64 time);
    static QString kindText(NotebookHistory::Kind kind);

signals:
    void changed();
    void pictureChanged();

private:
    class Provider;
    struct Shown {
        QStringList pages;
        int index = 0;
        QImage image;
    };
    void readPoints();
    void draw();

    AppWindow* m_window;
    AppState* m_app;
    Talk* m_talk;
    std::unique_ptr<NotebookHistory> m_history;
    QString m_id;
    QString m_path;
    QString m_pageId;      ///< In use when the sheet was opened. Empty: a canvas
    QPointF m_center;      ///< Of a canvas
    QString m_wanted;      ///< The page that was turned to
    bool m_ofPage = false;
    bool m_mayRestore = false;
    bool m_loading = false;
    QList<NotebookHistory::Point> m_points;  ///< The latest first
    int m_at = -1;
    /// Of the picture that is wanted
    std::shared_ptr<std::atomic_int> m_turn = std::make_shared<std::atomic_int>(0);
    Shown m_shown;
    QThreadPool m_thread;  ///< Only one
};
