#pragma once

// ============================================================================
// NotebookOptions - the settings of the notebook in use, for `Options` in QML (beta1 3.7)
// ============================================================================
// Read and changed like those of the app, with "book/" before the key, so that the same
// rows show both. What belongs to one view only (how the pages are arranged) is here, too.
//
// Page size is for new pages. Lines and colours are applied to the whole notebook,
// once for a series of edits so that dragging a slider doesn't rewrite every page.
//
// Keys: size, type, spacing, color, lines (paper); asOnPaper, pdfDark, pdfPictures, cells (-1: as in
// the app, 0, 1); language, automatic, textShown, unsure, snapped (handwriting);
// flow, across, cover, fit, rightToLeft (arrangement)
// ============================================================================

#include "../../core/DocumentSession.h"

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariant>

#include <functional>
#include <memory>

class AppState;
class Ocr;

class NotebookOptions final : public QObject
{
    Q_OBJECT

public:
    static constexpr const char* kPrefix = "book/";

    NotebookOptions(AppState* app, Ocr* ocr, QObject* parent);

    /// @p key: without the prefix
    QVariant value(const QString& key) const;
    /// Not if the notebook can only be read, except for how it is shown.
    void set(const QString& key, const QVariant& value);

    /// [value, name] of the paper sizes, with that of the notebook if it is another one
    QVariantList sizes() const;
    /// [tag, name] of what the engine can read, those used most first. @p ofNotebook: with "as in the app"
    QVariantList languages(bool ofNotebook) const;
    QString languageHint() const;

    /// The paper for all pages, a few at a time. @p done: also if it was stopped
    void useForAll(std::function<void(qreal part)> progress, std::function<void()> done);
    /// On leaving the sheet, start any outstanding change without waiting for the timer.
    void applyPendingPaper();
    /// Before a final save (of @p in or all notebooks), finish any outstanding batches.
    void finishPaper(Document* in = nullptr);
    void stop();
    bool isWorking() const { return m_work != nullptr; }

signals:
    /// With the prefix
    void changed(const QString& key);
    /// The PDF pages look different now.
    void lookChanged();
    /// All pages do.
    void paperChanged(Document* notebook);

private:
    struct Work {
        DocumentSession::PaperChange change;
        QPointer<DocumentSession> session;
        std::function<void(qreal)> progress;
        std::function<void()> done;
    };
    Document* notebook() const;
    bool setPaper(const QString& key, const QVariant& value);
    bool setLayout(const QString& key, const QVariant& value);
    bool setHandwriting(const QString& key, const QVariant& value);
    void tell(std::initializer_list<const char*> keys);
    void next();
    void useFor(DocumentSession* session, std::function<void(qreal)> progress, std::function<void()> done);

    AppState* m_app;
    Ocr* m_ocr;
    std::unique_ptr<Work> m_work;
    QTimer m_paperRests;
    QPointer<DocumentSession> m_pendingPaper;
    QTimer m_nextBatch;
};
