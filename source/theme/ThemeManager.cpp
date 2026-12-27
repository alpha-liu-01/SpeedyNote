// ============================================================================
// ThemeManager - Implementation
// ============================================================================

#include "ThemeManager.h"

#include "../app/Settings.h"
#include "../platform/PlatformServices.h"

#include <QGuiApplication>
#include <QPalette>
#include <QStyleHints>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QInputDevice>
#endif

ThemeManager& ThemeManager::instance()
{
    static ThemeManager* const manager = new ThemeManager;  // windows ask until the very end
    return *manager;
}

ThemeManager::ThemeManager() = default;

void ThemeManager::start()
{
    if (m_started) {
        return;
    }
    m_started = true;

    Settings& settings = Settings::instance();
    const auto again = [this] { refresh(); };
    settings.onChange(Option::look, this, again);
    settings.onChange(Option::style, this, again);
    settings.onChange(Option::controlSize, this, again);
    settings.onChange(Option::useCustomAccentColor, this, again);
    settings.onChange(Option::customAccentColor, this, again);
    connect(&PlatformServices::instance(), &PlatformServices::lookChanged, this, again);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, again);
#endif
    // Some systems say nothing when their accent changes. By then another app was in front.
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive) {
            refresh();
        }
    });
    refresh();
}

// ===== Light or dark =====

ThemeManager::Look ThemeManager::look() const
{
    const QString look = Settings::get(Option::look);
    return look == QLatin1String("light")  ? Look::Light
           : look == QLatin1String("dark") ? Look::Dark
                                           : Look::System;
}

void ThemeManager::setLook(Look look)
{
    Settings::set(Option::look, look == Look::Light  ? QStringLiteral("light")
                                : look == Look::Dark ? QStringLiteral("dark")
                                                     : QStringLiteral("system"));
}

bool ThemeManager::isDark() const
{
    return m_started ? m_dark : findDark();
}

bool ThemeManager::findDark() const
{
    if (m_started && look() != Look::System) {
        return look() == Look::Dark;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (m_started) {
        const Qt::ColorScheme scheme = QGuiApplication::styleHints()->colorScheme();
        if (scheme != Qt::ColorScheme::Unknown) {
            return scheme == Qt::ColorScheme::Dark;
        }
    }
#endif
    return PlatformServices::isPaletteDark();
}

void ThemeManager::refresh()
{
    if (m_refreshing) {
        return;  // what is done here has the system report a change
    }
    m_refreshing = true;
    PlatformServices& system = PlatformServices::instance();

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Also for what the system draws: title bars, menus, file dialogs
    QStyleHints* hints = QGuiApplication::styleHints();
    const Qt::ColorScheme wanted = look() == Look::Light  ? Qt::ColorScheme::Light
                                   : look() == Look::Dark ? Qt::ColorScheme::Dark
                                                          : Qt::ColorScheme::Unknown;
    if (m_requested != int(wanted)) {
        m_requested = int(wanted);
        hints->setColorScheme(wanted);
    }
#endif
    if (look() == Look::System) {
        system.clearLook();  // or it would be our own palette that is asked
    }
    m_dark = findDark();
    m_dense = findDense();
    system.applyLook(m_dark);

    const State now = state();
    const bool different = !(now == m_last);
    m_last = now;
    m_refreshing = false;
    if (different) {
        m_style.reset();
    }
    if (different || m_told != look()) {
        // Android may have to give up our choice before it says what the system's is
        tellWindow();
    }
    if (different) {
        emit changed();
    }
}

ThemeManager::State ThemeManager::state() const
{
    return {m_dark, m_dense, widgetAccent(), chosenAccent(), Settings::get(Option::style)};
}

// ===== Accent =====

QColor ThemeManager::widgetAccent() const
{
    if (Settings::get(Option::useCustomAccentColor)) {
        const QColor color(Settings::get(Option::customAccentColor));
        return color.isValid() ? color : QColor(Option::customAccentColor.fallback);
    }
    const QPalette palette = QGuiApplication::palette();
    const QColor highlight = palette.color(QPalette::Highlight);
#if defined(Q_OS_LINUX)  // Android, too
    // Qt's generic fallback Highlight is #0078d7 (Windows 10's blue), used when
    // the platform provides no real accent color (lightweight Linux DEs, Android).
    // Replace with SpeedyNote's own light/dark defaults.
    if (highlight == QColor(0, 120, 215)) {
        return isDark() ? QColor(0x31, 0x68, 0x82) : QColor(0xcf, 0xff, 0xf5);
    }
#endif
    return highlight;
}

QColor ThemeManager::chosenAccent()
{
    if (Settings::get(Option::useCustomAccentColor)) {
        return QColor(Settings::get(Option::customAccentColor));
    }
    return PlatformServices::instance().accent();
}

// ===== Style =====

const Style& ThemeManager::style() const
{
    if (!m_style) {
        m_style = Style::load(Settings::get(Option::style)).withAccent(chosenAccent());
    }
    return *m_style;
}

void ThemeManager::readStyleAgain()
{
    m_style.reset();
    tellWindow();
    emit changed();
}

bool ThemeManager::findDense()
{
    const QString size = Settings::get(Option::controlSize);
    if (size != QLatin1String("auto")) {
        return size == QLatin1String("dense");
    }
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    return false;
#else
    for (const QInputDevice* device : QInputDevice::devices()) {
        if (device->type() == QInputDevice::DeviceType::TouchScreen) {
            return false;
        }
    }
    return true;
#endif
}

void ThemeManager::setNewUi(bool on)
{
    m_newUi = on;
    tellWindow();
}

void ThemeManager::tellWindow()
{
    m_told = look();
    const QColor color = m_newUi ? style().color(Style::Role::Page, m_dark)
                                 : QGuiApplication::palette().color(QPalette::Window);
    PlatformServices::instance().setWindowColor(color, m_dark, look() == Look::System);
}
