#pragma once

// ============================================================================
// AppPalette - Colours of the widgets where the system gives Qt none
// ============================================================================
// Android and iOS, and Windows in dark mode. Elsewhere Qt asks the desktop.
// ============================================================================

#include <QPalette>

namespace AppPalette {

inline QPalette dark()
{
    const QColor darkGray(53, 53, 53);
    const QColor gray(128, 128, 128);
    const QColor accent(0x31, 0x68, 0x82);

    QPalette p;
    p.setColor(QPalette::Window, QColor(45, 45, 45));
    p.setColor(QPalette::WindowText, Qt::white);
    p.setColor(QPalette::Base, QColor(35, 35, 35));
    p.setColor(QPalette::AlternateBase, darkGray);
    p.setColor(QPalette::Text, Qt::white);
    p.setColor(QPalette::ToolTipBase, QColor(60, 60, 60));
    p.setColor(QPalette::ToolTipText, Qt::white);
    p.setColor(QPalette::Button, darkGray);
    p.setColor(QPalette::ButtonText, Qt::white);
    p.setColor(QPalette::Light, QColor(80, 80, 80));
    p.setColor(QPalette::Midlight, QColor(65, 65, 65));
    p.setColor(QPalette::Dark, QColor(35, 35, 35));
    p.setColor(QPalette::Mid, QColor(50, 50, 50));
    p.setColor(QPalette::Shadow, QColor(20, 20, 20));
    p.setColor(QPalette::BrightText, Qt::red);
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::LinkVisited, accent.lighter());
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::PlaceholderText, gray);

    p.setColor(QPalette::Disabled, QPalette::WindowText, gray);
    p.setColor(QPalette::Disabled, QPalette::Text, gray);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, gray);
    p.setColor(QPalette::Disabled, QPalette::Base, QColor(50, 50, 50));
    p.setColor(QPalette::Disabled, QPalette::Button, QColor(50, 50, 50));
    p.setColor(QPalette::Disabled, QPalette::Highlight, QColor(80, 80, 80));
    return p;
}

inline QPalette light(const QColor& highlight, const QColor& highlightedText)
{
    const QColor lightGray(240, 240, 240);
    const QColor gray(160, 160, 160);
    const QColor link(0, 120, 215);

    QPalette p;
    p.setColor(QPalette::Window, lightGray);
    p.setColor(QPalette::WindowText, Qt::black);
    p.setColor(QPalette::Base, Qt::white);
    p.setColor(QPalette::AlternateBase, lightGray);
    p.setColor(QPalette::Text, Qt::black);
    p.setColor(QPalette::ToolTipBase, QColor(255, 255, 220));
    p.setColor(QPalette::ToolTipText, Qt::black);
    p.setColor(QPalette::Button, lightGray);
    p.setColor(QPalette::ButtonText, Qt::black);
    p.setColor(QPalette::Light, Qt::white);
    p.setColor(QPalette::Midlight, QColor(227, 227, 227));
    p.setColor(QPalette::Dark, QColor(160, 160, 160));
    p.setColor(QPalette::Mid, QColor(200, 200, 200));
    p.setColor(QPalette::Shadow, QColor(105, 105, 105));
    p.setColor(QPalette::BrightText, Qt::red);
    p.setColor(QPalette::Link, link);
    p.setColor(QPalette::LinkVisited, link.darker());
    p.setColor(QPalette::Highlight, highlight);
    p.setColor(QPalette::HighlightedText, highlightedText);
    p.setColor(QPalette::PlaceholderText, gray);

    p.setColor(QPalette::Disabled, QPalette::WindowText, gray);
    p.setColor(QPalette::Disabled, QPalette::Text, gray);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, gray);
    p.setColor(QPalette::Disabled, QPalette::Base, lightGray);
    p.setColor(QPalette::Disabled, QPalette::Button, lightGray);
    p.setColor(QPalette::Disabled, QPalette::Highlight, QColor(180, 180, 180));
    return p;
}

} // namespace AppPalette
