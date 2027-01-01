// ============================================================================
// LinuxServices - The accent colour of KDE, GNOME and others, Plasma's colour scheme, and whether it is dark
// ============================================================================
// They all say it through the desktop portal, which also works inside a Flatpak. Qt asks
// there for light or dark as well, but only on some desktops: not on Sway, for example.
// ============================================================================

#include "PlatformServices.h"

#include <QFile>
#include <QDir>
#include <QApplication>
#include <QColor>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QMap>
#include <QTimer>

#include <optional>
#include <tuple>
#include <utility>

namespace {

const QString kService = QStringLiteral("org.freedesktop.portal.Desktop");
const QString kPath = QStringLiteral("/org/freedesktop/portal/desktop");
const QString kSettings = QStringLiteral("org.freedesktop.portal.Settings");
const QString kGroup = QStringLiteral("org.freedesktop.appearance");
const QString kAccent = QStringLiteral("accent-color");
const QString kScheme = QStringLiteral("color-scheme");
/// Only Plasma's portal has these. They are what is in ~/.config/kdeglobals.
const QString kPlasma = QStringLiteral("org.kde.kdeglobals.");
const QString kColors = kPlasma + QStringLiteral("Colors:");
const QString kGeneral = kPlasma + QStringLiteral("General");
using Groups = QMap<QString, QVariantMap>;
/// The start waits so long for the answer, in ms, or the first picture would have another colour
constexpr int kPatience = 150;

/// Each colour of a scheme is told on its own. In ms
constexpr int kAllOfThem = 80;

/// "61,174,233", maybe with a fourth number, or "#3daee9"
QColor colorFromText(const QString& text)
{
    const QStringList parts = text.split(QLatin1Char(','));
    if (parts.size() < 3) {
        return QColor(text);
    }
    int values[3] = {};
    for (int i = 0; i < 3; ++i) {
        bool ok = false;
        values[i] = parts[i].trimmed().toInt(&ok);
        if (!ok || values[i] < 0 || values[i] > 255) {
            return {};
        }
    }
    return QColor(values[0], values[1], values[2]);
}

/// Three numbers from 0 to 1. Others mean that the user has chosen none.
QColor colorFrom(const QVariant& value)
{
    if (!value.canConvert<QDBusArgument>()) {
        return {};
    }
    const auto argument = value.value<QDBusArgument>();
    if (argument.currentSignature() != QLatin1String("(ddd)")) {
        return {};
    }
    double r = -1, g = -1, b = -1;
    argument.beginStructure();
    argument >> r >> g >> b;
    argument.endStructure();
    const auto fits = [](double v) { return v >= 0.0 && v <= 1.0; };
    return fits(r) && fits(g) && fits(b) ? QColor::fromRgbF(float(r), float(g), float(b)) : QColor();
}

class LinuxServices final : public PlatformServices
{
    Q_OBJECT

public:
    void start(QApplication&) override
    {
        QDBusConnection bus = QDBusConnection::sessionBus();
        if (!bus.isConnected()) {
            return;
        }
        bus.connect(kService, kPath, kSettings, QStringLiteral("SettingChanged"), this,
                    SLOT(settingChanged(QString, QString, QDBusVariant)));
        // Plasma says this when another scheme has been chosen, outside of a Flatpak
        bus.connect(QString(), QStringLiteral("/KGlobalSettings"), QStringLiteral("org.kde.KGlobalSettings"),
                    QStringLiteral("notifyChange"), this, SLOT(readLater()));
        m_later.setSingleShot(true);
        m_later.setInterval(kAllOfThem);
        connect(&m_later, &QTimer::timeout, this, &LinuxServices::ask);
        const QDBusMessage answer = bus.call(question(), QDBus::Block, kPatience);
        if (answer.type() == QDBusMessage::ReplyMessage) {
            take(answer);
        } else if (answer.errorName() == QLatin1String("org.freedesktop.DBus.Error.NoReply")) {
            // It is only slow, maybe because it is being started
            ask();
        }
    }

    QColor accent() const override { return m_accent; }
    std::optional<bool> isDark() const override { return m_dark; }
    Scheme scheme() const override { return m_scheme; }

    Power power() const override
    {
        const auto read = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? QString::fromLatin1(file.readAll()).trimmed() : QString();
        };
        Power power;
        const QDir folder(QStringLiteral("/sys/class/power_supply"));
        for (const QString& name : folder.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString at = folder.filePath(name) + QLatin1Char('/');
            // That of a mouse or a pen says "Device"
            if (read(at + QStringLiteral("type")) != QLatin1String("Battery") || read(at + QStringLiteral("scope")) == QLatin1String("Device")) {
                continue;
            }
            bool ok = false;
            if (const int percent = read(at + QStringLiteral("capacity")).toInt(&ok); ok) {
                power.percent = qMax(power.percent, percent);
                power.plugged = power.plugged || read(at + QStringLiteral("status")) != QLatin1String("Discharging");
            }
        }
        return power;
    }

private slots:
    void settingChanged(const QString& group, const QString& key, const QDBusVariant& value)
    {
        if (group == kGroup && set(key, value.variant())) {
            emit lookChanged();
        }
        if (group.startsWith(kPlasma) || (group == kGroup && m_scheme.window.isValid())) {
            readLater();
        }
    }
    void readLater() { m_later.start(); }

private:
    static QDBusMessage question()
    {
        QDBusMessage call = QDBusMessage::createMethodCall(kService, kPath, kSettings, QStringLiteral("ReadAll"));
        call << QStringList{kGroup, kColors + QLatin1Char('*'), kGeneral};
        return call;
    }

    void ask()
    {
        auto* const later = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(question()), this);
        connect(later, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher* watcher) {
            if (!watcher->isError() && take(watcher->reply())) {
                emit lookChanged();
            }
            watcher->deleteLater();
        });
    }

    bool take(const QDBusMessage& answer)
    {
        const Groups groups = qdbus_cast<Groups>(answer.arguments().value(0));
        const QVariantMap all = groups.value(kGroup);
        const bool scheme = takeScheme(groups);
        const bool accent = set(kAccent, all.value(kAccent));
        return set(kScheme, all.value(kScheme)) || accent || scheme;
    }

    /// @return whether that is something new
    bool takeScheme(const Groups& groups)
    {
        const auto color = [&groups](const char* of, const char* what) {
            return colorFromText(groups.value(kColors + QLatin1String(of)).value(QLatin1String(what)).toString());
        };
        Scheme now;
        now.window = color("Window", "BackgroundNormal");
        now.text = color("Window", "ForegroundNormal");
        now.dim = color("Window", "ForegroundInactive");
        now.negative = color("Window", "ForegroundNegative");
        now.view = color("View", "BackgroundNormal");
        now.button = color("Button", "BackgroundNormal");
        now.header = color("Header", "BackgroundNormal");
        now.accent = color("Selection", "BackgroundNormal");
        now.accentInk = color("Selection", "ForegroundNormal");
        // "Noto Sans,10,-1,5,..."
        now.font = groups.value(kGeneral).value(QStringLiteral("font")).toString().section(QLatin1Char(','), 0, 0).trimmed();
        const auto all = [](const Scheme& s) {
            return std::tie(s.window, s.text, s.dim, s.negative, s.view, s.button, s.header, s.accent, s.accentInk, s.font);
        };
        const bool other = all(now) != all(m_scheme);
        m_scheme = now;
        return other;
    }

    /// @return whether that is something new
    bool set(const QString& key, const QVariant& value)
    {
        if (key == kAccent) {
            const QColor now = colorFrom(value);
            return std::exchange(m_accent, now) != now;
        }
        if (key == kScheme) {
            const uint said = value.toUInt();  // 1: dark, 2: light, 0: as the app likes
            const std::optional<bool> now = said == 1 || said == 2 ? std::optional<bool>(said == 1) : std::nullopt;
            return std::exchange(m_dark, now) != now;
        }
        return false;
    }

    QColor m_accent;
    std::optional<bool> m_dark;
    Scheme m_scheme;
    QTimer m_later;
};

} // namespace

std::unique_ptr<PlatformServices> makePlatformServices()
{
    return std::make_unique<LinuxServices>();
}

#include "LinuxServices.moc"
