#pragma once

// ============================================================================
// Remake - "Tidy up", "Make text" and "Back to my ink"
// ============================================================================
// Only when somebody asks for it: for what is selected, for a page (of a canvas: what can be
// seen), or for the whole notebook.
//
// A selection or a page changes at once, and a bar offers the strengths or the letters to try.
// Each try takes back the one before it, so in the end it is one step to undo. Whatever else
// changes the notebook meanwhile ends the trying, and the result stays.
//
// A notebook is gone through page by page, with one more in memory at a time. That is one step
// as well (StepsOnDisk).
//
// What is calculated is calculated on another thread; see InkTidy, InkToText and InkRemake.
// ============================================================================

#include "../core/DocumentSession.h"
#include "../ocr/InkRemake.h"

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>

class AppState;
class DocumentViewport;
class Ocr;

class Remake final : public QObject
{
    Q_OBJECT
    /// Of the bar: "", "tidy" or "text"
    Q_PROPERTY(QString trying READ trying NOTIFY changed)
    Q_PROPERTY(int strength READ strength WRITE setStrength NOTIFY changed)      ///< InkTidy::Strength
    Q_PROPERTY(QString letters READ letters WRITE setLetters NOTIFY changed)     ///< "hand" or "print"
    Q_PROPERTY(bool waits READ waits NOTIFY changed)                             ///< It is being read or calculated
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY changed)                     ///< The last one, which was done just now

public:
    enum What { Selection, Page, All };
    Q_ENUM(What)
    enum Kind { Tidy, Text, Back };

    Remake(AppState* app, Ocr* ocr, QObject* parent = nullptr);
    ~Remake() override;

    void begin(Kind kind, What what);
    /// Is there anything in the selection, or on the page, that was ink as somebody wrote it?
    Q_INVOKABLE bool isRemade(Remake::What what) const;

    // ===== The bar =====

    QString trying() const { return !m_try ? QString() : m_try->kind == Tidy ? QStringLiteral("tidy") : QStringLiteral("text"); }
    int strength() const { return m_try ? m_try->strength : InkTidy::Even; }
    void setStrength(int strength);
    QString letters() const;
    void setLetters(const QString& letters);
    bool waits() const { return m_try && m_try->waits; }
    Q_INVOKABLE void done();
    /// As it was before
    Q_INVOKABLE void cancel();

    bool canGoBack() const { return m_last.has_value(); }
    Q_INVOKABLE void goBack();

    // ===== A whole notebook =====

    void stop();
    /// 0 to 1, or -1: nothing is going on. Also of undoing it
    double progress() const;
    QString doing() const;

    /// The font for what was written by hand. Empty: that of typed text
    static QString handFont();

signals:
    void changed();
    void progressChanged();
    /// For the user. @p undo: takes it back, may be null
    void told(const QString& message, std::function<void()> undo);
    /// Formulas stayed ink, as nobody has read them thoroughly
    void leftFormulas(Remake::What what, bool isSomethingText);

private:
    using Where = InkRemake::Where;
    Where whereOf(What what) const;
    Document* notebook() const;

    struct Try {
        Kind kind = Tidy;
        QPointer<DocumentViewport> view;
        Where where;
        InkRemake::Ink ink;
        int strength = InkTidy::Even;
        bool waits = true;
        bool isApplied = false;
        quint64 state = 0;       ///< Of the history, after it was applied or before
        int look = 0;            ///< Waits for Ocr
        int job = 0;
        int formulas = 0;        ///< They stayed ink
    };
    bool isStill() const;        ///< Nothing else has changed the notebook
    void calculate();
    void apply(const std::optional<UndoAction>& action);
    void takeBack();
    void endTry();
    void remember();
    void noteChange();
    /// The last step, as long as it is the last one
    std::function<void()> undoOf(DocumentViewport* view) const;

    struct Run {
        Kind kind = Tidy;
        QString notebook;        ///< Its session id
        std::weak_ptr<DocumentSession> session;
        std::shared_ptr<StepsOnDisk> steps;
        QList<Where> units;      ///< A page by its UUID, see pages
        QStringList pages;
        int next = 0;
        int changed = 0;
        int formulas = 0;
        int look = 0;
        int job = 0;
        bool isBusy = false;
    };
    void beginAll(Kind kind);
    void nextUnit();
    void unitIsDone(const std::optional<UndoAction>& action);
    void endRun();

    void looked(int number, const QString& failure);
    void followSession();
    /// Calculates away from this thread, and calls @p then here
    void tidyElsewhere(const InkRemake::Ink& ink, int strength, std::function<void(QVector<QVector<QPointF>>)> then);

    AppState* m_app;
    Ocr* m_ocr;
    std::optional<Try> m_try;
    std::optional<Run> m_run;
    struct Last {
        QPointer<DocumentViewport> view;
        quint64 state = 0;
        int page = -1;
    };
    std::optional<Last> m_last;
    QPointer<DocumentSession> m_followed;
    QTimer m_later;              ///< While the pen is down
    bool m_isChanging = false;   ///< It is me
    int m_jobs = 0;

    friend class RemakeTests;
};
