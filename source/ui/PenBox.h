#ifndef PENBOX_H
#define PENBOX_H

#include <QColor>
#include <QElapsedTimer>
#include <optional>
#include <QPointF>
#include <QVector>
#include <QWidget>

class QAbstractButton;
class QScrollArea;
class QTimer;
class QToolButton;
class QVariantAnimation;
class QVBoxLayout;

struct PenBoxPreset {
    enum class Kind { Pen, Lasso, Eraser, Image, Link, Text };
    QColor color;
    qreal thickness = 2.0;
    qreal minimumWidth = 0.3;
    int pressure = 100;
    bool straightLine = false;
    Kind kind = Kind::Pen;
    int eraserMode = 0;
    bool createObject = false;
};

/// A window-wide overlay, independent of whichever notebook is active.
class PenBox : public QWidget {
    Q_OBJECT

public:
    explicit PenBox(QWidget* canvas);
    void addPreset(const PenBoxPreset& preset);
    void setDarkMode(bool darkMode);
    void setCurrentPreset(const std::optional<PenBoxPreset>& preset);
    bool hasPresetAt(const QPoint& globalPos) const;

signals:
    void saveCurrentToolRequested();
    void presetActivated(const PenBoxPreset& preset);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    enum class Dock { Free, TopLeft, TopRight, BottomLeft, BottomRight, Left, Top, Right, Bottom };
    void setExpanded(bool expanded);
    void updatePresentation();
    void rebuildPresets();
    void updateHandleIcon();
    void updatePresetSelection();
    void openPresetMenu(QAbstractButton* chip, const QPoint& globalPos, bool openedWhileHeld = false);
    void beginPresetPress(QAbstractButton* chip, QPoint pos);
    void movePresetPress(QPoint pos);
    void endPresetPress(QPoint pos);
    void startPresetDrag();
    bool presetPointerEvent(QAbstractButton* chip, QEvent* event);
    void previewPresetInsertion();
    void animatePresetGap(int gap);
    void finishPresetDrag(bool insert = false);
    void savePresets() const;
    void savePlacement() const;
    void resizeToFit();
    QRect movementRange() const;
    QPoint bounded(QPoint position) const;
    void rememberPosition();
    void place();
    void snapNearEdge();

    QToolButton* m_handle = nullptr;
    QToolButton* m_add = nullptr;
    QScrollArea* m_scroller = nullptr;
    QVBoxLayout* m_presetsLayout = nullptr;
    QVector<PenBoxPreset> m_presets;
    QVector<QAbstractButton*> m_presetButtons;
    std::optional<PenBoxPreset> m_currentPreset;
    int m_preferredPreset = -1; // Disambiguate duplicate presets without outlining both.
    QTimer* m_contextTimer = nullptr;
    QElapsedTimer m_presetHold;
    QAbstractButton* m_touchPreset = nullptr;
    int m_presetTouchId = -1;
    bool m_touchScrolling = false;
    int m_touchScrollY = 0;
    QTimer* m_scrollTimer = nullptr;
    QAbstractButton* m_pressedPreset = nullptr;
    QVariantAnimation* m_gapAnimation = nullptr;
    struct RowShift { QAbstractButton* button; int fromY; int toY; };
    QVector<RowShift> m_rowShifts;
    int m_draggedIndex = -1;
    int m_insertionGap = -1;
    int m_grabOffsetY = 0;
    QPoint m_presetPress;
    QPoint m_presetPointer;
    QPointF m_position {1, 1}; // Relative position within the legal drag range.
    Dock m_dock = Dock::BottomRight;
    bool m_expanded = false;
    bool m_darkMode = false;
    bool m_pressed = false;
    bool m_dragging = false;
    QPoint m_pressGlobal;
    QPoint m_pressOrigin;
};

#endif // PENBOX_H
