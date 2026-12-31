#pragma once

// ============================================================================
// FormulaPicture - a formula in QML (beta1 4.8)
// ============================================================================
// On buttons, and as it will look while it is written. As large as the formula is, or
// smaller if it is given less width.
// ============================================================================

#include <QColor>
#include <QQuickPaintedItem>
#include <QString>

class FormulaPicture : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(QString latex READ latex WRITE setLatex NOTIFY changed)
    Q_PROPERTY(bool own READ isOwn WRITE setOwn NOTIFY changed)
    /// Of its letters, in pixels
    Q_PROPERTY(qreal size READ size WRITE setSize NOTIFY changed)
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY changed)
    /// It could be read.
    Q_PROPERTY(bool good READ isGood NOTIFY changed)

public:
    explicit FormulaPicture(QQuickItem* parent = nullptr);

    QString latex() const { return m_latex; }
    void setLatex(const QString& latex);
    bool isOwn() const { return m_own; }
    void setOwn(bool own);
    qreal size() const { return m_size; }
    void setSize(qreal size);
    QColor color() const { return m_color; }
    void setColor(const QColor& color);
    bool isGood() const;

    void paint(QPainter* painter) override;

signals:
    void changed();

private:
    void follow();

    QString m_latex;
    bool m_own = false;
    qreal m_size = 18.0;
    QColor m_color = Qt::black;
};
