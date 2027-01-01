#pragma once

// ============================================================================
// QuickInk - `Ink` in QML: words that are selected in handwriting or a PDF (2.0.0, OCR 2.5)
// ============================================================================
// The two handles below what is selected, and the card in which one types what a line of
// handwriting really says. The text goes into the strokes, see InkCorrection.
// ============================================================================

#include "../../core/DocumentViewport.h"

#include <QObject>
#include <QPointer>
#include <QRectF>
#include <QVariantList>

class AppState;

class QuickInk final : public QObject
{
    Q_OBJECT
    /// Two points in the window, below the first and the last word. Empty: nothing is selected
    Q_PROPERTY(QVariantList ends READ ends NOTIFY endsChanged)
    /// One of them is being pulled.
    Q_PROPERTY(bool pulling READ isPulling WRITE setPulling NOTIFY endsChanged)
    /// The card for a line
    Q_PROPERTY(bool open READ isOpen NOTIFY openChanged)
    Q_PROPERTY(QString text READ text NOTIFY openChanged)     ///< What was read
    Q_PROPERTY(QRectF line READ line NOTIFY lineMoved)        ///< In the window
    Q_PROPERTY(qreal lifted READ lifted NOTIFY lineMoved)     ///< It is that much higher now, for the keyboard

public:
    /// Somebody else would have read it in another way, or the engine wasn't sure
    static constexpr double kUnsure = 0.6;

    QuickInk(AppState* app, QObject* parent);

    QVariantList ends() const { return m_ends; }
    bool isPulling() const { return m_pulling; }
    void setPulling(bool pulling);
    bool isOpen() const { return m_view != nullptr; }
    QString text() const { return m_line.line.line.text(); }
    QRectF line() const { return m_place; }
    qreal lifted() const { return m_lifted; }

    /// A handle is at this point of the window now.
    Q_INVOKABLE void pull(bool last, qreal x, qreal y);
    /// Opens the card for the line that is selected.
    void correct();
    /// The card closes. @p text is what the line says.
    Q_INVOKABLE void done(const QString& text);
    Q_INVOKABLE void cancel();
    /// What the word at the cursor may be, as {from, length, words}. Empty: nothing else is known
    Q_INVOKABLE QVariantMap choices(const QString& text, int cursor) const;
    /// Where @p text has words that weren't read for sure, as {from, length}
    Q_INVOKABLE QVariantList unsure(const QString& text) const;
    /// The page moves up by that much in all, so that the line stays above the keyboard.
    Q_INVOKABLE void lift(qreal by);

    /// The view has moved, or something else is selected. @p canvas: where it is in the window
    void look(const QPointF& canvas);

signals:
    void endsChanged();
    void openChanged();
    void lineMoved();
    /// A tool is used on the page: the card takes what was typed, and closes.
    void finish();
    void corrected();

private:
    void close();
    const InkWord* wordFor(const QString& text, int index, int count) const;

    AppState* m_app;
    QPointF m_canvas;
    QVariantList m_ends;
    bool m_pulling = false;
    QPointer<DocumentViewport> m_view;   ///< Of the card
    DocumentViewport::InkPlace m_line;
    QRectF m_place;
    qreal m_lifted = 0;
};
