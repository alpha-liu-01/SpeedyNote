// ============================================================================
// FormulaPicture - Implementation
// ============================================================================

#include "FormulaPicture.h"

#include "../../text/Formula.h"

#include <QPainter>

#include <cmath>

FormulaPicture::FormulaPicture(QQuickItem* parent)
    : QQuickPaintedItem(parent)
{
    setAntialiasing(true);
}

void FormulaPicture::follow()
{
    const auto formula = Formula::of(m_latex, m_own);
    // With some room, as slanted letters reach beyond their width
    setImplicitSize(std::ceil((formula->width() + 0.2) * m_size), std::ceil((formula->height() + formula->depth() + 0.1) * m_size));
    update();
    emit changed();
}

void FormulaPicture::setLatex(const QString& latex)
{
    if (m_latex != latex) {
        m_latex = latex;
        follow();
    }
}

void FormulaPicture::setOwn(bool own)
{
    if (m_own != own) {
        m_own = own;
        follow();
    }
}

void FormulaPicture::setSize(qreal size)
{
    if (m_size != size) {
        m_size = size;
        follow();
    }
}

void FormulaPicture::setColor(const QColor& color)
{
    if (m_color != color) {
        m_color = color;
        update();
        emit changed();
    }
}

bool FormulaPicture::isGood() const { return Formula::of(m_latex, m_own)->isGood(); }

void FormulaPicture::paint(QPainter* painter)
{
    const auto formula = Formula::of(m_latex, m_own);
    const qreal wide = (formula->width() + 0.2) * m_size, high = (formula->height() + formula->depth() + 0.1) * m_size;
    if (!formula->isGood() || wide <= 0 || high <= 0) {
        return;
    }
    const qreal less = qMin(1.0, qMin(width() / wide, height() / high));
    const QPointF from((width() - formula->width() * m_size * less) / 2,
                       (height() - (formula->height() + formula->depth()) * m_size * less) / 2);
    formula->draw(*painter, from + QPointF(0, formula->height() * m_size * less), m_size * less, m_color);
}
