#pragma once

// ============================================================================
// QuickWords - `Words` in QML: text that is being written, and how it looks (beta1 4.3, 4.4)
// ============================================================================
// For the bar with its buttons, and the sheet for fonts and colours. That sheet has three
// uses: for what is typed or marked ("typing"), for all of a box ("box"), and for boxes that
// come ("new"). lookOf() and change() take which of them is meant.
//
// It also sees to it that the line one writes in can be seen: above the keyboard on the
// screen and next to the bar. On a phone the page comes closer for that, and goes back.
// ============================================================================

#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QStringList>
#include <QVariantAnimation>
#include <QVariantMap>

class AppState;
class CanvasItem;
class DocumentViewport;
class FormFactor;
class Talk;
class TextBoxObject;
class WordEditor;

class QuickWords final : public QObject
{
    Q_OBJECT
    /// Text is being written.
    Q_PROPERTY(bool on READ isOn NOTIFY onChanged)
    /// Only words: a box with something that can't be shown while it is changed, like a table
    Q_PROPERTY(bool plain READ isPlain NOTIFY onChanged)
    /// A note in its card: it has only the looks that Markdown can keep.
    Q_PROPERTY(bool note READ isNote NOTIFY onChanged)
    /// `bold`, `italic`, `underline`, `strike`, `link`, `heading` (0 to 6), `list` ("", "points",
    /// "numbers", "boxes"), `align` ("left", "center", "right"), `font` ("": the system's),
    /// `size`, `color`, `background` ("": none), `marked` (something is), `formula` (one is
    /// written), `latex`, `own` (on a line of its own), `place` (nextPlace() has one to go to)
    Q_PROPERTY(QVariantMap look READ typingLook NOTIFY lookChanged)
    /// The box, in the window
    Q_PROPERTY(QRectF box READ box NOTIFY moved)
    /// The cursor, in the window
    Q_PROPERTY(QRectF caret READ caret NOTIFY moved)
    /// Between these two the line one writes in can be seen, in the window.
    Q_PROPERTY(qreal upper READ upper WRITE setUpper NOTIFY roomChanged)
    Q_PROPERTY(qreal lower READ lower WRITE setLower NOTIFY roomChanged)
    Q_PROPERTY(QStringList fonts READ fonts NOTIFY fontsChanged)
    Q_PROPERTY(QVariantList handFonts READ handFonts NOTIFY fontsChanged)  ///< To choose from, as [setting, name]; empty if there is only ours
    Q_PROPERTY(QVariantList sizes READ sizes CONSTANT)

public:
    QuickWords(AppState* app, FormFactor* form, Talk* talk, QObject* parent);

    /// Its canvas is one that can be written on.
    void add(CanvasItem* canvas);

    bool isOn() const { return !m_editor.isNull(); }
    bool isPlain() const;
    bool isNote() const;
    QVariantMap typingLook() const { return lookOf(QStringLiteral("typing")); }
    QRectF box() const;
    QRectF caret() const;
    qreal upper() const { return m_upper; }
    void setUpper(qreal y);
    qreal lower() const { return m_lower; }
    void setLower(qreal y);
    QStringList fonts() const;
    QVariantList handFonts() const;
    QVariantList sizes() const;

    /// @p of: "typing", "box" (also `opacity`, 0 to 1, and `border`) or "new"
    Q_INVOKABLE QVariantMap lookOf(const QString& of) const;
    /// "new" also has `lines`: on those of the paper, if it has any. Its size then fits them
    /// until somebody chooses one.
    /// @p what: a name from lookOf()
    Q_INVOKABLE void change(const QString& of, const QString& what, const QVariant& value);
    /// Asks for an address or a page. An empty answer takes the link away.
    Q_INVOKABLE void askForLink();
    /// For the clipboard: a link to what is selected, for text in this notebook
    Q_INVOKABLE void copyPlace();
    Q_INVOKABLE void done();
    /// An action of the group "Text", or `copy`, `cut`, `paste`, `all`, `redo`
    Q_INVOKABLE void run(const QString& what);
    /// Into the formula. The cursor goes where "|" is.
    Q_INVOKABLE void write(const QString& latex);
    /// To what is still empty in the formula, or out of the braces around the cursor
    Q_INVOKABLE void nextPlace();
    /// Those actions, with their keys
    static void registerActions();

signals:
    void fontsChanged();
    void onChanged();
    void lookChanged();
    void moved();
    void roomChanged();

private:
    void follow();
    void lookForLine();
    void comeCloser();
    void goBack();
    void glideTo(qreal zoom, const QPointF& pan);
    DocumentViewport* view() const;
    const TextBoxObject* selectedBox() const;
    QColor seen(const QColor& color) const;

    AppState* m_app;
    FormFactor* m_form;
    Talk* m_talk;
    QPointer<WordEditor> m_editor;       ///< Null: nothing is being written
    QPointer<CanvasItem> m_canvas;
    qreal m_upper = 0.0;
    qreal m_lower = 0.0;

    /// Where the page was before it came closer, or was moved for the line one writes in
    struct Before {
        qreal zoom = 0.0;
        QPointF pan;
        qreal closer = 0.0;              ///< The zoom it got
        int fit = 0;
    };
    Before m_before;
    QPointF m_put;                       ///< Where it was moved to for that

    QVariantAnimation m_glide;
    qreal m_fromZoom = 1.0, m_toZoom = 1.0;
    QPointF m_fromPan, m_toPan;
};
