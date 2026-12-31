#pragma once

// ============================================================================
// NoteText - the text of a note in its card (beta1 5.3)
// ============================================================================
// Markdown with formulas, drawn by the same code as text on a page, so nothing jumps when
// one begins to write: the word editor then lies in this item and draws instead.
//
// The picture is as sharp as the pixels it is shown on. While a card is zoomed with its page
// the old one is stretched, and new ones are made afterwards, a few at a time.
// ============================================================================

#include "../../objects/TextBoxObject.h"

#include <QColor>
#include <QImage>
#include <QQuickItem>
#include <QString>

class NoteText : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY textChanged)  ///< Markdown
    /// Of its letters, in units of the item
    Q_PROPERTY(qreal size READ size WRITE setSize NOTIFY lookChanged)
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY lookChanged)
    /// Text is written in it now.
    Q_PROPERTY(bool writing READ isWriting NOTIFY writingChanged)

public:
    explicit NoteText(QQuickItem* parent = nullptr);
    ~NoteText() override;

    QString text() const { return m_text; }
    void setText(const QString& text);
    qreal size() const { return m_size; }
    void setSize(qreal size);
    QColor color() const { return m_color; }
    void setColor(const QColor& color);

    /// The editor lies in it, and needs so much room. 0: it is gone.
    void setWriting(qreal height);
    bool isWriting() const { return m_writing; }

    /// How the editor should show the same text
    TextBase base() const;
    /// Null: there is something in it that can only be changed as Markdown.
    StyledText styled() const { return m_box.asStyled(); }
    /// The paragraph whose box to tick is there, or -1
    int boxAt(const QPointF& at) const;
    QString linkAt(const QPointF& at) const;

    /// All cards were zoomed, or are in another place: soon their pictures have to fit again.
    static void redrawSoon();

signals:
    void textChanged();
    void lookChanged();
    void writingChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData* data) override;
    void geometryChange(const QRectF& now, const QRectF& before) override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;

private:
    class Painters;
    void layOut();
    /// Pixels for one unit
    qreal scaleNow() const;
    /// True if there was something to do
    bool draw();
    void later();

    QString m_text;
    qreal m_size = 15.0;
    QColor m_color = Qt::black;
    bool m_writing = false;
    TextBoxObject m_box;
    QImage m_image;
    QRectF m_part;             ///< What of the item is in the picture
    qreal m_drawnAt = 0.0;     ///< With this many pixels for a unit
    bool m_stale = true;
    bool m_upload = false;
};
