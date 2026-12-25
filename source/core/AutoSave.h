#pragma once

// ============================================================================
// AutoSave - when the open notebooks are saved
// ============================================================================
// After a change, once nothing has changed for three seconds, and at the latest
// after thirty when the user goes on writing. Also when something that isn't saved
// is to leave memory, and when the app loses the focus.
//
// The work is done by Document::startSaving(), on another thread. If it fails, that
// is reported once and tried again until it works or somebody saves by hand.
//
// Which folder a new notebook gets, and who else has to know about a save, is up to
// the DocumentManager.
// ============================================================================

#include "Document.h"

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHash>
#include <QObject>
#include <QTimer>

#include <memory>

class DocumentManager;

class AutoSave : public QObject {
    Q_OBJECT

public:
    explicit AutoSave(DocumentManager* manager);
    ~AutoSave() override;

    /// For people who don't want it: then notebooks are saved by hand, and closing asks.
    static bool isOn();
    static void setOn(bool on);

    /// Something in it is new.
    void changed(Document* doc);
    /// Now, without waiting for the result.
    void saveNow(Document* doc);
    /// Somebody else has saved it.
    void saved(Document* doc);
    /// It is about to be closed.
    void forget(Document* doc);

    /// Something unsaved is to leave memory. False if it can't wait for a save.
    bool saveSoon(Document* doc);

    /// Why the last attempt failed. None if it didn't.
    Document::SaveProblem problem(Document* doc) const;

    /// In ms. Tests change them.
    struct Times {
        int idle = 3000;
        int most = 30000;
        int busy = 200;         ///< Until images are written, or the last save is
        int retry = 5000;       ///< Doubled each time,
        int retryMost = 60000;  ///< up to this
    };
    static Times times;

signals:
    /// There is a problem, or there is none any more.
    void problemChanged(Document* doc);

private:
    struct Entry {
        qint64 firstChange = -1;  ///< Since the last save; -1 = none
        qint64 due = -1;          ///< -1 = nothing to do
        int retry = 0;            ///< How long it waited the last time
        bool oldFormat = false;   ///< As the save started
        Document::SaveProblem problem = Document::SaveProblem::None;
        std::unique_ptr<QFutureWatcher<void>> watcher;
    };
    void plan(Entry& entry, qint64 due);
    void next();
    void run();
    void start(Document* doc);
    void finished(Document* doc);
    void failed(Document* doc);
    void setProblem(Document* doc, Document::SaveProblem problem);

    DocumentManager* m_manager;
    QHash<Document*, std::shared_ptr<Entry>> m_entries;
    QElapsedTimer m_clock;
    QTimer m_timer;
};
