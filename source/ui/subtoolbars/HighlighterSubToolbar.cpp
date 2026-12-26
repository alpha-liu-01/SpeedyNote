#include "HighlighterSubToolbar.h"
#include "../widgets/ModeToggleButton.h"

#include <QAction>
#include <QIcon>
#include <QMenu>
#include <QSignalBlocker>
#include <QToolButton>

namespace {

QIcon styleIcon(HighlightStyle style, bool dark)
{
    static const char* const kNames[] = {"highlight_none", "preset", "highlight_underline", "highlight_dotted"};
    return QIcon(QStringLiteral(":/resources/icons/%1%2.png")
                     .arg(QLatin1String(kNames[int(style)]), dark ? QStringLiteral("_reversed") : QString()));
}

void setQuietly(ModeToggleButton* toggle, bool second)
{
    const QSignalBlocker quiet(toggle);
    toggle->setCurrentMode(second ? 1 : 0);
}

} // namespace

HighlighterSubToolbar::HighlighterSubToolbar(QWidget* parent)
    : SubToolbar(parent)
{
    ToolState& tools = ToolState::instance();

    addColorButtons(Kit::Highlighter, tr("Color preset %1 (click to select, click again to edit)"),
                    tr("Select Highlighter Color"));
    addSeparator();

    m_highlightToggle = new ModeToggleButton(this);
    m_highlightToggle->setModeIconNames("highlight_none", "marker");
    m_highlightToggle->setDarkMode(isDarkMode());
    m_highlightToggle->setModeToolTips(
        tr("Select text only (click to highlight on release)"),
        tr("Highlight on release (click to select text only)")
    );
    addWidget(m_highlightToggle);
    connect(m_highlightToggle, &ModeToggleButton::modeChanged, this,
            [&tools](int mode) { tools.setHighlightOnRelease(mode == 1); });

    m_styleButton = new QToolButton(this);
    m_styleButton->setPopupMode(QToolButton::InstantPopup);
    m_styleButton->setToolTip(tr("Auto-highlight style"));
    m_styleButton->setFixedSize(28, 28);
    m_styleButton->setIconSize(QSize(20, 20));
    m_styleMenu = new QMenu(m_styleButton);
    const auto addStyle = [this, &tools](HighlightStyle style, const QString& name) {
        QAction* action = m_styleActions[int(style)] = m_styleMenu->addAction(name);
        action->setCheckable(true);
        connect(action, &QAction::triggered, this, [this, &tools, style] {
            // Asking for a style is asking to highlight
            tools.setHighlightOnRelease(true);
            tools.setHighlightStyle(style);
            refresh();  // the click has turned the check mark, also if nothing changed
        });
    };
    addStyle(HighlightStyle::Cover, tr("Cover text"));
    addStyle(HighlightStyle::Underline, tr("Underline"));
    addStyle(HighlightStyle::DottedUnderline, tr("Dotted underline"));
    m_styleButton->setMenu(m_styleMenu);
    addWidget(m_styleButton);

    addSeparator();
    m_sourceToggle = new ModeToggleButton(this);
    m_sourceToggle->setModeIconNames("selection_pdf", "selection_ocr");
    m_sourceToggle->setDarkMode(isDarkMode());
    m_sourceToggle->setModeToolTips(
        tr("PDF text selection (click to switch to OCR text)"),
        tr("OCR text selection (click to switch to PDF text)")
    );
    addWidget(m_sourceToggle);
    connect(m_sourceToggle, &ModeToggleButton::modeChanged, this, [&tools](int mode) {
        tools.setHighlighterMode(mode == 1 ? HighlighterMode::Ocr : HighlighterMode::Pdf);
    });

    applyStyling();
    refresh();
}

void HighlighterSubToolbar::refresh()
{
    SubToolbar::refresh();
    const ToolState& tools = ToolState::instance();
    if (!m_sourceToggle) {
        return;  // still being made
    }
    setQuietly(m_highlightToggle, tools.highlightOnRelease());
    setQuietly(m_sourceToggle, tools.highlighterMode() == HighlighterMode::Ocr);
    m_styleButton->setIcon(styleIcon(tools.highlightStyle(), isDarkMode()));
    for (int i = 0; i < STYLES; ++i) {
        if (m_styleActions[i]) {
            m_styleActions[i]->setChecked(i == int(tools.highlightStyle()));
        }
    }
}

void HighlighterSubToolbar::setDarkMode(bool darkMode)
{
    SubToolbar::setDarkMode(darkMode);
    m_highlightToggle->setDarkMode(darkMode);
    m_sourceToggle->setDarkMode(darkMode);
    applyStyling();
    refresh();
}

void HighlighterSubToolbar::applyStyling()
{
    const bool dark = isDarkMode();
    for (int i = 0; i < STYLES; ++i) {
        if (m_styleActions[i]) {
            m_styleActions[i]->setIcon(styleIcon(HighlightStyle(i), dark));
        }
    }

    const QString btnBg  = dark ? QStringLiteral("#000000") : QStringLiteral("#ffffff");
    const QString btnHov = dark ? QStringLiteral("#333333") : QStringLiteral("#e0e0e0");
    m_styleButton->setStyleSheet(QStringLiteral(
        "QToolButton { background: %1; border: none; border-radius: 4px; }"
        "QToolButton:hover { background: %2; }"
        "QToolButton::menu-indicator { image: none; }"
    ).arg(btnBg, btnHov));

    const QString menuBg      = dark ? QStringLiteral("#1a1a1a") : QStringLiteral("#ffffff");
    const QString menuFg      = dark ? QStringLiteral("#e0e0e0") : QStringLiteral("#1a1a1a");
    const QString menuHoverBg = dark ? QStringLiteral("#333333") : QStringLiteral("#e0e0e0");
    const QString menuBdr     = dark ? QStringLiteral("#444")    : QStringLiteral("#ccc");
    m_styleMenu->setStyleSheet(QStringLiteral(
        "QMenu { background: %1; color: %2; border: 1px solid %3; }"
        "QMenu::item:selected { background: %4; }"
    ).arg(menuBg, menuFg, menuBdr, menuHoverBg));
}
