#pragma once

// ============================================================================
// Formula - LaTeX as shapes (beta1 4.8)
// ============================================================================
// MicroTeX (thirdparty/microtex) arranges the signs, and here they become outlines, which
// are drawn at any size, on a page as well as in a PDF. Each formula is made once and kept.
// Usable on any thread.
//
// A formula may come from somebody else's notebook: what is too long or too deep counts as
// one that can't be read.
// ============================================================================

#include <QColor>
#include <QList>
#include <QPainterPath>
#include <QString>

#include <memory>

class QPainter;

class Formula
{
public:
    struct Shape {
        QPainterPath path;
        QColor color;            ///< Invalid: that of the text
    };

    /// @p own: on a line of its own, where sums and fractions are larger. Never null.
    static std::shared_ptr<const Formula> of(const QString& latex, bool own);

    /// It could be read.
    bool isGood() const { return m_good; }

    // For text of 1 px, all from the left end of the base line
    qreal width() const { return m_width; }
    qreal height() const { return m_height; }    ///< Above the base line
    qreal depth() const { return m_depth; }      ///< Below it
    const QList<Shape>& shapes() const { return m_shapes; }

    void draw(QPainter& painter, const QPointF& baseline, qreal size, const QColor& color) const;

private:
    void make(const QString& latex, bool own);

    QList<Shape> m_shapes;
    qreal m_width = 0.0, m_height = 0.0, m_depth = 0.0;
    bool m_good = false;
};
