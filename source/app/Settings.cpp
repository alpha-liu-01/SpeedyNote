// ============================================================================
// Settings - Implementation
// ============================================================================

#include "Settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QMap>
#include <QThread>

#include <utility>

namespace {

const QString kOrganization = QStringLiteral("SpeedyNote");
const QString kApplication = QStringLiteral("App");

QSettings* s_together = nullptr;  // GUI thread only
QString s_file;                   // instead of the usual place, in tests

// One QSettings per call: they share what they have read, and any thread may have its own.
QSettings open()
{
    return s_file.isEmpty() ? QSettings(kOrganization, kApplication) : QSettings(s_file, QSettings::IniFormat);
}

QMap<QString, QVariant>& declared()
{
    static QMap<QString, QVariant> settings;
    return settings;
}

bool onGuiThread()
{
    return !qApp || QThread::currentThread() == qApp->thread();
}

} // namespace

Settings& Settings::instance()
{
    static Settings* const settings = new Settings;  // outlives everything that may still ask
    return *settings;
}

QString Settings::useFile(const QString& path)
{
    return std::exchange(s_file, path);
}

bool Settings::contains(const QString& key)
{
    return open().contains(key);
}

QVariant Settings::read(const QString& key)
{
    return open().value(key);
}

void Settings::write(const QString& key, const QVariant& value)
{
    Q_ASSERT_X(onGuiThread(), "Settings", "written from another thread");
    const auto writeTo = [&](QSettings& file) {
        if (value.isValid()) {
            file.setValue(key, value);
        } else {
            file.remove(key);
        }
    };
    if (s_together) {
        writeTo(*s_together);
    } else {
        QSettings file = open();
        writeTo(file);
    }
    emit instance().changed(key);
}

void Settings::sync()
{
    open().sync();
}

Settings::Together::Together()
    : m_outer(s_together)
    , m_file(open())
{
    s_together = &m_file;
}

Settings::Together::~Together()
{
    s_together = m_outer;
}

// ===== By name =====

bool Settings::declare(const QString& key, const QVariant& fallback)
{
    Q_ASSERT_X(!declared().contains(key), "Settings", qPrintable(key));
    declared().insert(key, fallback);
    return true;
}

QStringList Settings::known()
{
    return declared().keys();
}

QVariant Settings::value(const QString& key)
{
    const QVariant fallback = declared().value(key);
    QVariant stored = read(key);
    if (!stored.isValid() || !fallback.isValid() || !stored.convert(fallback.metaType())) {
        return fallback;
    }
    return stored;
}

bool Settings::setValue(const QString& key, const QVariant& value)
{
    const QVariant fallback = declared().value(key);
    QVariant converted = value;
    if (!fallback.isValid() || !converted.convert(fallback.metaType())) {
        return false;
    }
    if (!contains(key) || Settings::value(key) != converted) {
        write(key, converted);
    }
    return true;
}

// ===== Together =====

Settings::Paper Settings::paper()
{
    QString color = get(Option::paperColor, QStringLiteral("#ffffff"));
    QString grid = get(Option::paperGridColor, QStringLiteral("#c8c8c8"));
    // What older versions proposed while they were dark, and stored with any other setting.
    // Nobody chose it.
    if (color.compare(QLatin1String("#2b2b2b"), Qt::CaseInsensitive) == 0
        && grid.compare(QLatin1String("#404040"), Qt::CaseInsensitive) == 0) {
        color = QStringLiteral("#ffffff");
        grid = QStringLiteral("#c8c8c8");
    }
    return {QSizeF(get(Option::pageWidth), get(Option::pageHeight)),
            get(Option::paperType),
            QColor(color),
            QColor(grid),
            get(Option::paperGridSpacing),
            get(Option::paperLineSpacing)};
}

void Settings::setPaper(const Paper& paper)
{
    const Together together;
    set(Option::pageWidth, paper.size.width());
    set(Option::pageHeight, paper.size.height());
    set(Option::paperType, paper.type);
    set(Option::paperColor, paper.color.name());
    set(Option::paperGridColor, paper.gridColor.name());
    set(Option::paperGridSpacing, paper.gridSpacing);
    set(Option::paperLineSpacing, paper.lineSpacing);
}

QString Settings::folder(const Setting<QString>& setting, const QString& otherwise)
{
    const QString used = get(setting);
    return !used.isEmpty() && QDir(used).exists() ? used : otherwise;
}
