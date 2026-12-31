#pragma once

// ============================================================================
// WheelGlide - lists and sheets follow the mouse wheel
// ============================================================================
// Qt gives a list a small push for each notch of the wheel, and the next notch replaces it:
// however fast one turns, the list never gets faster. Here each notch adds its own distance,
// as in a browser, and the list glides there.
//
// Sees the wheel before every Flickable of the app, so none of them needs anything for it.
// Touchpads and phones, which say themselves where the content goes, stay with Qt.
// ============================================================================

#include <QObject>
#include <QPointer>
#include <QVariantAnimation>

class QQuickFlickable;
class QWheelEvent;

class WheelGlide : public QObject
{
    Q_OBJECT

public:
    explicit WheelGlide(QObject* parent = nullptr);

    /// How far a notch goes, with the system's setting for lines
    static qreal notch();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool turn(QQuickFlickable* list, const QWheelEvent& wheel);
    void step(qreal part);

    QPointer<QQuickFlickable> m_list;
    QVariantAnimation m_glide;
    bool m_upright = true;
    qreal m_way = 0.0;   ///< What the glide is to do in all
    qreal m_done = 0.0;
};
