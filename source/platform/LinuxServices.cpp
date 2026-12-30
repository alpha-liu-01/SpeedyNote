// ============================================================================
// LinuxServices - The accent colour of KDE, GNOME and others, and whether it is dark
// ============================================================================
// They all say it through the desktop portal, which also works inside a Flatpak. Qt asks
// there for light or dark as well, but only on some desktops: not on Sway, for example.
// ============================================================================

#include "PlatformServices.h"

#include <QApplication>
#include <QColor>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QMap>

#include <optional>
#include <utility>

namespace {

const QString kService = QStringLiteral("org.freedesktop.portal.Desktop");
const QString kPath = QStringLiteral("/org/freedesktop/portal/desktop");
const QString kSettings = QStringLiteral("org.freedesktop.portal.Settings");
const QString kGroup = QStringLiteral("org.freedesktop.appearance");
const QString kAccent = QStringLiteral("accent-color");
const QString kScheme = QStringLiteral("color-scheme");
using Groups = QMap<QString, QVariantMap>;
/// The start waits so long for the answer, in ms, or the first picture would have another colour
constexpr int kPatience = 150;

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
        QDBusMessage call = QDBusMessage::createMethodCall(kService, kPath, kSettings, QStringLiteral("ReadAll"));
        call << QStringList{kGroup};
        const QDBusMessage answer = bus.call(call, QDBus::Block, kPatience);
        if (answer.type() == QDBusMessage::ReplyMessage) {
            take(answer);
        } else if (answer.errorName() == QLatin1String("org.freedesktop.DBus.Error.NoReply")) {
            // It is only slow, maybe because it is being started
            auto* const later = new QDBusPendingCallWatcher(bus.asyncCall(call), this);
            connect(later, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher* watcher) {
                if (!watcher->isError() && take(watcher->reply())) {
                    emit lookChanged();
                }
                watcher->deleteLater();
            });
        }
    }

    QColor accent() const override { return m_accent; }
    std::optional<bool> isDark() const override { return m_dark; }

private slots:
    void settingChanged(const QString& group, const QString& key, const QDBusVariant& value)
    {
        if (group == kGroup && set(key, value.variant())) {
            emit lookChanged();
        }
    }

private:
    bool take(const QDBusMessage& answer)
    {
        const QVariantMap all = qdbus_cast<Groups>(answer.arguments().value(0)).value(kGroup);
        const bool accent = set(kAccent, all.value(kAccent));
        return set(kScheme, all.value(kScheme)) || accent;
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
};

} // namespace

std::unique_ptr<PlatformServices> makePlatformServices()
{
    return std::make_unique<LinuxServices>();
}

#include "LinuxServices.moc"
