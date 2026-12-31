#pragma once

// ============================================================================
// PagePictures - the small pictures of pages, for the sidebar and the overview (beta1 3.1)
// ============================================================================
// image://page/<notebook>/<page>/<version>/<corner in thousandths of the width>
//
// Only what is seen is drawn: QML asks when a page comes into view, and takes it back when
// it leaves. The page asked for last comes first, so that scrolling through a thousand
// pages doesn't draw a thousand. Drawing is done by PagePicture in threads of its own, with
// a pause while the pen is down. The last ones are kept, up to a limit in bytes.
// ============================================================================

#include "../../library/PagePicture.h"

#include <QCache>
#include <QList>
#include <QObject>
#include <QSize>
#include <QString>
#include <QThreadPool>
#include <QTimer>

#include <atomic>
#include <memory>
#include <utility>

class Document;
class QQuickAsyncImageProvider;

class PagePictures final : public QObject {
    Q_OBJECT

public:
    explicit PagePictures(QObject* parent = nullptr);
    ~PagePictures() override;

    /// For the engine, which then has it. This object has to live longer.
    QQuickAsyncImageProvider* provider();

    /// The notebook whose pages are wanted. Null: none
    void setDocument(Document* document);
    /// Nothing more is drawn for it, and none of its files is read when this returns.
    void leave(const Document* document);

    /// @return whether it is another one. What was drawn before looks wrong now.
    bool setLook(PagePicture::Look look) { return std::exchange(m_look, look) != look; }
    /// Nothing new is begun. The pen is down.
    void setPaused(bool paused);

    /// How many were drawn since the start, for tests.
    int drawn() const { return m_drawn; }

private:
    class Provider;
    class Answer;
    struct Wanted {
        Answer* answer;  ///< Until finish(), which it has to get
        QString id;
        QSize pixels;
    };

    void want(Answer* answer, const QString& id, QSize pixels);
    void next();
    void finish(Answer* answer, const QImage& image);
    void deliver();
    void dropAll();

    Document* m_document = nullptr;
    QString m_notebook;           ///< Its session id
    PagePicture::Look m_look;
    QList<Wanted> m_wanted;       ///< The next one is the last
    int m_running = 0;
    bool m_paused = false;
    int m_drawn = 0;
    QCache<QString, QImage> m_kept;
    QThreadPool m_threads;
    std::shared_ptr<std::atomic_bool> m_left;  ///< For those being drawn: the notebook is closed

    /// Each has to be brought to the GPU, and several in one frame make it late.
    struct Ready { Answer* answer; QImage image; };
    QList<Ready> m_ready;
    QTimer m_deliver;
};
