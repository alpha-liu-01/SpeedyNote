#include "Toolbar.h"
#include "widgets/ExpandableToolButton.h"
#include "subtoolbars/PenSubToolbar.h"
#include "subtoolbars/MarkerSubToolbar.h"
#include "subtoolbars/EraserSubToolbar.h"
#include "subtoolbars/HighlighterSubToolbar.h"
#include "subtoolbars/OcrSubToolbar.h"

#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QHBoxLayout>
#include <QGuiApplication>
#include <QPalette>
#include <QScrollArea>
#include <QScrollBar>
#include <QScroller>
#include <QWheelEvent>
#include <QtMath>

Toolbar::Toolbar(QWidget *parent)
    : QWidget(parent)
{
    setupUi();
    connectSignals();
    updateTheme(false);
}

void Toolbar::setupUi()
{
    setFixedHeight(TOOLBAR_HEIGHT);

    auto* frameLayout = new QHBoxLayout(this);
    frameLayout->setContentsMargins(0, 0, 0, 0);
    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setObjectName(QStringLiteral("toolbarScrollArea"));
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setFocusPolicy(Qt::NoFocus);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    frameLayout->addWidget(m_scrollArea);

    m_scrollContent = new QWidget;
    auto* mainLayout = new QHBoxLayout(m_scrollContent);
    mainLayout->setContentsMargins(4, 4, 4, 4);
    mainLayout->setSpacing(2);
    // Stretch to center the tools when they all fit. If they overflow, the
    // layout's minimum width preserves every button at its original size.
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    // A hidden vertical scrollbar can still scroll. Let only the width of
    // the tools grow beyond the viewport; the height follows the toolbar.
    mainLayout->setSizeConstraints(QLayout::SetMinimumSize, QLayout::SetNoConstraint);
    m_scrollContent->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
#else
    mainLayout->setSizeConstraint(QLayout::SetMinimumSize);
#endif
    mainLayout->addStretch(1);

    m_toolGroup = new QButtonGroup(this);
    m_toolGroup->setExclusive(true);

    // --- Pen ---
    m_penSubToolbar = new PenSubToolbar();
    m_penExpandable = new ExpandableToolButton(m_scrollContent);
    m_penExpandable->setThemedIcon("pen");
    m_penExpandable->toolButton()->setToolTip(tr("Pen Tool (B)"));
    m_penExpandable->setContentWidget(m_penSubToolbar);
    m_penExpandable->toolButton()->setChecked(true);
    m_penExpandable->setExpanded(true);
    m_toolGroup->addButton(m_penExpandable->toolButton());
    mainLayout->addWidget(m_penExpandable);

    // --- Marker ---
    m_markerSubToolbar = new MarkerSubToolbar();
    m_markerExpandable = new ExpandableToolButton(m_scrollContent);
    m_markerExpandable->setThemedIcon("marker");
    m_markerExpandable->toolButton()->setToolTip(tr("Marker Tool (M)"));
    m_markerExpandable->setContentWidget(m_markerSubToolbar);
    m_toolGroup->addButton(m_markerExpandable->toolButton());
    mainLayout->addWidget(m_markerExpandable);

    // --- Eraser ---
    m_eraserSubToolbar = new EraserSubToolbar();
    m_eraserExpandable = new ExpandableToolButton(m_scrollContent);
    m_eraserExpandable->setThemedIcon("eraser");
    m_eraserExpandable->toolButton()->setToolTip(tr("Eraser Tool (E)"));
    m_eraserExpandable->setContentWidget(m_eraserSubToolbar);
    m_toolGroup->addButton(m_eraserExpandable->toolButton());
    mainLayout->addWidget(m_eraserExpandable);

    // --- Straight Line Toggle ---
    m_straightLineButton = new ToggleButton(m_scrollContent);
    m_straightLineButton->setThemedIcon("straightLine");
    m_straightLineButton->setToolTip(tr("Straight Line Mode (/)"));
    mainLayout->addWidget(m_straightLineButton);

    // --- Lasso (no subtoolbar) ---
    m_lassoButton = new ToolButton(m_scrollContent);
    m_lassoButton->setThemedIcon("rope");
    m_lassoButton->setToolTip(tr("Lasso Selection Tool (L)"));
    m_toolGroup->addButton(m_lassoButton);
    mainLayout->addWidget(m_lassoButton);

    // --- Object tools (one internal ObjectSelect tool, three insert modes) ---
    // The Link tool's controls live in a floating, viewport-owned LinkObjectBar
    // anchored to the selected LinkObject, so this is a plain toggle like the
    // other two insert modes.
    m_objectImageButton = new ToolButton(m_scrollContent);
    m_objectImageButton->setThemedIcon("objectinsert");
    m_objectImageButton->setToolTip(tr("Image Object Tool (I)"));
    m_toolGroup->addButton(m_objectImageButton);
    mainLayout->addWidget(m_objectImageButton);

    m_objectLinkButton = new ToolButton(m_scrollContent);
    m_objectLinkButton->setThemedIcon("linkicon");
    m_objectLinkButton->setToolTip(tr("Link Object Tool (Ctrl+.)"));
    m_toolGroup->addButton(m_objectLinkButton);
    mainLayout->addWidget(m_objectLinkButton);

    m_objectTextButton = new ToolButton(m_scrollContent);
    m_objectTextButton->setThemedIcon("text");
    m_objectTextButton->setToolTip(tr("Text Object Tool (Ctrl+T)"));
    m_toolGroup->addButton(m_objectTextButton);
    mainLayout->addWidget(m_objectTextButton);

    // --- Highlighter ---
    m_highlighterSubToolbar = new HighlighterSubToolbar();
    m_textExpandable = new ExpandableToolButton(m_scrollContent);
    m_textExpandable->setThemedIcon("text_select");
    m_textExpandable->toolButton()->setToolTip(tr("Text Highlighter Tool (T)"));
    m_textExpandable->setContentWidget(m_highlighterSubToolbar);
    m_toolGroup->addButton(m_textExpandable->toolButton());
    mainLayout->addWidget(m_textExpandable);

    // --- OCR (not in tool group, hover-to-expand) ---
    m_ocrSubToolbar = new OcrSubToolbar();
    m_ocrExpandable = new ExpandableToolButton(m_scrollContent);
    m_ocrExpandable->setThemedIcon("ocr");
    m_ocrExpandable->toolButton()->setToolTip(tr("OCR - Text Recognition"));
    m_ocrExpandable->setContentWidget(m_ocrSubToolbar);
    m_ocrExpandable->setHoverExpand(true);
    connect(m_ocrExpandable, &ExpandableToolButton::expandedChanged,
            this, &Toolbar::onOcrExpanded);
    mainLayout->addWidget(m_ocrExpandable);

    // --- Pan (no subtoolbar) ---
    m_panButton = new ToolButton(m_scrollContent);
    m_panButton->setThemedIcon("move");
    m_panButton->setToolTip(tr("Pan Tool (H)"));
    m_toolGroup->addButton(m_panButton);
    mainLayout->addWidget(m_panButton);

    mainLayout->addSpacing(16);

    // --- Undo / Redo ---
    m_undoButton = new ActionButton(m_scrollContent);
    m_undoButton->setThemedIcon("undo");
    m_undoButton->setToolTip(tr("Undo (Ctrl+Z)"));
    mainLayout->addWidget(m_undoButton);

    m_redoButton = new ActionButton(m_scrollContent);
    m_redoButton->setThemedIcon("redo");
    m_redoButton->setToolTip(tr("Redo (Ctrl+Shift+Z / Ctrl+Y)"));
    mainLayout->addWidget(m_redoButton);

    mainLayout->addSpacing(8);

    // --- Touch gesture mode ---
    m_touchGestureButton = new ThreeStateButton(m_scrollContent);
    m_touchGestureButton->setStateIcons("gesture_off", "gesture_vertical", "gesture_full");
    m_touchGestureButton->setToolTip(tr("Touch Gesture Mode\n0: Off\n1: Y-axis scroll only\n2: Full gestures"));
    mainLayout->addWidget(m_touchGestureButton);

    mainLayout->addStretch(1);
    m_scrollArea->setWidget(m_scrollContent);
    m_scrollArea->viewport()->setAutoFillBackground(false);
    m_scrollContent->setAutoFillBackground(false);

    // QScroller arbitrates presses on the child widgets: a tap clicks the
    // control as usual, while a horizontal drag scrolls without firing it.
    auto* viewport = m_scrollArea->viewport();
    auto* scroller = QScroller::scroller(viewport);
    auto properties = scroller->scrollerProperties();
    properties.setScrollMetric(QScrollerProperties::MousePressEventDelay, 0.09);
    properties.setScrollMetric(QScrollerProperties::DragStartDistance, 0.002);
    properties.setScrollMetric(QScrollerProperties::HorizontalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    properties.setScrollMetric(QScrollerProperties::VerticalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    scroller->setScrollerProperties(properties);
    const auto updateGesture = [this, viewport, scroller](int minimum, int maximum) {
        const bool overflow = maximum > minimum;
        if (m_dragScrollEnabled == overflow) return;
        m_dragScrollEnabled = overflow;
        if (overflow) {
            QScroller::grabGesture(viewport, QScroller::LeftMouseButtonGesture);
        } else {
            scroller->stop();
            QScroller::ungrabGesture(viewport);
        }
    };
    auto* horizontal = m_scrollArea->horizontalScrollBar();
    connect(horizontal, &QScrollBar::rangeChanged, this, updateGesture);
    updateGesture(horizontal->minimum(), horizontal->maximum());
    installWheelFilter(viewport);
}

void Toolbar::connectSignals()
{
    connect(m_penExpandable->toolButton(), &QPushButton::clicked, this, [this]() {
        m_ocrExpandable->setExpanded(false);
        expandToolButton(ToolType::Pen);
        emit toolSelected(ToolType::Pen);
        m_penSubToolbar->showPressureSettings(m_penExpandable->toolButton());
    });
    connect(m_markerExpandable->toolButton(), &QPushButton::clicked, this, [this]() {
        expandToolButton(ToolType::Marker);
        emit toolSelected(ToolType::Marker);
    });
    connect(m_eraserExpandable->toolButton(), &QPushButton::clicked, this, [this]() {
        expandToolButton(ToolType::Eraser);
        emit toolSelected(ToolType::Eraser);
    });
    connect(m_lassoButton, &QPushButton::clicked, this, [this]() {
        expandToolButton(ToolType::Lasso);
        emit toolSelected(ToolType::Lasso);
    });
    connect(m_objectImageButton, &QPushButton::clicked, this, [this]() {
        setObjectInsertMode(DocumentViewport::ObjectInsertMode::Image);
        expandToolButton(ToolType::ObjectSelect);
        emit objectInsertModeSelected(DocumentViewport::ObjectInsertMode::Image);
        emit toolSelected(ToolType::ObjectSelect);
    });
    connect(m_objectLinkButton, &QPushButton::clicked, this, [this]() {
        setObjectInsertMode(DocumentViewport::ObjectInsertMode::Link);
        expandToolButton(ToolType::ObjectSelect);
        emit objectInsertModeSelected(DocumentViewport::ObjectInsertMode::Link);
        emit toolSelected(ToolType::ObjectSelect);
    });
    connect(m_objectTextButton, &QPushButton::clicked, this, [this]() {
        setObjectInsertMode(DocumentViewport::ObjectInsertMode::Text);
        expandToolButton(ToolType::ObjectSelect);
        emit objectInsertModeSelected(DocumentViewport::ObjectInsertMode::Text);
        emit toolSelected(ToolType::ObjectSelect);
    });
    connect(m_textExpandable->toolButton(), &QPushButton::clicked, this, [this]() {
        expandToolButton(ToolType::Highlighter);
        emit toolSelected(ToolType::Highlighter);
    });
    connect(m_panButton, &QPushButton::clicked, this, [this]() {
        expandToolButton(ToolType::Pan);
        emit toolSelected(ToolType::Pan);
    });

    connect(m_straightLineButton, &ToggleButton::toggled,
            this, &Toolbar::straightLineToggled);

    connect(m_undoButton, &QPushButton::clicked,
            this, &Toolbar::undoClicked);
    connect(m_redoButton, &QPushButton::clicked,
            this, &Toolbar::redoClicked);

    connect(m_touchGestureButton, &ThreeStateButton::stateChanged,
            this, &Toolbar::touchGestureModeChanged);
}

void Toolbar::expandToolButton(ToolType tool)
{
    if (m_currentTool == tool)
        return;

    // Sync shared state when switching between Marker/Highlighter
    SubToolbar* newSub = nullptr;
    ExpandableToolButton* newExp = expandableForTool(tool);

    switch (tool) {
        case ToolType::Pen:       newSub = m_penSubToolbar; break;
        case ToolType::Marker:    newSub = m_markerSubToolbar; break;
        case ToolType::Eraser:    newSub = m_eraserSubToolbar; break;
        case ToolType::Highlighter: newSub = m_highlighterSubToolbar; break;
        default: break;
    }

    collapseAllToolButtons();

    if (newSub) {
        newSub->syncSharedState();
    }
    if (newExp) {
        newExp->setExpanded(true);
    }

    m_currentTool = tool;

    m_scrollContent->layout()->activate();
}

void Toolbar::collapseAllToolButtons()
{
    m_penExpandable->setExpanded(false);
    m_markerExpandable->setExpanded(false);
    m_eraserExpandable->setExpanded(false);
    m_textExpandable->setExpanded(false);
}

void Toolbar::onOcrExpanded(bool expanded)
{
    ExpandableToolButton* toolExp = expandableForTool(m_currentTool);
    if (!toolExp) return;

    if (expanded)
        toolExp->setExpanded(false);
    else
        toolExp->setExpanded(true);

    m_scrollContent->layout()->activate();
}

ExpandableToolButton* Toolbar::expandableForTool(ToolType tool) const
{
    switch (tool) {
        case ToolType::Pen:          return m_penExpandable;
        case ToolType::Marker:       return m_markerExpandable;
        case ToolType::Eraser:       return m_eraserExpandable;
        case ToolType::Highlighter:  return m_textExpandable;
        default: return nullptr;
    }
}

void Toolbar::setCurrentTool(ToolType tool)
{
    m_toolGroup->blockSignals(true);

    ExpandableToolButton* exp = expandableForTool(tool);
    QWidget* selected = nullptr;
    if (tool == ToolType::ObjectSelect) {
        switch (m_objectInsertMode) {
        case DocumentViewport::ObjectInsertMode::Image:
            m_objectImageButton->setChecked(true);
            selected = m_objectImageButton;
            break;
        case DocumentViewport::ObjectInsertMode::Link:
            m_objectLinkButton->setChecked(true);
            selected = m_objectLinkButton;
            break;
        case DocumentViewport::ObjectInsertMode::Text:
            m_objectTextButton->setChecked(true);
            selected = m_objectTextButton;
            break;
        }
    } else if (exp) {
        exp->toolButton()->setChecked(true);
        selected = exp->toolButton();
    } else if (tool == ToolType::Lasso) {
        m_lassoButton->setChecked(true);
        selected = m_lassoButton;
    } else if (tool == ToolType::Pan) {
        m_panButton->setChecked(true);
        selected = m_panButton;
    }

    m_toolGroup->blockSignals(false);

    expandToolButton(tool);
    revealWidget(selected);
}

void Toolbar::setObjectInsertMode(DocumentViewport::ObjectInsertMode mode)
{
    m_objectInsertMode = mode;
    if (m_currentTool != ToolType::ObjectSelect)
        return;

    m_toolGroup->blockSignals(true);
    QWidget* selected = nullptr;
    switch (mode) {
    case DocumentViewport::ObjectInsertMode::Image:
        m_objectImageButton->setChecked(true);
        selected = m_objectImageButton;
        break;
    case DocumentViewport::ObjectInsertMode::Link:
        m_objectLinkButton->setChecked(true);
        selected = m_objectLinkButton;
        break;
    case DocumentViewport::ObjectInsertMode::Text:
        m_objectTextButton->setChecked(true);
        selected = m_objectTextButton;
        break;
    }
    m_toolGroup->blockSignals(false);

    collapseAllToolButtons();
    revealWidget(selected);
}

void Toolbar::setTouchGestureMode(int mode)
{
    m_touchGestureButton->setState(mode);
}

void Toolbar::updateTheme(bool darkMode)
{
    QPalette sysPalette = QGuiApplication::palette();
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, sysPalette.color(QPalette::Window));
    setPalette(pal);

    ButtonStyles::applyToWidget(this, darkMode);

    // Update expandable tool buttons
    m_penExpandable->setDarkMode(darkMode);
    m_markerExpandable->setDarkMode(darkMode);
    m_eraserExpandable->setDarkMode(darkMode);
    m_textExpandable->setDarkMode(darkMode);
    m_ocrExpandable->setDarkMode(darkMode);

    // Update subtoolbars
    m_penSubToolbar->setDarkMode(darkMode);
    m_markerSubToolbar->setDarkMode(darkMode);
    m_eraserSubToolbar->setDarkMode(darkMode);
    m_highlighterSubToolbar->setDarkMode(darkMode);
    m_ocrSubToolbar->setDarkMode(darkMode);

    // Update plain buttons
    m_straightLineButton->setDarkMode(darkMode);
    m_lassoButton->setDarkMode(darkMode);
    m_objectImageButton->setDarkMode(darkMode);
    m_objectLinkButton->setDarkMode(darkMode);
    m_objectTextButton->setDarkMode(darkMode);
    m_panButton->setDarkMode(darkMode);
    m_undoButton->setDarkMode(darkMode);
    m_redoButton->setDarkMode(darkMode);
    m_touchGestureButton->setDarkMode(darkMode);

    update();
}

QSize Toolbar::minimumSizeHint() const
{
    return QSize(MIN_TOOLBAR_WIDTH, TOOLBAR_HEIGHT);
}

void Toolbar::revealWidget(QWidget* widget)
{
    if (!widget) return;
    m_scrollContent->layout()->activate();
    const auto* horizontal = m_scrollArea->horizontalScrollBar();
    if (horizontal->maximum() > horizontal->minimum()) {
        m_scrollArea->ensureWidgetVisible(widget, 4, 0);
    }
}

void Toolbar::installWheelFilter(QWidget* root)
{
    // Popup controls (especially the pressure slider) keep their own wheel
    // behavior, even though the toolbar is their QObject owner.
    if (root->isWindow() || qobject_cast<QAbstractSlider*>(root) || qobject_cast<QAbstractSpinBox*>(root))
        return;
    root->installEventFilter(this);
    for (auto* child : root->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
        installWheelFilter(child);
}

bool Toolbar::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Wheel) {
        auto* horizontal = m_scrollArea->horizontalScrollBar();
        if (horizontal->maximum() > horizontal->minimum()) {
            const auto* wheel = static_cast<QWheelEvent*>(event);
            const auto dominantAxis = [](const QPoint& delta) {
                return qAbs(delta.x()) > qAbs(delta.y()) ? delta.x() : delta.y();
            };
            int pixels = dominantAxis(wheel->pixelDelta());
            if (wheel->pixelDelta().isNull()) {
                const int angle = dominantAxis(wheel->angleDelta());
                if (angle != 0) {
                    constexpr qreal pixelsPerNotch = 48;
                    const int distance = qMax(1, qRound(qAbs(angle) * pixelsPerNotch / 120));
                    pixels = angle > 0 ? distance : -distance;
                }
            }
            if (pixels != 0) {
                QScroller::scroller(m_scrollArea->viewport())->stop();
                horizontal->setValue(horizontal->value() - pixels);
            }
            event->accept();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void Toolbar::setUndoEnabled(bool enabled)
{
    m_undoButton->setEnabled(enabled);
}

void Toolbar::setRedoEnabled(bool enabled)
{
    m_redoButton->setEnabled(enabled);
}

void Toolbar::setStraightLineMode(bool enabled)
{
    m_straightLineButton->blockSignals(true);
    m_straightLineButton->setChecked(enabled);
    m_straightLineButton->blockSignals(false);
}

void Toolbar::onTabChanged(int newTabId, int oldTabId)
{
    // Save state for old tab across all subtoolbars
    if (oldTabId >= 0) {
        m_penSubToolbar->saveTabState(oldTabId);
        m_markerSubToolbar->saveTabState(oldTabId);
        m_highlighterSubToolbar->saveTabState(oldTabId);
        m_eraserSubToolbar->saveTabState(oldTabId);
        m_ocrSubToolbar->saveTabState(oldTabId);
    }

    // Restore state for new tab across all subtoolbars
    if (newTabId >= 0) {
        m_penSubToolbar->restoreTabState(newTabId);
        m_markerSubToolbar->restoreTabState(newTabId);
        m_highlighterSubToolbar->restoreTabState(newTabId);
        m_eraserSubToolbar->restoreTabState(newTabId);
        m_ocrSubToolbar->restoreTabState(newTabId);
    }
}

void Toolbar::clearTabState(int tabId)
{
    m_penSubToolbar->clearTabState(tabId);
    m_markerSubToolbar->clearTabState(tabId);
    m_highlighterSubToolbar->clearTabState(tabId);
    m_eraserSubToolbar->clearTabState(tabId);
    m_ocrSubToolbar->clearTabState(tabId);
}

void Toolbar::setOcrAvailable(bool available)
{
    // Always keep the expandable trigger enabled so users can access cached
    // OCR text even on platforms without an OCR engine.
    m_ocrExpandable->toolButton()->setEnabled(true);
    m_ocrSubToolbar->setOcrAvailable(available);
    if (!available) {
        m_ocrExpandable->toolButton()->setToolTip(
            tr("OCR - View cached text (engine unavailable on this platform)"));
    } else {
        m_ocrExpandable->toolButton()->setToolTip(tr("OCR - Text Recognition"));
    }
}

void Toolbar::setOcrConfidenceSupported(bool supported)
{
    m_ocrSubToolbar->setConfidenceSupported(supported);
}
