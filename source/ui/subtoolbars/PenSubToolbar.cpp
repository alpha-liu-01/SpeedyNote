#include "PenSubToolbar.h"
#include "../PenBox.h"
#include "../widgets/ColorPresetButton.h"
#include "../widgets/ThicknessPresetButton.h"

#include <QPalette>
#include <QSettings>
#include <QColorDialog>
#include <QLabel>
#include <QFrame>
#include <QApplication>
#include <QKeyEvent>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>

namespace {
constexpr int kMinPressure = 50;
constexpr int kMaxPressure = 200;
}

// Static member definitions
const QColor PenSubToolbar::DEFAULT_COLORS[NUM_PRESETS] = {
    QColor(0xFF, 0x00, 0x00),  // Red
    QColor(0x00, 0x00, 0xFF),  // Blue
    QColor(0x00, 0x00, 0x00)   // Black
};

const QColor PenSubToolbar::DEFAULT_COLORS_DARK[NUM_PRESETS] = {
    QColor(0xFF, 0x77, 0x55),  // Warm orange-red
    QColor(0x66, 0xCC, 0xFF),  // Light blue
    QColor(0xFF, 0xFF, 0xFF)   // White
};

const QString PenSubToolbar::SETTINGS_GROUP = "pen";
const QString PenSubToolbar::KEY_COLOR_PREFIX = "color";
const QString PenSubToolbar::KEY_THICKNESS_PREFIX = "thickness";
const QString PenSubToolbar::KEY_MIN_WIDTH_PREFIX = "minWidth";
const QString PenSubToolbar::KEY_SELECTED_COLOR = "selectedColor";
const QString PenSubToolbar::KEY_SELECTED_THICKNESS = "selectedThickness";
const QString PenSubToolbar::KEY_LEGACY_MIN_STROKE_WIDTH = "tools/minStrokeWidth";

PenSubToolbar::PenSubToolbar(QWidget* parent)
    : SubToolbar(parent)
{
    createWidgets();
    setupConnections();
    loadFromSettings();
}

PenSubToolbar::~PenSubToolbar()
{
    hidePressureSettings();
    // Once shown, the panel is reparented to the editor to avoid toolbar clipping.
    delete m_pressurePopup.data();
}

void PenSubToolbar::createWidgets()
{
    // Create color preset buttons
    for (int i = 0; i < NUM_PRESETS; ++i) {
        m_colorButtons[i] = new ColorPresetButton(this);
        m_colorButtons[i]->setColor(DEFAULT_COLORS[i]);
        m_colorButtons[i]->setToolTip(tr("Color preset %1 (click to select, click again to edit)").arg(i + 1));
        addWidget(m_colorButtons[i]);
    }
    
    // Add separator between color and thickness
    addSeparator();
    
    // Create thickness preset buttons
    for (int i = 0; i < NUM_PRESETS; ++i) {
        m_thicknessButtons[i] = new ThicknessPresetButton(this);
        m_thicknessButtons[i]->setThickness(DEFAULT_THICKNESSES[i]);
        m_thicknessButtons[i]->setToolTip(tr("Thickness preset %1 (click to select, click again to edit)").arg(i + 1));
        addWidget(m_thicknessButtons[i]);
    }
    
    // Aside from the inline color and width shortcuts, the pressure controls
    // live in a separate popup that is only opened by clicking the pen icon.
    m_pressurePopup = new QFrame(this);
    m_pressurePopup->setObjectName(QStringLiteral("penPressurePopup"));
    m_pressurePopup->setFrameShape(QFrame::StyledPanel);
    m_pressurePopup->setAutoFillBackground(true);
    auto* popupLayout = new QVBoxLayout(m_pressurePopup);
    popupLayout->setContentsMargins(12, 9, 12, 9);
    popupLayout->setSpacing(5);
    const QString pressureName = tr("Pen Pressure Sensitivity");
    const QString pressureHelp = pressureName + QStringLiteral("\n")
        + tr("Sensitivity (%) — 100 is standard. Higher values make light strokes thicker.");
    auto* caption = new QLabel(pressureName, m_pressurePopup);
    caption->setToolTip(pressureHelp);
    popupLayout->addWidget(caption);
    auto* row = new QHBoxLayout;
    popupLayout->addLayout(row);

    m_pressureSlider = new QSlider(Qt::Horizontal, m_pressurePopup);
    m_pressureSlider->setObjectName(QStringLiteral("penPressureSlider"));
    m_pressureSlider->setRange(kMinPressure, kMaxPressure);
    m_pressureSlider->setSingleStep(5);
    m_pressureSlider->setMinimumWidth(140);
    m_pressureSlider->setAccessibleName(pressureName);
    m_pressureSlider->setToolTip(pressureHelp);
    row->addWidget(m_pressureSlider, 1);

    m_pressureValue = new QSpinBox(m_pressurePopup);
    m_pressureValue->setObjectName(QStringLiteral("penPressureValue"));
    m_pressureValue->setRange(kMinPressure, kMaxPressure);
    m_pressureValue->setSingleStep(5);
    m_pressureValue->setSuffix(QStringLiteral("%"));
    m_pressureValue->setButtonSymbols(QAbstractSpinBox::NoButtons);
    m_pressureValue->setKeyboardTracking(false);
    m_pressureValue->setAccessibleName(pressureName);
    m_pressureValue->setToolTip(pressureHelp);
    row->addWidget(m_pressureValue);
    m_pressurePopup->hide();
    setDarkMode(isDarkMode());

    // Update thickness preview colors to match selected color
    updateThicknessPreviewColors();
}

void PenSubToolbar::setupConnections()
{
    connect(m_pressureSlider, &QSlider::valueChanged, this, &PenSubToolbar::setPressureSensitivity);
    connect(m_pressureValue, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &PenSubToolbar::setPressureSensitivity);

    // Color button connections
    for (int i = 0; i < NUM_PRESETS; ++i) {
        connect(m_colorButtons[i], &ColorPresetButton::clicked, this, [this, i]() {
            onColorPresetClicked(i);
        });
        connect(m_colorButtons[i], &ColorPresetButton::editRequested, this, [this, i]() {
            onColorEditRequested(i);
        });
    }
    
    // Thickness button connections
    for (int i = 0; i < NUM_PRESETS; ++i) {
        connect(m_thicknessButtons[i], &ThicknessPresetButton::clicked, this, [this, i]() {
            onThicknessPresetClicked(i);
        });
        connect(m_thicknessButtons[i], &ThicknessPresetButton::editRequested, this, [this, i]() {
            onThicknessEditRequested(i);
        });
    }
}

void PenSubToolbar::setDarkMode(bool darkMode)
{
    SubToolbar::setDarkMode(darkMode);
    auto colors = palette();
    colors.setColor(QPalette::Window, darkMode ? QColor("#252830") : QColor("#f8faff"));
    colors.setColor(QPalette::WindowText, darkMode ? QColor("#f1f3f7") : QColor("#22262d"));
    m_pressurePopup->setPalette(colors);
}

void PenSubToolbar::showPressureSettings(QWidget* anchor)
{
    if (!anchor->isVisible()) return;
    QWidget* host = anchor->window();
    if (m_pressurePopup->parentWidget() != host) m_pressurePopup->setParent(host);
    m_pressurePopup->ensurePolished();
    m_pressurePopup->adjustSize();
    const QRect button(anchor->mapTo(host, QPoint()), anchor->size());
    const QSize size = m_pressurePopup->size();
    QPoint pos = button.bottomLeft() + QPoint(0, 3);
    pos.setX(qBound(0, pos.x(), qMax(0, host->width() - size.width())));
    if (pos.y() + size.height() > host->height())
        pos.setY(qMax(0, button.top() - size.height() - 2));
    m_pressurePopup->move(pos);
    m_pressurePopup->raise();
    m_pressurePopup->show();
    m_pressureSlider->setFocus(Qt::PopupFocusReason);
    qApp->installEventFilter(this);
}

void PenSubToolbar::hidePressureSettings()
{
    if (qApp) qApp->removeEventFilter(this);
    if (m_pressurePopup) m_pressurePopup->hide();
}

void PenSubToolbar::hideEvent(QHideEvent* event)
{
    hidePressureSettings();
    SubToolbar::hideEvent(event);
}

bool PenSubToolbar::eventFilter(QObject* watched, QEvent* event)
{
    if (!m_pressurePopup) return false;
    if (event->type() == QEvent::Hide && watched == m_pressurePopup) {
        qApp->removeEventFilter(this);
        return false;
    }
    if (!m_pressurePopup->isVisible()) return false;
    auto* target = qobject_cast<QWidget*>(watched);
    if (!target) return false;

    switch (event->type()) {
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseButtonPress:
    case QEvent::TabletPress:
    case QEvent::TouchBegin:
        if (target != m_pressurePopup && !m_pressurePopup->isAncestorOf(target)) {
            // Do not use Qt::Popup or consume the outside press: the first pen
            // contact on the canvas needs its original tablet event and pressure.
            hidePressureSettings();
        }
        break;
    case QEvent::KeyPress:
        if (target->window() == m_pressurePopup->parentWidget()
            && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            hidePressureSettings();
            event->accept();
            return true;
        }
        break;
    case QEvent::Resize:
    case QEvent::WindowDeactivate:
        if (target == m_pressurePopup->parentWidget()) hidePressureSettings();
        break;
    default:
        break;
    }
    return false;
}

void PenSubToolbar::setPressureSensitivity(int percent)
{
    percent = qBound(kMinPressure, percent, kMaxPressure);
    {
        const QSignalBlocker sliderBlocker(m_pressureSlider);
        const QSignalBlocker valueBlocker(m_pressureValue);
        m_pressureSlider->setValue(percent);
        m_pressureValue->setValue(percent);
    }
    if (percent == m_pressureSensitivity) return;
    m_pressureSensitivity = percent;
    QSettings().setValue(QStringLiteral("pen/pressureSensitivity"), percent);
    emit penPressureSensitivityChanged(percent);
}

void PenSubToolbar::loadFromSettings()
{
    QSettings settings;
    settings.beginGroup(SETTINGS_GROUP);
    
    m_pressureSensitivity = qBound(kMinPressure,
        settings.value(QStringLiteral("pressureSensitivity"), 100).toInt(), kMaxPressure);
    setPressureSensitivity(m_pressureSensitivity);

    // Choose defaults based on dark mode
    bool darkMode = palette().color(QPalette::Window).lightness() < 128;
    const QColor* defaults = darkMode ? DEFAULT_COLORS_DARK : DEFAULT_COLORS;
    
    // Load colors (use mode-appropriate defaults only when no user override)
    for (int i = 0; i < NUM_PRESETS; ++i) {
        QString key = KEY_COLOR_PREFIX + QString::number(i + 1);
        if (settings.contains(key)) {
            m_colorButtons[i]->setColor(settings.value(key).value<QColor>());
        } else {
            m_colorButtons[i]->setColor(defaults[i]);
        }
    }
    
    // Load thicknesses
    for (int i = 0; i < NUM_PRESETS; ++i) {
        QString key = KEY_THICKNESS_PREFIX + QString::number(i + 1);
        qreal thickness = settings.value(key, DEFAULT_THICKNESSES[i]).toReal();
        m_thicknessButtons[i]->setThickness(thickness);
    }

    // Load per-preset min widths. First-run migration: if no pen/minWidthN
    // keys exist, inherit the legacy global `tools/minStrokeWidth` value
    // (end users who tuned the old Control Panel setting don't lose their
    // preference).  We probe the key at the root QSettings level because it
    // lives outside the "pen" group.
    {
        settings.endGroup();  // exit "pen" group briefly
        const qreal legacyMinWidth = settings.contains(KEY_LEGACY_MIN_STROKE_WIDTH)
            ? settings.value(KEY_LEGACY_MIN_STROKE_WIDTH).toReal()
            : DEFAULT_MIN_WIDTH;
        settings.beginGroup(SETTINGS_GROUP);

        for (int i = 0; i < NUM_PRESETS; ++i) {
            const QString key = KEY_MIN_WIDTH_PREFIX + QString::number(i + 1);
            const qreal raw = settings.value(key, legacyMinWidth).toReal();
            const qreal preset = m_thicknessButtons[i]->thickness();
            // Clamp into [0, thickness] so a previously-configured value
            // can't exceed a subsequently-reduced preset thickness.
            m_minWidths[i] = qBound(0.0, raw, preset);
        }
    }

    // Load selections (in dark mode, default to index 2 = white instead of black)
    int defaultColorIdx = darkMode ? 2 : 2;
    m_selectedColorIndex = settings.value(KEY_SELECTED_COLOR, defaultColorIdx).toInt();
    m_selectedThicknessIndex = settings.value(KEY_SELECTED_THICKNESS, 0).toInt();
    
    settings.endGroup();
    
    // Apply selections
    selectColorPreset(m_selectedColorIndex);
    selectThicknessPreset(m_selectedThicknessIndex);
}

void PenSubToolbar::saveToSettings()
{
    QSettings settings;
    settings.beginGroup(SETTINGS_GROUP);
    
    // Save colors
    for (int i = 0; i < NUM_PRESETS; ++i) {
        QString key = KEY_COLOR_PREFIX + QString::number(i + 1);
        settings.setValue(key, m_colorButtons[i]->color());
    }
    
    // Save thicknesses
    for (int i = 0; i < NUM_PRESETS; ++i) {
        QString key = KEY_THICKNESS_PREFIX + QString::number(i + 1);
        settings.setValue(key, m_thicknessButtons[i]->thickness());
    }

    // Save per-preset min widths
    for (int i = 0; i < NUM_PRESETS; ++i) {
        QString key = KEY_MIN_WIDTH_PREFIX + QString::number(i + 1);
        settings.setValue(key, m_minWidths[i]);
    }

    // Save selections
    settings.setValue(KEY_SELECTED_COLOR, m_selectedColorIndex);
    settings.setValue(KEY_SELECTED_THICKNESS, m_selectedThicknessIndex);
    
    settings.endGroup();
}

void PenSubToolbar::saveSelectionToSettings()
{
    // Write ONLY the two index keys under the pen group. Cheap enough to
    // call on every preset click; avoids the heavier saveToSettings() path
    // (which re-writes every color, thickness, and per-preset min width).
    QSettings settings;
    settings.beginGroup(SETTINGS_GROUP);
    settings.setValue(KEY_SELECTED_COLOR, m_selectedColorIndex);
    settings.setValue(KEY_SELECTED_THICKNESS, m_selectedThicknessIndex);
    settings.endGroup();
}

void PenSubToolbar::refreshFromSettings()
{
    loadFromSettings();
}

void PenSubToolbar::applyBoxPreset(const PenBoxPreset& preset)
{
    const qreal thickness = qBound(0.5, preset.thickness, 50.0);
    m_boxColor = preset.color;
    m_boxWidths = qMakePair(thickness, qBound(0.0, preset.minimumWidth, thickness));
    selectColorPreset(m_selectedColorIndex);
    selectThicknessPreset(m_selectedThicknessIndex);
    setPressureSensitivity(preset.pressure);
    emit penColorChanged(currentColor());
    emit penThicknessChanged(currentThickness());
    emit penMinStrokeWidthChanged(currentMinStrokeWidth());
}

void PenSubToolbar::emitCurrentValues()
{
    emit penPressureSensitivityChanged(m_pressureSensitivity);
    if (m_boxColor || m_selectedColorIndex >= 0)
        emit penColorChanged(currentColor());
    if (m_boxWidths || m_selectedThicknessIndex >= 0) {
        emit penThicknessChanged(currentThickness());
        emit penMinStrokeWidthChanged(currentMinStrokeWidth());
    }
}

QColor PenSubToolbar::currentColor() const
{
    if (m_boxColor) return *m_boxColor;
    if (m_selectedColorIndex >= 0 && m_selectedColorIndex < NUM_PRESETS && m_colorButtons[m_selectedColorIndex]) {
        return m_colorButtons[m_selectedColorIndex]->color();
    }
    return DEFAULT_COLORS[0];  // Fallback to first default
}

qreal PenSubToolbar::currentThickness() const
{
    if (m_boxWidths) return m_boxWidths->first;
    if (m_selectedThicknessIndex >= 0 && m_selectedThicknessIndex < NUM_PRESETS && m_thicknessButtons[m_selectedThicknessIndex]) {
        return m_thicknessButtons[m_selectedThicknessIndex]->thickness();
    }
    return DEFAULT_THICKNESSES[0];  // Fallback to first default
}

qreal PenSubToolbar::currentMinStrokeWidth() const
{
    if (m_boxWidths) return m_boxWidths->second;
    if (m_selectedThicknessIndex >= 0 && m_selectedThicknessIndex < NUM_PRESETS) {
        return m_minWidths[m_selectedThicknessIndex];
    }
    return DEFAULT_MIN_WIDTH;
}

void PenSubToolbar::restoreTabState(int tabIndex)
{
    if (!m_tabStates.contains(tabIndex) || !m_tabStates[tabIndex].initialized) {
        // No saved state for this tab - use current (global) values
        return;
    }
    
    const TabState& state = m_tabStates[tabIndex];
    
    // Restore colors
    for (int i = 0; i < NUM_PRESETS; ++i) {
        m_colorButtons[i]->setColor(state.colors[i]);
    }
    
    // Restore thicknesses
    for (int i = 0; i < NUM_PRESETS; ++i) {
        m_thicknessButtons[i]->setThickness(state.thicknesses[i]);
    }

    // Restore per-preset min widths
    for (int i = 0; i < NUM_PRESETS; ++i) {
        m_minWidths[i] = qBound(0.0, state.minWidths[i], state.thicknesses[i]);
    }

    // Restore selections, including transient presets recalled from the box.
    m_boxColor = state.boxColor;
    m_boxWidths = state.boxWidths;
    selectColorPreset(state.selectedColorIndex);
    selectThicknessPreset(state.selectedThicknessIndex);
}

void PenSubToolbar::saveTabState(int tabIndex)
{
    TabState& state = m_tabStates[tabIndex];
    
    // Save colors
    for (int i = 0; i < NUM_PRESETS; ++i) {
        state.colors[i] = m_colorButtons[i]->color();
    }
    
    // Save thicknesses
    for (int i = 0; i < NUM_PRESETS; ++i) {
        state.thicknesses[i] = m_thicknessButtons[i]->thickness();
    }

    // Save per-preset min widths
    for (int i = 0; i < NUM_PRESETS; ++i) {
        state.minWidths[i] = m_minWidths[i];
    }

    // Save selections
    state.boxColor = m_boxColor;
    state.boxWidths = m_boxWidths;
    state.selectedColorIndex = m_selectedColorIndex;
    state.selectedThicknessIndex = m_selectedThicknessIndex;
    state.initialized = true;
}

void PenSubToolbar::clearTabState(int tabIndex)
{
    m_tabStates.remove(tabIndex);
}

void PenSubToolbar::cycleColor()
{
    int start = qMax(0, m_selectedColorIndex);
    onColorPresetClicked((start + 1) % NUM_PRESETS);
}

void PenSubToolbar::cycleThickness()
{
    int start = qMax(0, m_selectedThicknessIndex);
    onThicknessPresetClicked((start + 1) % NUM_PRESETS);
}

void PenSubToolbar::onColorPresetClicked(int index)
{
    if (index < 0 || index >= NUM_PRESETS) return;

    // Always apply the color when clicked - the preset might show as "selected"
    // but the actual current color could be different (changed via other means)
    const bool indexChanged = (m_selectedColorIndex != index);
    m_boxColor.reset();
    selectColorPreset(index);

    // Emit color change
    emit penColorChanged(m_colorButtons[index]->color());

    // Persist new active slot so it survives a restart. Guarded on
    // indexChanged so spam-clicking the same preset does not write QSettings.
    if (indexChanged) saveSelectionToSettings();
}

void PenSubToolbar::onColorEditRequested(int index)
{
    if (index < 0 || index >= NUM_PRESETS) return;
    
    // Open color dialog
    QColor currentColor = m_colorButtons[index]->color();
    QColor newColor = QColorDialog::getColor(currentColor, this, tr("Select Pen Color"));
    
    if (newColor.isValid() && newColor != currentColor) {
        m_colorButtons[index]->setColor(newColor);
        saveToSettings();  // Persist change
        
        // If this is the selected preset, emit change
        if (m_selectedColorIndex == index) {
            emit penColorChanged(newColor);
        }
        
        // Update thickness preview colors
        updateThicknessPreviewColors();
    }
}

void PenSubToolbar::onThicknessPresetClicked(int index)
{
    if (index < 0 || index >= NUM_PRESETS) return;

    // Always apply the thickness when clicked
    const bool indexChanged = (m_selectedThicknessIndex != index);
    m_boxWidths.reset();
    selectThicknessPreset(index);

    // Emit thickness change (paired with the preset's min width so the
    // viewport's pressure floor matches the newly-selected preset).
    emit penThicknessChanged(m_thicknessButtons[index]->thickness());
    emit penMinStrokeWidthChanged(m_minWidths[index]);

    // Persist new active slot so it survives a restart. Guarded on
    // indexChanged so spam-clicking the same preset does not write QSettings.
    if (indexChanged) saveSelectionToSettings();
}

void PenSubToolbar::onThicknessEditRequested(int index)
{
    if (index < 0 || index >= NUM_PRESETS) return;

    const qreal oldThickness = m_thicknessButtons[index]->thickness();
    const qreal oldMinWidth = m_minWidths[index];

    ThicknessEditDialog dialog(oldThickness, 0.5, 50.0, oldMinWidth, this);
    dialog.setWindowTitle(tr("Edit Pen Thickness"));

    if (dialog.exec() == QDialog::Accepted) {
        const qreal newThickness = dialog.thickness();
        // Dialog clamps min-width to [0, thickness], but be defensive in
        // case the spinbox range logic ever drifts.
        const qreal dialogMinWidth = dialog.minWidth();
        const qreal newMinWidth = (dialogMinWidth < 0.0)
            ? oldMinWidth
            : qBound(0.0, dialogMinWidth, newThickness);

        const bool thicknessChanged = !qFuzzyCompare(oldThickness, newThickness);
        const bool minWidthChanged = !qFuzzyCompare(oldMinWidth, newMinWidth);

        if (thicknessChanged) {
            m_thicknessButtons[index]->setThickness(newThickness);
        }
        m_minWidths[index] = newMinWidth;

        if (thicknessChanged || minWidthChanged) {
            saveToSettings();
        }

        // Only fire signals when the edited preset is the active one.
        if (m_selectedThicknessIndex == index) {
            if (thicknessChanged) {
                emit penThicknessChanged(newThickness);
            }
            if (minWidthChanged) {
                emit penMinStrokeWidthChanged(newMinWidth);
            }
        }
    }
}

void PenSubToolbar::selectColorPreset(int index)
{
    // Allow index = -1 for "no selection"
    if (index < -1 || index >= NUM_PRESETS) return;
    
    // Update selection state
    for (int i = 0; i < NUM_PRESETS; ++i) {
        m_colorButtons[i]->setSelected(!m_boxColor && i == index);
    }
    
    m_selectedColorIndex = index;
    
    // Update thickness preview colors to match selected color (if any)
    updateThicknessPreviewColors();
}

void PenSubToolbar::selectThicknessPreset(int index)
{
    // Allow index = -1 for "no selection"
    if (index < -1 || index >= NUM_PRESETS) return;
    
    // Update selection state
    for (int i = 0; i < NUM_PRESETS; ++i) {
        m_thicknessButtons[i]->setSelected(!m_boxWidths && i == index);
    }
    
    m_selectedThicknessIndex = index;
}

void PenSubToolbar::updateThicknessPreviewColors()
{
    const QColor previewColor = currentColor();
    for (int i = 0; i < NUM_PRESETS; ++i) {
        m_thicknessButtons[i]->setLineColor(previewColor);
    }
}

