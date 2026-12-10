#include "PenBox.h"
#include "../compat/qt_compat.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include "../core/DocumentViewport.h"
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QToolButton>
#include <QTimer>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QtMath>
#include <cmath>

namespace {
constexpr int kBallSize = 42;
constexpr int kPanelWidth = 66;
constexpr int kRowHeight = 30;
constexpr int kMaxListHeight = 6 * kRowHeight;
constexpr int kInset = 10;
constexpr int kSnapDistance = 34;
constexpr int kCenterSnapDistance = 24;
constexpr int kPresetHoldMs = 450;
constexpr int kPresetContextMs = 1000;
constexpr int kScrollEdge = 12;
constexpr int kGapAnimationMs = 150;

QIcon themedIcon(const QString& base, bool dark)
{
    return QIcon(QStringLiteral(":/resources/icons/%1%2.png")
        .arg(base, dark ? QStringLiteral("_reversed") : QString()));
}

QIcon inkIcon(const QString& base, const QColor& color, bool dark)
{
    if (!color.isValid()) return themedIcon(base, dark);
    // Tint the original alpha mask, not a small raster sampled from the UI.
    // Add a contrasting halo only for colors close to the panel background.
    QPixmap tint(QStringLiteral(":/resources/icons/%1.png").arg(base));
    const QPixmap original = tint;
    const auto colorWithMask = [&original](const QColor& fill) {
        QPixmap result = original;
        QPainter p(&result);
        p.setCompositionMode(QPainter::CompositionMode_SourceIn);
        p.fillRect(result.rect(), fill);
        return result;
    };
    tint = colorWithMask(color);
    const int luma = qGray(color.rgb());
    if (dark ? luma < 105 : luma > 192) {
        const auto halo = colorWithMask(dark ? QColor("#b0bacf") : QColor("#565f73"));
        QPixmap edged(original.size());
        edged.fill(Qt::transparent);
        QPainter p(&edged);
        const int d = qMax(1, original.width() / 29);
        const QPoint offsets[] = {{-d, 0}, {d, 0}, {0, -d}, {0, d}};
        for (const auto& offset : offsets) p.drawPixmap(offset, halo);
        p.drawPixmap(0, 0, tint);
        p.end();
        tint = edged;
    }
    return QIcon(tint);
}

// The release that ends a long press must not activate the remove action.
class PresetMenu final : public QMenu {
public:
    explicit PresetMenu(QWidget* parent) : QMenu(parent) {}

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        m_pressedInMenu = true;
        QMenu::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (!m_pressedInMenu) {
            event->accept();
            return;
        }
        m_pressedInMenu = false;
        QMenu::mouseReleaseEvent(event);
    }

private:
    bool m_pressedInMenu = false;
};

class RoundHeaderButton final : public QToolButton {
public:
    explicit RoundHeaderButton(QWidget* parent) : QToolButton(parent) {}

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool dark = property("penBoxDark").toBool();
        const int diameter = qMin(width(), height()) - 2;
        const QPointF center(width() / 2.0, height() / 2.0);
        if (underMouse() || isDown() || hasFocus()) {
            p.setPen(Qt::NoPen);
            p.setBrush(isDown() ? (dark ? QColor("#515b72") : QColor("#d1dff6"))
                               : (dark ? QColor("#41495d") : QColor("#e2ebfa")));
            p.drawEllipse(center, diameter / 2.0, diameter / 2.0);
        }
        const auto size = iconSize();
        icon().paint(&p, QRect((width() - size.width()) / 2, (height() - size.height()) / 2,
                              size.width(), size.height()));
    }
};

QString widthLabel(qreal width)
{
    return QStringLiteral("%1 pt").arg(QLocale().toString(width, 'f', 1));
}

using Kind = PenBoxPreset::Kind;
constexpr const char* kKindKeys[] = {"pen", "lasso", "eraser", "image", "link", "text"};

bool eraserHasSize(const PenBoxPreset& preset)
{
    return DocumentViewport::eraserModeUsesDisc(static_cast<DocumentViewport::EraserMode>(preset.eraserMode));
}

QString presetIconName(const PenBoxPreset& preset)
{
    switch (preset.kind) {
    case Kind::Pen: return preset.straightLine ? QStringLiteral("straightLine") : QStringLiteral("pen");
    case Kind::Lasso: return QStringLiteral("rope");
    case Kind::Eraser: {
        static const char* const icons[] = {"eraser", "eraser_partial", "rope", "rope_partial"};
        return QString::fromLatin1(icons[qBound(0, preset.eraserMode, 3)]);
    }
    case Kind::Image: return QStringLiteral("objectinsert");
    case Kind::Link: return QStringLiteral("linkicon");
    case Kind::Text: return QStringLiteral("text");
    }
    return QStringLiteral("pen");
}

bool normalizePreset(PenBoxPreset& preset)
{
    if (preset.kind == Kind::Eraser) {
        if (preset.eraserMode < 0 || preset.eraserMode > 3 || !std::isfinite(preset.thickness)) return false;
        preset.thickness = qBound(DocumentViewport::ERASER_MIN_SIZE_DOC_UNITS, preset.thickness,
                                  DocumentViewport::ERASER_MAX_SIZE_DOC_UNITS);
        return true;
    }
    if (preset.kind != Kind::Pen) return true;
    if (!preset.color.isValid() || !std::isfinite(preset.thickness) || !std::isfinite(preset.minimumWidth))
        return false;
    preset.thickness = qBound(0.5, preset.thickness, 50.0);
    preset.minimumWidth = qBound(0.0, preset.minimumWidth, preset.thickness);
    preset.pressure = qBound(50, preset.pressure, 200);
    return true;
}

bool samePreset(const PenBoxPreset& a, const PenBoxPreset& b)
{
    if (a.kind != b.kind) return false;
    if (a.kind == Kind::Eraser)
        return a.eraserMode == b.eraserMode && (!eraserHasSize(a) || qFuzzyCompare(a.thickness, b.thickness));
    if (a.kind == Kind::Lasso) return true;
    if (a.kind != Kind::Pen) return a.createObject == b.createObject;
    return a.color.isValid() && b.color.isValid() && a.color.rgba() == b.color.rgba()
        && qFuzzyCompare(a.thickness, b.thickness) && qFuzzyCompare(1 + a.minimumWidth, 1 + b.minimumWidth)
        && a.pressure == b.pressure && a.straightLine == b.straightLine;
}

class PresetChip final : public QAbstractButton {
public:
    PresetChip(const PenBoxPreset& preset, bool dark, QWidget* parent)
        : QAbstractButton(parent), m_preset(preset), m_dark(dark),
          m_icon(themedIcon(presetIconName(preset), dark))
    {
        setAttribute(Qt::WA_AcceptTouchEvents);
        setFixedHeight(kRowHeight);
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
    }

    void setSorting(bool sorting)
    {
        m_sorting = sorting;
        setCursor(sorting ? Qt::ClosedHandCursor : Qt::PointingHandCursor);
        update();
    }

protected:
    // The window checks the preset that is actually in use after applying it.
    void nextCheckState() override {}

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (m_sorting) {
            const QRectF card = QRectF(rect()).adjusted(3, 3, -3, -3);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 28));
            p.drawRoundedRect(card.translated(0, 1.5), 6, 6);
            p.setBrush(m_dark ? QColor("#4a5874") : QColor("#ccddf6"));
            p.drawRoundedRect(card, 6, 6);
        } else if (underMouse() || isDown() || hasFocus()) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_dark ? QColor(67, 73, 85) : QColor(227, 235, 250));
            p.drawRoundedRect(rect().adjusted(0, 1, -1, -2), 7, 7);
        }
        const qreal y = height() / 2.0;
        const bool hasSample = m_preset.kind == Kind::Pen
            || (m_preset.kind == Kind::Eraser && eraserHasSize(m_preset));
        const int iconLeft = hasSample ? 10 : (width() - 16) / 2;
        const QRectF capsule(iconLeft - 6, y - 9.5, 28, 19);
        if (isChecked())
            p.setPen(QPen(m_dark ? QColor("#a4bcf1") : QColor("#466699"), 1.4));
        else
            p.setPen(Qt::NoPen);
        p.setBrush(m_dark ? QColor(54, 60, 72) : QColor(233, 238, 248));
        p.drawRoundedRect(capsule, 9.5, 9.5);
        m_icon.paint(&p, QRect(iconLeft, qRound(y - 8), 16, 16));
        if (!hasSample) return;

        // One stroke sample: both the brush color and the thickness are
        // visible without a second badge or a numeric label.
        const qreal sampleX = width() - 11;
        const qreal radius = qBound(1.8, 1.35 + std::sqrt(m_preset.thickness) * 1.05, 7.0);
        const QColor edge = m_dark ? QColor(172, 183, 201, 165) : QColor(87, 97, 116, 140);
        if (m_preset.straightLine) {
            const QLineF line(sampleX - 4, y + 3, sampleX + 4, y - 3);
            p.setPen(QPen(edge, radius + 1.25, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(line);
            p.setPen(QPen(m_preset.color, radius, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(line);
        } else {
            p.setPen(QPen(edge, 0.8));
            p.setBrush(m_preset.kind == Kind::Pen ? m_preset.color : QColor(128, 128, 128));
            p.drawEllipse(QPointF(sampleX, y), radius, radius);
        }
    }

private:
    PenBoxPreset m_preset;
    bool m_dark;
    bool m_sorting = false;
    QIcon m_icon;
};
}

PenBox::PenBox(QWidget* canvas) : QWidget(canvas)
{
    setObjectName(QStringLiteral("penBox"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(2);
    auto* header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(2);
    m_handle = new RoundHeaderButton(this);
    m_handle->setObjectName(QStringLiteral("penBoxHandle"));
    m_handle->setAutoRaise(true);
    m_handle->setIconSize(QSize(18, 18));
    m_handle->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_handle->setFixedHeight(kBallSize - 8);
    m_handle->setCursor(Qt::OpenHandCursor);
    m_handle->installEventFilter(this);
    header->addWidget(m_handle, 1);
    connect(m_handle, &QToolButton::clicked, this, [this] { setExpanded(!m_expanded); });

    m_add = new RoundHeaderButton(this);
    m_add->setObjectName(QStringLiteral("penBoxAdd"));
    m_add->setFixedSize(26, kBallSize - 8);
    m_add->setCursor(Qt::PointingHandCursor);
    m_add->setIconSize(QSize(17, 17));
    m_add->setAutoRaise(true);
    m_add->setToolTip(tr("Save current tool to Pen Box"));
    m_add->setEnabled(false);
    m_add->setAccessibleName(m_add->toolTip());
    header->addWidget(m_add);
    connect(m_add, &QToolButton::clicked, this, &PenBox::saveCurrentToolRequested);
    layout->addLayout(header);

    m_scroller = new QScrollArea(this);
    m_scroller->setWidgetResizable(true);
    m_scroller->setFrameShape(QFrame::NoFrame);
    m_scroller->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* list = new QWidget(m_scroller);
    m_presetsLayout = new QVBoxLayout(list);
    m_presetsLayout->setContentsMargins(0, 0, 0, 0);
    m_presetsLayout->setSpacing(0);
    m_gapAnimation = new QVariantAnimation(this);
    m_gapAnimation->setDuration(kGapAnimationMs);
    m_gapAnimation->setStartValue(0.0);
    m_gapAnimation->setEndValue(1.0);
    m_gapAnimation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_gapAnimation, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        const qreal progress = value.toReal();
        for (const auto& shift : m_rowShifts) {
            auto* row = shift.button;
            row->move(row->x(), qRound(shift.fromY + (shift.toY - shift.fromY) * progress));
        }
    });
    m_contextTimer = new QTimer(this);
    m_contextTimer->setSingleShot(true);
    m_contextTimer->setTimerType(Qt::PreciseTimer);
    connect(m_contextTimer, &QTimer::timeout, this, [this] {
        auto* chip = m_pressedPreset;
        if (!chip || m_draggedIndex >= 0) return;
        const QPoint pos = m_presetPointer;
        finishPresetDrag();
        openPresetMenu(chip, pos, true);
    });
    m_scrollTimer = new QTimer(this);
    m_scrollTimer->setInterval(45);
    connect(m_scrollTimer, &QTimer::timeout, this, [this] {
        auto* view = m_scroller->viewport();
        const int y = view->mapFromGlobal(m_presetPointer).y();
        auto* scroll = m_scroller->verticalScrollBar();
        const int before = scroll->value();
        if (y < kScrollEdge) scroll->setValue(before - 10);
        else if (y >= view->height() - kScrollEdge) scroll->setValue(before + 10);
        if (scroll->value() == before) m_scrollTimer->stop();
        else previewPresetInsertion();
    });
    m_scroller->setWidget(list);
    // Let the rounded Pen Box supply the background. QScrollArea otherwise
    // fills its rectangular viewport and enables an opaque fill on the list
    // in setWidget(), which can paint over the panel's bottom corners.
    m_scroller->viewport()->setAutoFillBackground(false);
    list->setAutoFillBackground(false);
    layout->addWidget(m_scroller);

    QSettings settings;
    settings.beginGroup(QStringLiteral("penBox"));
    m_expanded = settings.value(QStringLiteral("expanded"), false).toBool();
    m_position = settings.value(QStringLiteral("position"), QPointF(1, 1)).toPointF();
    const int savedDock = settings.value(QStringLiteral("dock"), int(Dock::BottomRight)).toInt();
    if (savedDock >= int(Dock::Free) && savedDock <= int(Dock::Bottom))
        m_dock = static_cast<Dock>(savedDock);
    const int count = settings.beginReadArray(QStringLiteral("presets"));
    for (int i = 0; i < count; ++i) {
        settings.setArrayIndex(i);
        PenBoxPreset preset;
        const QString key = settings.value(QStringLiteral("kind"), QStringLiteral("pen")).toString();
        int kind = 0;
        while (kind < int(sizeof(kKindKeys) / sizeof(*kKindKeys)) && key != QLatin1String(kKindKeys[kind])) ++kind;
        if (kind == int(sizeof(kKindKeys) / sizeof(*kKindKeys))) continue;
        preset.kind = static_cast<Kind>(kind);
        preset.eraserMode = settings.value(QStringLiteral("eraserMode"), 0).toInt();
        preset.createObject = settings.value(QStringLiteral("createObject"), false).toBool();
        preset.color = settings.value(QStringLiteral("color")).value<QColor>();
        preset.thickness = settings.value(QStringLiteral("thickness"), preset.thickness).toReal();
        preset.minimumWidth = settings.value(QStringLiteral("minimumWidth"), preset.minimumWidth).toReal();
        preset.pressure = settings.value(QStringLiteral("pressure"), preset.pressure).toInt();
        preset.straightLine = settings.value(QStringLiteral("straightLine"), false).toBool();
        if (normalizePreset(preset)) m_presets.append(preset);
    }
    settings.endArray();
    canvas->installEventFilter(this);
    rebuildPresets();
    show();
    place();
}

bool PenBox::hasPresetAt(const QPoint& globalPos) const
{
    if (!isVisible()) return false;
    auto* hit = qobject_cast<QAbstractButton*>(childAt(mapFromGlobal(globalPos)));
    return hit && m_presetButtons.contains(hit);
}

void PenBox::addPreset(const PenBoxPreset& preset)
{
    PenBoxPreset entry = preset;
    if (!normalizePreset(entry)) return;
    if (m_preferredPreset >= 0) ++m_preferredPreset;
    m_presets.prepend(entry);
    savePresets();
    rebuildPresets();
}

void PenBox::savePresets() const
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("penBox"));
    settings.remove(QStringLiteral("presets"));
    settings.beginWriteArray(QStringLiteral("presets"), m_presets.size());
    for (int i = 0; i < m_presets.size(); ++i) {
        settings.setArrayIndex(i);
        const auto& entry = m_presets.at(i);
        settings.setValue(QStringLiteral("kind"), QString::fromLatin1(kKindKeys[int(entry.kind)]));
        if (entry.kind == Kind::Eraser) settings.setValue(QStringLiteral("eraserMode"), entry.eraserMode);
        if (entry.createObject) settings.setValue(QStringLiteral("createObject"), true);
        settings.setValue(QStringLiteral("color"), entry.color);
        settings.setValue(QStringLiteral("thickness"), entry.thickness);
        settings.setValue(QStringLiteral("minimumWidth"), entry.minimumWidth);
        settings.setValue(QStringLiteral("pressure"), entry.pressure);
        settings.setValue(QStringLiteral("straightLine"), entry.straightLine);
    }
    settings.endArray();
}

void PenBox::savePlacement() const
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("penBox"));
    settings.setValue(QStringLiteral("expanded"), m_expanded);
    settings.setValue(QStringLiteral("position"), m_position);
    settings.setValue(QStringLiteral("dock"), int(m_dock));
}

void PenBox::rebuildPresets()
{
    finishPresetDrag();
    m_touchPreset = nullptr;
    m_presetTouchId = -1;
    m_touchScrolling = false;
    m_presetButtons.clear();
    while (auto* item = m_presetsLayout->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->removeEventFilter(this);
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    for (int i = 0; i < m_presets.size(); ++i) {
        const auto entry = m_presets.at(i);
        auto* chip = new PresetChip(entry, m_darkMode, m_scroller->widget());
        chip->setObjectName(QStringLiteral("penBoxPreset"));
        QString description;
        switch (entry.kind) {
        case Kind::Pen:
            description = tr("%1 • Minimum width: %2 • Pressure: %3%")
                .arg(widthLabel(entry.thickness), widthLabel(entry.minimumWidth)).arg(entry.pressure);
            if (entry.straightLine) description += QStringLiteral(" · ") + tr("Straight line");
            break;
        case Kind::Lasso: description = tr("Lasso"); break;
        case Kind::Eraser: {
            const QString modes[] = {tr("Whole-stroke eraser"), tr("Partial eraser"),
                                     tr("Lasso eraser"), tr("Partial lasso eraser")};
            description = modes[entry.eraserMode];
            if (eraserHasSize(entry)) description += QStringLiteral(" · ") + widthLabel(entry.thickness);
            break;
        }
        case Kind::Image: description = tr("Image tool"); break;
        case Kind::Link: description = tr("Link tool"); break;
        case Kind::Text: description = tr("Text tool"); break;
        }
        chip->setAccessibleName(description);
        chip->setToolTip(description + QLatin1Char('\n') + tr("Hold to reorder"));
        chip->installEventFilter(this);
        connect(chip, &QAbstractButton::clicked, this, [this, chip] {
            const int index = m_presetButtons.indexOf(chip);
            if (index < 0) return;
            m_preferredPreset = index;
            const auto preset = m_presets.at(index);
            emit presetActivated(preset);
            updatePresetSelection();
        });
        m_presetButtons.append(chip);
        m_presetsLayout->addWidget(chip);
    }
    m_presetsLayout->addStretch();
    updatePresetSelection();
    updatePresentation();
    place();
}

void PenBox::setDarkMode(bool darkMode)
{
    if (m_darkMode == darkMode) return;
    m_darkMode = darkMode;
    rebuildPresets();
    update();
}

void PenBox::setCurrentPreset(const std::optional<PenBoxPreset>& preset)
{
    if (!m_currentPreset && !preset) return;
    const bool iconChanged = !m_currentPreset || !preset || m_currentPreset->color != preset->color
        || presetIconName(*m_currentPreset) != presetIconName(*preset);
    const bool selectionChanged = !m_currentPreset || !preset || !samePreset(*m_currentPreset, *preset);
    m_currentPreset = preset;
    m_add->setEnabled(preset.has_value());
    if (iconChanged) updateHandleIcon();
    if (selectionChanged) updatePresetSelection();
}

void PenBox::updateHandleIcon()
{
    const auto name = m_currentPreset ? presetIconName(*m_currentPreset) : QStringLiteral("pen");
    m_handle->setIcon(m_currentPreset && m_currentPreset->kind == Kind::Pen
        ? inkIcon(name, m_currentPreset->color, m_darkMode) : themedIcon(name, m_darkMode));
    m_handle->update();
}

void PenBox::updatePresetSelection()
{
    int selected = -1;
    if (m_currentPreset) {
        if (m_preferredPreset >= 0 && m_preferredPreset < m_presets.size()
            && samePreset(m_presets.at(m_preferredPreset), *m_currentPreset)) {
            selected = m_preferredPreset;
        } else {
            for (int i = 0; i < m_presets.size(); ++i) {
                if (!samePreset(m_presets.at(i), *m_currentPreset)) continue;
                selected = i;
                break;
            }
        }
    }
    for (int i = 0; i < m_presetButtons.size(); ++i)
        m_presetButtons.at(i)->setChecked(i == selected);
}

void PenBox::openPresetMenu(QAbstractButton* chip, const QPoint& globalPos, bool openedWhileHeld)
{
    if (chip->findChild<QMenu*>()) return;
    QMenu* menu = openedWhileHeld ? new PresetMenu(chip) : new QMenu(chip);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    connect(menu, &QMenu::aboutToHide, this, [this, chip] {
        // A native popup can receive the release in place of the original row.
        if (chip == m_touchPreset) {
            m_touchPreset = nullptr;
            m_presetTouchId = -1;
            m_touchScrolling = false;
        }
    });
    auto* remove = menu->addAction(themedIcon(QStringLiteral("trash"), m_darkMode), tr("Remove saved tool"));
    connect(remove, &QAction::triggered, chip, [this, chip] {
        const int index = m_presetButtons.indexOf(chip);
        if (index < 0) return;
        if (m_preferredPreset == index) m_preferredPreset = -1;
        else if (m_preferredPreset > index) --m_preferredPreset;
        m_presets.removeAt(index);
        savePresets();
        rebuildPresets();
    });
    menu->popup(globalPos);
}

void PenBox::beginPresetPress(QAbstractButton* chip, QPoint pos)
{
    finishPresetDrag();
    m_pressedPreset = chip;
    m_presetPress = m_presetPointer = pos;
    chip->setDown(true);
    m_presetHold.start();
    m_contextTimer->start(kPresetContextMs);
}

void PenBox::startPresetDrag()
{
    m_draggedIndex = m_presetButtons.indexOf(m_pressedPreset);
    if (m_draggedIndex < 0) return;
    m_contextTimer->stop();
    m_grabOffsetY = m_pressedPreset->mapFromGlobal(m_presetPress).y();
    // Move rows visually while leaving their stored order alone until release.
    m_presetsLayout->setEnabled(false);
    m_pressedPreset->raise();
    m_insertionGap = m_draggedIndex;
    static_cast<PresetChip*>(m_pressedPreset)->setSorting(true);
    m_pressedPreset->setDown(false);
}

void PenBox::movePresetPress(QPoint pos)
{
    if (!m_pressedPreset) return;
    if (m_draggedIndex < 0) {
        if ((pos - m_presetPress).manhattanLength() < QApplication::startDragDistance()) return;
        if (m_presetHold.hasExpired(kPresetContextMs - 1)) return; // context timer owns this hold
        if (!m_presetHold.hasExpired(kPresetHoldMs - 1)) {
            // A quick swipe can scroll the list; it must not choose or reorder a tool.
            if (m_presetTouchId >= 0) {
                m_touchScrolling = true;
                m_touchScrollY = m_presetPress.y();
            }
            finishPresetDrag();
            return;
        }
        startPresetDrag();
    }
    m_presetPointer = pos;
    previewPresetInsertion();
    auto* view = m_scroller->viewport();
    const int y = view->mapFromGlobal(pos).y();
    if (y >= kScrollEdge && y < view->height() - kScrollEdge)
        m_scrollTimer->stop();
    else if (!m_scrollTimer->isActive() && m_scroller->verticalScrollBar()->maximum() > 0)
        m_scrollTimer->start();
}

void PenBox::endPresetPress(QPoint pos)
{
    auto* chip = m_pressedPreset;
    if (!chip) return;
    if (m_draggedIndex >= 0) {
        m_presetPointer = pos;
        previewPresetInsertion();
        finishPresetDrag(true);
        return;
    }
    const bool context = m_presetHold.hasExpired(kPresetContextMs - 1);
    const bool tap = !m_presetHold.hasExpired(kPresetHoldMs - 1)
        && chip->rect().contains(chip->mapFromGlobal(pos));
    finishPresetDrag();
    if (context) openPresetMenu(chip, pos);
    else if (tap) chip->click();
}

bool PenBox::presetPointerEvent(QAbstractButton* chip, QEvent* event)
{
    switch (event->type()) {
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd: {
        // Handle finger input directly, rather than waiting for Windows/Qt
        // to turn a touch hold into synthetic mouse and context-menu events.
        const auto points = SN_TOUCH_POINTS(static_cast<QTouchEvent*>(event));
        for (const auto& point : points) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            const QPoint pos = point.globalPosition().toPoint();
#else
            const QPoint pos = point.screenPos().toPoint();
#endif
            if (event->type() == QEvent::TouchBegin && m_presetTouchId < 0) {
                m_touchPreset = chip;
                m_presetTouchId = point.id();
                m_touchScrolling = false;
                beginPresetPress(chip, pos);
                break;
            }
            if (chip != m_touchPreset || m_presetTouchId != point.id()) continue;
            if (point.state() == SN_TP_RELEASED || event->type() == QEvent::TouchEnd) {
                endPresetPress(pos);
                m_touchPreset = nullptr;
                m_presetTouchId = -1;
                m_touchScrolling = false;
            } else {
                if (chip == m_pressedPreset) movePresetPress(pos);
                if (m_touchScrolling) {
                    auto* scroll = m_scroller->verticalScrollBar();
                    scroll->setValue(scroll->value() + m_touchScrollY - pos.y());
                    m_touchScrollY = pos.y();
                }
            }
            break;
        }
        event->accept();
        return true;
    }
    case QEvent::TouchCancel:
        if (chip == m_touchPreset) {
            finishPresetDrag();
            m_touchPreset = nullptr;
            m_presetTouchId = -1;
            m_touchScrolling = false;
        }
        event->accept();
        return true;
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick: {
        if (m_presetTouchId >= 0) return true;
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton) break;
        beginPresetPress(chip, SN_MOUSE_GLOBAL_POS(mouse));
        return true;
    }
    case QEvent::MouseMove:
        if (m_presetTouchId >= 0) return true;
        if (chip == m_pressedPreset) {
            movePresetPress(SN_MOUSE_GLOBAL_POS(static_cast<QMouseEvent*>(event)));
            return true;
        }
        break;
    case QEvent::MouseButtonRelease:
        if (m_presetTouchId >= 0) return true;
        if (static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
            if (chip == m_pressedPreset)
                endPresetPress(SN_MOUSE_GLOBAL_POS(static_cast<QMouseEvent*>(event)));
            return true;
        }
        break;
    case QEvent::ContextMenu:
        if (!m_pressedPreset && m_presetTouchId < 0) {
            const auto* menu = static_cast<QContextMenuEvent*>(event);
            openPresetMenu(chip, menu->reason() == QContextMenuEvent::Keyboard
                ? chip->mapToGlobal(chip->rect().center()) : menu->globalPos());
        }
        return true;
    case QEvent::KeyPress:
        if (chip == m_pressedPreset && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            finishPresetDrag();
            return true;
        }
        break;
    case QEvent::UngrabMouse:
        if (m_presetTouchId < 0 && chip == m_pressedPreset) finishPresetDrag();
        break;
    case QEvent::Hide:
        if (chip == m_pressedPreset) finishPresetDrag();
        if (chip == m_touchPreset) {
            m_touchPreset = nullptr;
            m_presetTouchId = -1;
            m_touchScrolling = false;
        }
        break;
    default: break;
    }
    return false;
}

void PenBox::previewPresetInsertion()
{
    if (m_draggedIndex < 0 || !m_pressedPreset) return;
    const int last = int(m_presets.size()) - 1;
    const int top = m_scroller->widget()->mapFromGlobal(m_presetPointer).y() - m_grabOffsetY;
    const int center = top + kRowHeight / 2;
    m_pressedPreset->move(m_pressedPreset->x(), qBound(0, top, last * kRowHeight));

    // Cross the midpoint of the next/previous item to insert beyond it. Use
    // the destination positions, not the animated positions, to prevent
    // oscillation if the pointer stops while the other rows are still moving.
    int gap = m_insertionGap;
    while (gap < last && center >= (gap + 1) * kRowHeight + kRowHeight / 2) ++gap;
    while (gap > 0 && center <= (gap - 1) * kRowHeight + kRowHeight / 2) --gap;
    if (gap != m_insertionGap) animatePresetGap(gap);
}

void PenBox::animatePresetGap(int gap)
{
    m_insertionGap = gap;
    m_gapAnimation->stop();
    m_rowShifts.clear();
    const int visibleTop = m_scroller->verticalScrollBar()->value() - kRowHeight;
    const int visibleEnd = visibleTop + m_scroller->viewport()->height() + 2 * kRowHeight;
    for (int i = 0; i < m_presetButtons.size(); ++i) {
        if (i == m_draggedIndex) continue;
        auto* row = m_presetButtons.at(i);
        const int rank = i - (i > m_draggedIndex ? 1 : 0);
        const int target = (rank + (rank >= gap ? 1 : 0)) * kRowHeight;
        const int current = row->y();
        if (current == target) continue;
        if (qMax(current, target) < visibleTop || qMin(current, target) >= visibleEnd)
            row->move(row->x(), target);
        else
            m_rowShifts.append({row, current, target});
    }
    if (!m_rowShifts.isEmpty()) m_gapAnimation->start();
}

void PenBox::finishPresetDrag(bool insert)
{
    m_contextTimer->stop();
    m_scrollTimer->stop();
    if (m_pressedPreset) m_pressedPreset->setDown(false);
    if (m_draggedIndex >= 0) {
        m_gapAnimation->stop();
        m_rowShifts.clear();
        static_cast<PresetChip*>(m_pressedPreset)->setSorting(false);
        if (insert && m_draggedIndex != m_insertionGap) {
            auto* preferred = m_presetButtons.value(m_preferredPreset);
            m_presets.move(m_draggedIndex, m_insertionGap);
            m_presetButtons.move(m_draggedIndex, m_insertionGap);
            m_preferredPreset = preferred ? m_presetButtons.indexOf(preferred) : -1;
            m_presetsLayout->removeWidget(m_pressedPreset);
            m_presetsLayout->insertWidget(m_insertionGap, m_pressedPreset);
            savePresets();
        }
        m_presetsLayout->setEnabled(true);
        m_presetsLayout->invalidate();
        m_presetsLayout->activate();
    }
    m_draggedIndex = m_insertionGap = -1;
    m_pressedPreset = nullptr;
}

void PenBox::setExpanded(bool expanded)
{
    if (m_expanded == expanded) return;
    const QPoint center = geometry().center();
    m_expanded = expanded;
    m_dock = Dock::Free;
    updatePresentation();
    move(bounded(center - rect().center()));
    rememberPosition();
    savePlacement();
    raise();
}

void PenBox::updatePresentation()
{
    m_handle->setProperty("penBoxDark", m_darkMode);
    m_add->setProperty("penBoxDark", m_darkMode);
    updateHandleIcon();
    m_add->setIcon(themedIcon(QStringLiteral("plus"), m_darkMode));
    m_handle->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_handle->setAccessibleName(tr("Pen Box"));
    m_handle->setToolTip(m_expanded ? tr("Drag to move; click to collapse") : tr("Drag to move; click to open Pen Box"));
    m_add->setVisible(m_expanded);
    // Keep a scrollable column without letting the native scrollbar use up
    // the horizontal space needed by a pen and its sample.
    m_scroller->setStyleSheet(QStringLiteral(
        "QScrollBar:vertical {width:5px; background:transparent; margin:0;}"
        "QScrollBar::handle:vertical {background:%1; border-radius:2px; min-height:14px;}"
        "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical {height:0;}"
        "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical {background:transparent;}"
    ).arg(m_darkMode ? QStringLiteral("#757f92") : QStringLiteral("#a1acc0")));
    m_scroller->setVisible(m_expanded && !m_presets.isEmpty());
    resizeToFit();
    update();
}

void PenBox::resizeToFit()
{
    if (!m_expanded) {
        m_scroller->setFixedHeight(0);
        setFixedSize(kBallSize, kBallSize);
        return;
    }
    const int displayHeight = qBound(kRowHeight, parentWidget()->height() - 72, kMaxListHeight);
    m_scroller->setFixedHeight(qMin(int(m_presets.size()) * kRowHeight, displayHeight));
    setFixedSize(qMin(kPanelWidth, qMax(kBallSize, parentWidget()->width() - 2*kInset)), layout()->sizeHint().height());
}

QRect PenBox::movementRange() const
{
    const auto size = parentWidget()->size();
    const int dx = qMax(0, size.width() - width());
    const int dy = qMax(0, size.height() - height());
    const int x = qMin(kInset, dx / 2);
    const int y = qMin(kInset, dy / 2);
    return QRect(QPoint(x, y), QPoint(dx - x, dy - y));
}

QPoint PenBox::bounded(QPoint position) const
{
    const QRect bounds = movementRange();
    return QPoint(qBound(bounds.left(), position.x(), bounds.right()),
                  qBound(bounds.top(), position.y(), bounds.bottom()));
}

void PenBox::rememberPosition()
{
    const QRect bounds = movementRange();
    m_position = QPointF(qreal(x() - bounds.left()) / qMax(1, bounds.width() - 1),
                         qreal(y() - bounds.top()) / qMax(1, bounds.height() - 1));
}

void PenBox::place()
{
    const QRect bounds = movementRange();
    QPoint location = bounds.topLeft() + QPoint(qRound(qBound(0., m_position.x(), 1.) * (bounds.width() - 1)),
                                                qRound(qBound(0., m_position.y(), 1.) * (bounds.height() - 1)));
    switch (m_dock) {
    case Dock::TopLeft: location = bounds.topLeft(); break;
    case Dock::TopRight: location = bounds.topRight(); break;
    case Dock::BottomLeft: location = bounds.bottomLeft(); break;
    case Dock::BottomRight: location = bounds.bottomRight(); break;
    case Dock::Left: location.setX(bounds.left()); break;
    case Dock::Top: location.setY(bounds.top()); break;
    case Dock::Right: location.setX(bounds.right()); break;
    case Dock::Bottom: location.setY(bounds.bottom()); break;
    case Dock::Free: break;
    }
    move(location);
    raise();
}

void PenBox::snapNearEdge()
{
    const QRect bounds = movementRange();
    const int left = x() - bounds.left(), right = bounds.right() - x();
    const int top = y() - bounds.top(), bottom = bounds.bottom() - y();
    m_dock = Dock::Free;
    if (!m_expanded) {
        if (qMin(left, right) <= kSnapDistance && qMin(top, bottom) <= kSnapDistance)
            m_dock = top <= bottom ? (left <= right ? Dock::TopLeft : Dock::TopRight)
                                   : (left <= right ? Dock::BottomLeft : Dock::BottomRight);
    } else {
        const int minDistance = qMin(qMin(left, right), qMin(top, bottom));
        if (minDistance <= kSnapDistance) {
            // Pin only the axis perpendicular to the edge. Along the edge,
            // center only when the user actually drops near its midpoint.
            if (top == minDistance || bottom == minDistance) {
                m_dock = top == minDistance ? Dock::Top : Dock::Bottom;
                if (qAbs(x() - bounds.center().x()) <= kCenterSnapDistance) m_position.setX(0.5);
            } else {
                m_dock = left == minDistance ? Dock::Left : Dock::Right;
                if (qAbs(y() - bounds.center().y()) <= kCenterSnapDistance) m_position.setY(0.5);
            }
        }
    }
    if (m_dock != Dock::Free) place();
}

bool PenBox::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == parentWidget() && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        if (m_pressedPreset) {
            m_pressedPreset->setDown(false);
            finishPresetDrag();
        }
        resizeToFit();
        if (!m_dragging) place();
    } else if (watched == m_handle) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() != Qt::LeftButton) break;
            m_pressed = true;
            m_pressGlobal = SN_MOUSE_GLOBAL_POS(mouse);
            m_pressOrigin = pos();
            break;
        }
        case QEvent::MouseMove:
            if (m_pressed) {
                const auto* mouse = static_cast<QMouseEvent*>(event);
                const QPoint delta = SN_MOUSE_GLOBAL_POS(mouse) - m_pressGlobal;
                if (m_dragging || delta.manhattanLength() >= QApplication::startDragDistance()) {
                    m_dragging = true;
                    m_handle->setCursor(Qt::ClosedHandCursor);
                    move(bounded(m_pressOrigin + delta));
                    return true;
                }
            }
            break;
        case QEvent::MouseButtonRelease: {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() != Qt::LeftButton) break;
            m_pressed = false;
            if (m_dragging) {
                m_dragging = false;
                m_handle->setDown(false);
                m_handle->setCursor(Qt::OpenHandCursor);
                rememberPosition();
                snapNearEdge();
                savePlacement();
                return true;
            }
            break;
        }
        default: break;
        }
    }
    if (auto* chip = qobject_cast<QAbstractButton*>(watched); chip && m_presetButtons.contains(chip)) {
        if (presetPointerEvent(chip, event)) return true;
    }
    return QWidget::eventFilter(watched, event);
}

void PenBox::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF box = QRectF(rect()).adjusted(1, 1, -1, -1);
    p.setPen(QPen(m_darkMode ? QColor(120, 130, 150) : QColor(124, 137, 161), 1.2));
    p.setBrush(m_darkMode ? QColor(45, 49, 60) : QColor(248, 250, 255));
    if (m_expanded) p.drawRoundedRect(box, 11, 11);
    else p.drawEllipse(box);
}
