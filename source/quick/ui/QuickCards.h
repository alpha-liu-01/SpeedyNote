#pragma once

// ============================================================================
// QuickCards - `App.cards` in QML: annotations, open and beside the page (beta1 Phase 5)
// ============================================================================
// An annotation is a sign or a highlight with a list of things: notes, links, places. With
// one of them, a tap goes straight to it; with several, or with a note, the card opens. That
// one lies in the window, next to its sign, until one goes on.
//
// A pinned card stays beside the page, at the height of what it is about. All of those lie on
// the "desk": an item that is where the pages are, so they are placed in units of the canvas,
// and moving or zooming the page moves one item. Only pages that are in view are looked at.
//
// Each pane has its own; a card is open only in the one in use.
//
// This also asks for places on the page: where a new note belongs, or what a link leads to.
// ============================================================================

#include "SteadyList.h"
#include "../../core/Annotations.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QRectF>
#include <QSet>
#include <QTimer>
#include <QVariantAnimation>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <optional>

class AppState;
class AppWindow;
class CanvasItem;
class CanvasWordEditor;
class DocumentSession;
class DocumentViewport;
class FormFactor;
class NoteText;
class Pane;
class Talk;
class WordEditor;
struct DocumentChange;

class QuickCards final : public QObject
{
    Q_OBJECT
    // All places here are on the canvas, in pixels: that item may lie anywhere in the window.
    Q_PROPERTY(QQuickItem* canvas READ canvas NOTIFY canvasChanged)

    // ----- The one that is open -----
    Q_PROPERTY(bool open READ isOpen NOTIFY cardChanged)
    /// `id`, `words` (what is marked, or a name), `named` (the user wrote them), `color`, `marked`
    /// (it is a highlight), `pinned`, `isNew` (there is no sign yet), `things` (see below)
    Q_PROPERTY(QVariantMap card READ card NOTIFY cardChanged)
    /// The sign it belongs to
    Q_PROPERTY(QRectF sign READ sign NOTIFY moved)
    /// Instead of the pinned one that was tapped, which was there. Else empty
    Q_PROPERTY(QRectF from READ from NOTIFY cardChanged)
    /// Which of its things is written in, or -1; `things.length` for one that comes.
    Q_PROPERTY(int writing READ writing NOTIFY writingChanged)

    // ----- Beside the pages -----
    /// The pinned ones: `id`, `x`, `y`, `folded`, `measured` (setHeight() is wanted), `card` (as above)
    Q_PROPERTY(QAbstractListModel* pinned READ pinned CONSTANT)
    /// Where the desk is, and how large
    Q_PROPERTY(QPointF desk READ desk NOTIFY moved)
    Q_PROPERTY(qreal zoom READ zoom NOTIFY moved)
    Q_PROPERTY(qreal cardWidth READ cardWidth CONSTANT)

    // ----- A place that is wanted -----
    /// What for. Empty: none is.
    Q_PROPERTY(QString wanted READ wanted NOTIFY wantedChanged)
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY backChanged)
    /// A place one has come to. Empty after a moment
    Q_PROPERTY(QRectF arrived READ arrived NOTIFY moved)

public:
    // Each of `things`: `index` (in the list), `kind` ("note", "link", "place", "other"),
    // `text` (Markdown; or what a link or place says), `address` (of a link), `gone`
    // (the file or page isn't there), `title` (of a note, if it says something new)

    QuickCards(AppWindow* window, Pane* pane, AppState* app, FormFactor* form, Talk* talk, QObject* parent);
    ~QuickCards() override;

    /// The tab with this canvas is on the side of this pane now.
    void add(CanvasItem* canvas);
    void remove(CanvasItem* canvas);
    static void registerActions();

    QQuickItem* canvas() const;
    bool isOpen() const { return m_open; }
    QVariantMap card() const { return m_card; }
    QRectF sign() const;
    QRectF from() const { return m_from; }
    int writing() const { return m_writing.index; }
    QAbstractListModel* pinned() { return &m_pinned; }
    QPointF desk() const;
    qreal zoom() const;
    static qreal cardWidth();
    QString wanted() const { return m_wanted; }
    bool canGoBack() const { return !m_back.isEmpty(); }
    QRectF arrived() const;

    // ===== Opening =====

    /// The selected one
    Q_INVOKABLE void openSelected();
    /// A pinned one was tapped; @p at: where it is
    Q_INVOKABLE void openPinned(const QString& id, const QRectF& at);
    /// By key: the first, second or third thing of the open one, or of the selected one
    void openThing(int number);
    Q_INVOKABLE void close();
    /// A note for the words that are selected, or where one taps next
    Q_INVOKABLE void newNote();
    Q_INVOKABLE void highlight();
    Q_INVOKABLE void stopWaiting();
    /// The one at this place of a page or canvas
    void openAt(int page, const QRectF& at);

    // ===== What is in it. @p id: a pinned one; empty: the one that is open =====

    Q_INVOKABLE void go(const QString& id, int index);
    Q_INVOKABLE void addLink();
    Q_INVOKABLE void addPlace();
    Q_INVOKABLE void remove(int index);
    /// The link's address, or the title of a note
    Q_INVOKABLE void change(int index);
    Q_INVOKABLE void rename();
    /// On the page, for what the menu there does: colour, style, size, place
    Q_INVOKABLE void select();
    Q_INVOKABLE void pin(bool on);
    Q_INVOKABLE void unpin(const QString& id);
    /// On a canvas without edges, by so many pixels
    Q_INVOKABLE void movePinned(const QString& id, qreal dx, qreal dy);
    /// All of it, with its highlight
    Q_INVOKABLE void erase();
    Q_INVOKABLE void copyWords();
    Q_INVOKABLE void recolor(const QColor& color);

    /// Begins to write in the note, where @p at is in @p text. @p index as of `writing`.
    Q_INVOKABLE void write(int index, QQuickItem* text, const QPointF& at);
    /// Tapped: ticks a box, follows a link. @return false if there is neither.
    Q_INVOKABLE bool touch(const QString& id, int index, QQuickItem* text, const QPointF& at);

    /// Pinned ones say how high they are with all that is in them.
    Q_INVOKABLE void setHeight(const QString& id, qreal height);

    Q_INVOKABLE void goBack();

    /// Its canvas is about to be deleted.
    void leave(const CanvasItem* canvas);

signals:
    void canvasChanged();
    void cardChanged();
    void writingChanged();
    void wantedChanged();
    void backChanged();
    /// Once per frame at most
    void moved();
    /// The user wants to write a note into the card that has just opened.
    void writeNow(int index);

private:
    friend class NotebookPageTests;
    using Where = Annotations::Where;

    DocumentViewport* view() const;
    DocumentSession* session() const;
    Document* notebook() const;
    void useView();
    void follow();
    void changed(const DocumentChange& change);

    // ----- Taps -----
    bool wantsPress(const QPointF& pos) const;
    bool tapped(const QPointF& pos, bool finger);
    void hovered(const QPointF& scenePos);
    void placeChosen(const QPointF& pos);
    void waitForPlace(const QString& what, std::function<void(const QPointF& docPoint, LinkObject* there)> then);

    // ----- The open card -----
    std::optional<Where> whereOf(const LinkObject& link) const;
    void openCard(const Where& where, const QRectF& from = {});
    void openNew(const QPointF& docPoint);
    void read();
    QVariantMap describe(const LinkObject& link) const;
    /// The one with this id among the pinned, or the open one
    Where whereOf(const QString& id) const;
    /// Attaches @p thing; makes the sign first, if there is none yet.
    void attach(const LinkSlot& thing, const QVector<UndoAction::ChangedNote>& notes = {});
    void askForAddress(const QString& now, std::function<void(const QString& address)> then);

    // ----- Writing -----
    void keepWords();
    void endWords();
    QString words() const;

    // ----- The desk -----
    void look(bool again);
    void stack();
    void lookForPinned();
    void applyBeside();
    void showPinned(const QString& id);

    // ----- There and back -----
    struct Spot {
        QString page;
        QPointF at;       ///< The corner of the view, on the page or canvas
        qreal zoom = 1.0;
        Where card;       ///< That was open
        QString name;
    };
    Spot spot() const;
    void goTo(const Annotations::Target& to);

    AppWindow* m_window;
    Pane* m_pane;
    AppState* m_app;
    FormFactor* m_form;
    Talk* m_talk;
    QPointer<CanvasItem> m_canvas;
    QPointer<DocumentSession> m_session;
    QMetaObject::Connection m_following;

    bool m_open = false;
    Where m_where;                 ///< Null while the sign is new
    QPointF m_newAt;               ///< For that: on the canvas
    QVariantMap m_card;
    QRectF m_from;
    Where m_closed;                ///< By the last press, which a tap may come of

    struct Writing {
        int index = -1;
        QString note;              ///< Empty: it has no file yet
        QPointer<NoteText> text;
        QMetaObject::Connection look;
        QByteArray before;         ///< What was in the file. Null: there was none
        QString asItWas;           ///< Markdown, as the editor would write it
        bool plain = false;
        bool ends = false;
        bool goesOn = false;       ///< The card is for something else then, also without a sign
    } m_writing;
    QTimer m_keepSoon;

    struct Pin {
        Where where;
        QVariantMap card;
        QRectF at;                 ///< Its sign or highlight, on the canvas
        QPointF pinnedAt;
        QRectF page;               ///< On the canvas; null without edges
        bool left = false;
        int index = -1;            ///< Of the page
    };
    QHash<QString, QList<Pin>> m_pinsOf;       ///< By page or tile
    QList<QString> m_seen;                     ///< Pages or tiles in view, that were looked at
    QSet<QString> m_stale;
    bool m_waiting = false;                    ///< For one that is still being loaded
    QHash<QString, qreal> m_heights;
    SteadyMaps m_pinned;
    QPointF m_deskAt;                          ///< Its corner, on the canvas
    QVariantAnimation m_aside;
    QTimer m_lookSoon, m_stackSoon, m_again;
    bool m_hasPinned = false;                  ///< Somewhere in the notebook

    QString m_wanted;
    std::function<void(const QPointF&, LinkObject*)> m_then;
    QTimer m_hover;
    Where m_hovers;
    QList<Spot> m_back;
    struct Arrived {
        QRectF at;                 ///< On the canvas
        QTimer over;
    } m_arrived;
};
