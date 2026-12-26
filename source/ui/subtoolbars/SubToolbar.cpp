#include "SubToolbar.h"

#include "../widgets/ColorPresetButton.h"
#include "../widgets/ThicknessPresetButton.h"

#include <QApplication>
#include <QColorDialog>
#include <QFrame>
#include <QPalette>

SubToolbar::SubToolbar(QWidget* parent)
    : QWidget(parent)
{
    setFixedHeight(36);

    m_layout = new QHBoxLayout(this);
    m_layout->setContentsMargins(PADDING_LEFT, 0, PADDING_RIGHT, 0);
    m_layout->setSpacing(4);
    m_layout->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    // Transparent background -- the parent ExpandableToolButton handles painting
    // Scoped by object name so child dialogs don't inherit transparent bg
    setAttribute(Qt::WA_TranslucentBackground, true);
    setObjectName("SubToolbarWidget");
    setStyleSheet("#SubToolbarWidget { background: transparent; }");

    m_own = new ToolChoice(this);
    setChoice(nullptr);
}

// ===== What it shows =====

void SubToolbar::setChoice(ToolChoice* choice)
{
    disconnect(m_choiceChanged);
    m_choice = choice ? choice : m_own;
    m_choiceChanged = connect(m_choice, &ToolChoice::changed, this, &SubToolbar::refresh);
    refresh();
}

void SubToolbar::refresh()
{
    const ToolState& tools = ToolState::instance();
    for (int i = 0; i < PRESETS; ++i) {
        if (ColorPresetButton* button = m_colorButtons[i]) {
            const QList<QColor>& colors = tools.colors(m_colorKit);
            button->setVisible(i < colors.size());
            button->setColor(colors.value(i));
            button->setSelected(i == choice().colorIndex(m_colorKit));
        }
        if (ThicknessPresetButton* button = m_widthButtons[i]) {
            const QList<ToolState::Width>& widths = tools.widths(m_widthKit);
            button->setVisible(m_widthsVisible && i < widths.size());
            button->setThickness(widths.value(i).width);
            button->setSelected(i == choice().widthIndex(m_widthKit));
            if (m_colorButtons[0]) {
                button->setLineColor(choice().color(m_colorKit));
            }
        }
    }
}

void SubToolbar::setWidthsVisible(bool visible)
{
    m_widthsVisible = visible;
}

void SubToolbar::addColorButtons(Kit kit, const QString& tip, const QString& dialogTitle)
{
    m_colorKit = kit;
    for (int i = 0; i < PRESETS; ++i) {
        auto* button = m_colorButtons[i] = new ColorPresetButton(this);
        button->setToolTip(tip.arg(i + 1));
        addWidget(button);
        connect(button, &ColorPresetButton::clicked, this, [this, i] { choice().pickColor(m_colorKit, i); });
        connect(button, &ColorPresetButton::editRequested, this, [this, i, dialogTitle] { editColor(i, dialogTitle); });
    }
}

void SubToolbar::addWidthButtons(Kit kit, const QString& tip, const QString& dialogTitle)
{
    m_widthKit = kit;
    for (int i = 0; i < PRESETS; ++i) {
        auto* button = m_widthButtons[i] = new ThicknessPresetButton(this);
        button->setToolTip(tip.arg(i + 1));
        button->setLineColor(QColor(0x80, 0x80, 0x80));  // the eraser has no color
        addWidget(button);
        connect(button, &ThicknessPresetButton::clicked, this, [this, i] { choice().pickWidth(m_widthKit, i); });
        connect(button, &ThicknessPresetButton::editRequested, this,
                [this, i, dialogTitle] { editWidth(i, dialogTitle); });
    }
}

void SubToolbar::editColor(int index, const QString& dialogTitle)
{
    ToolState& tools = ToolState::instance();
    // Invalid if canceled, which changes nothing
    tools.setColor(m_colorKit, index, QColorDialog::getColor(tools.colors(m_colorKit).value(index), this, dialogTitle));
}

void SubToolbar::editWidth(int index, const QString& dialogTitle)
{
    ToolState& tools = ToolState::instance();
    const Kit kit = m_widthKit;
    const ToolState::Width before = tools.widths(kit).value(index);
    const bool eraser = kit == Kit::WholeEraser || kit == Kit::PartialEraser;
    ThicknessEditDialog dialog(before.width, eraser ? ToolState::kMinEraser : 0.5,
                               eraser ? ToolState::kMaxEraser : 50.0, kit == Kit::Pen ? before.min : -1.0, this);
    dialog.setWindowTitle(dialogTitle);
    if (dialog.exec() == QDialog::Accepted) {
        tools.setWidth(kit, index, {dialog.thickness(), qMax(0.0, dialog.minWidth())});
    }
}

QFrame* SubToolbar::addSeparator()
{
    QFrame* separator = new QFrame(this);
    separator->setFrameShape(QFrame::VLine);
    separator->setFrameShadow(QFrame::Plain);
    separator->setFixedWidth(2);
    separator->setFixedHeight(SEPARATOR_HEIGHT);

    if (isDarkMode()) {
        separator->setStyleSheet("background-color: #4d4d4d; border: none;");
    } else {
        separator->setStyleSheet("background-color: #D0D0D0; border: none;");
    }

    m_layout->addWidget(separator, 0, Qt::AlignVCenter);
    return separator;
}

void SubToolbar::addWidget(QWidget* widget)
{
    if (widget) {
        m_layout->addWidget(widget, 0, Qt::AlignVCenter);
    }
}

void SubToolbar::addStretch()
{
    m_layout->addStretch();
}

bool SubToolbar::isDarkMode() const
{
    const QPalette& pal = QApplication::palette();
    const QColor windowColor = pal.color(QPalette::Window);

    const qreal luminance = 0.299 * windowColor.redF()
                          + 0.587 * windowColor.greenF()
                          + 0.114 * windowColor.blueF();

    return luminance < 0.5;
}

void SubToolbar::setDarkMode(bool darkMode)
{
    const auto frames = findChildren<QFrame*>();
    for (QFrame* frame : frames) {
        if (frame->frameShape() == QFrame::VLine) {
            if (darkMode) {
                frame->setStyleSheet("background-color: #4d4d4d; border: none;");
            } else {
                frame->setStyleSheet("background-color: #D0D0D0; border: none;");
            }
        }
    }
}
