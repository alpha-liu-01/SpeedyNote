// ============================================================================
// Style - Implementation
// ============================================================================

#include "Style.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace {

constexpr const char* kRoleNames[Style::kRoles] = {
    "around", "page", "surface", "bar", "side", "sunken", "text", "dim", "outline",
    "accent", "accentInk", "accentText", "chosen", "chosenInk", "tabInk", "ring", "danger",
};
constexpr const char* kCornerNames[Style::kCorners] = {
    "surface", "tray", "sheet", "button", "field", "item", "chip", "tile", "track", "tab",
};
constexpr int kMostBases = 5;

QString s_userFolder;

QString ownFolder() { return QStringLiteral(":/themes"); }

/// The app's own come first, so that nothing from elsewhere replaces them.
QString folderOf(const QString& id)
{
    if (Style::isName(id)) {
        for (const QString& root : {ownFolder(), Style::userFolder()}) {
            const QString folder = root + QLatin1Char('/') + id;
            if (QFile::exists(folder + QStringLiteral("/style.json"))) {
                return folder;
            }
        }
    }
    return {};
}

QJsonObject readFile(const QString& id, QString* problem)
{
    const QString folder = folderOf(id);
    if (folder.isEmpty()) {
        *problem = QStringLiteral("%1: there is no such style").arg(id);
        return {};
    }
    QFile file(folder + QStringLiteral("/style.json"));
    if (file.size() > Style::kLargestFile || !file.open(QIODevice::ReadOnly)) {
        *problem = QStringLiteral("%1: style.json can't be read").arg(id);
        return {};
    }
    QJsonParseError error;
    const QByteArray text = file.readAll();
    const QJsonDocument json = QJsonDocument::fromJson(text, &error);
    if (!json.isObject()) {
        *problem = QStringLiteral("%1: line %2: %3")
                       .arg(id)
                       .arg(text.left(error.offset).count('\n') + 1)
                       .arg(error.error == QJsonParseError::NoError ? QStringLiteral("not an object")
                                                                    : error.errorString());
    }
    return json.object();
}

void readNumber(const QJsonValue& value, int least, int most, int& into)
{
    if (value.isDouble()) {
        into = int(std::lround(std::clamp(value.toDouble(), double(least), double(most))));
    }
}

void readFlag(const QJsonValue& value, bool& into)
{
    into = value.toBool(into);
}

QStringList readNames(const QJsonValue& value)
{
    QStringList names;
    for (const QJsonValue& name : value.toArray()) {
        if (names.size() < 10 && name.isString()) {
            names += name.toString().left(100);
        }
    }
    return names;
}

// ===== Colours as people see them: OKLCH (Björn Ottosson) =====

struct Seen {
    double light = 0;   ///< 0 to 1
    double strong = 0;  ///< 0: grey
    double hue = 0;     ///< Radians
};

double toLinear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
double fromLinear(double v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055; }

Seen seen(const QColor& color)
{
    const double r = toLinear(color.redF()), g = toLinear(color.greenF()), b = toLinear(color.blueF());
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    const double A = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
    const double B = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
    return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s, std::hypot(A, B), std::atan2(B, A)};
}

/// Less strong if the screen can't show it that strong.
QColor shown(Seen c)
{
    for (int i = 0; i < 40; ++i, c.strong *= 0.93) {
        const double A = c.strong * std::cos(c.hue), B = c.strong * std::sin(c.hue);
        const double l = std::pow(c.light + 0.3963377774 * A + 0.2158037573 * B, 3);
        const double m = std::pow(c.light - 0.1055613458 * A - 0.0638541728 * B, 3);
        const double s = std::pow(c.light - 0.0894841775 * A - 1.2914855480 * B, 3);
        const double r = 4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s;
        const double g = -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s;
        const double b = -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s;
        const auto fits = [](double v) { return v > -0.0005 && v < 1.0005; };
        if (fits(r) && fits(g) && fits(b)) {
            const auto part = [](double v) { return float(std::clamp(fromLinear(std::clamp(v, 0.0, 1.0)), 0.0, 1.0)); };
            return QColor::fromRgbF(part(r), part(g), part(b)).toRgb();
        }
    }
    const float grey = float(std::clamp(fromLinear(std::pow(std::clamp(c.light, 0.0, 1.0), 3)), 0.0, 1.0));
    return QColor::fromRgbF(grey, grey, grey);
}

double luminance(const QColor& c)
{
    return 0.2126 * toLinear(c.redF()) + 0.7152 * toLinear(c.greenF()) + 0.0722 * toLinear(c.blueF());
}

/// Moves @p what away from @p on until it can be read as well as @p wanted.
void keepReadable(QColor& what, const QColor& on, double wanted)
{
    Seen c = seen(what);
    bool lighter = luminance(what) >= luminance(on);
    if (Style::contrast(lighter ? Qt::white : Qt::black, on) < wanted) {
        lighter = !lighter;  // as far as it goes wouldn't be enough there
    }
    const double step = lighter ? 0.01 : -0.01;
    for (int i = 0; i < 100 && Style::contrast(what, on) < wanted; ++i) {
        c.light = std::clamp(c.light + step, 0.0, 1.0);
        what = shown(c);
    }
}

} // namespace

// ============================================================================
// Which there are
// ============================================================================

QString Style::usual()
{
#if defined(Q_OS_ANDROID)
    return QStringLiteral("material");
#elif defined(Q_OS_WIN)
    return QStringLiteral("winui");
#elif defined(Q_OS_MACOS) || defined(Q_OS_IOS)
    return QStringLiteral("apple");
#else
    // "KDE", or several names like "ubuntu:KDE"; Plasma Mobile, too
    const QStringList desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(QLatin1Char(':'));
    return desktop.contains(QLatin1String("KDE"), Qt::CaseInsensitive) ? QStringLiteral("plasma") : QStringLiteral("adwaita");
#endif
}

QString Style::userFolder()
{
    return s_userFolder.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/styles")
        : s_userFolder;
}

void Style::setUserFolder(const QString& folder) { s_userFolder = folder; }

/// Names of folders and icons come from files, and must not lead anywhere else.
bool Style::isName(const QString& id)
{
    static const QRegularExpression ok(QStringLiteral("\\A[a-z0-9][a-z0-9_-]{0,40}\\z"));
    return ok.match(id).hasMatch();
}

bool Style::isOurs(const QString& id)
{
    return isName(id) && QFile::exists(ownFolder() + QLatin1Char('/') + id + QStringLiteral("/style.json"));
}

QString Style::nameIn(const QByteArray& json, const QString& otherwise)
{
    const QJsonObject file = QJsonDocument::fromJson(json).object();
    for (const char* known : {"colors", "basedOn", "corners", "looks", "shadows", "font", "fonts"}) {
        if (file.contains(QLatin1String(known))) {
            const QString name = file.value(QLatin1String("name")).toString().left(60);
            return name.isEmpty() ? otherwise : name;
        }
    }
    return {};
}

QStringList Style::available()
{
    QStringList all{QStringLiteral("adwaita"), QStringLiteral("material"), QStringLiteral("winui"), QStringLiteral("plasma")};
#if defined(Q_OS_MACOS) || defined(Q_OS_IOS)
    // The icons of this one are the system's, which only apps there may show
    all.prepend(QStringLiteral("apple"));
#endif
    const QStringList found = QDir(userFolder()).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& id : found) {
        if (all.size() < kMost && !all.contains(id) && !folderOf(id).isEmpty()) {
            all += id;
        }
    }
    return all;
}

// ============================================================================
// Reading one
// ============================================================================

Style Style::load(const QString& wanted)
{
    const QString base = QStringLiteral("adwaita");  // it has everything
    const QString id = wanted.isEmpty() ? usual() : wanted;

    Style style;
    QVector<QJsonObject> files;
    QStringList ids;
    for (QString next = id; !next.isEmpty() && next != base && ids.size() < kMostBases && !ids.contains(next);) {
        const QJsonObject file = readFile(next, &style.m_problem);
        if (file.isEmpty()) {
            break;
        }
        files += file;
        ids += next;
        next = file.value(QLatin1String("basedOn")).toString();
    }
    if (files.isEmpty() && id != base && id != usual()) {
        Style other = load(QString());
        other.m_problem = style.m_problem;
        return other;
    }
    QString broken;
    files += readFile(base, &broken);
    ids += base;

    // From the bottom up, each lays its values over those below
    for (int i = files.size() - 1; i >= 0; --i) {
        style.read(files[i]);
    }
    for (const QString& from : ids) {
        style.m_iconFolders += folderOf(from) + QStringLiteral("/icons/");
    }
    style.m_id = ids.first();
    style.m_name = files.first().value(QLatin1String("name")).toString(ids.first()).left(60);
    style.finish();
    return style;
}

void Style::read(const QJsonObject& from)
{
    if (from.contains(QLatin1String("colors"))) {
        m_systemColors = false;  // they would be for nothing
    }
    for (const bool dark : {false, true}) {
        const QLatin1String look(dark ? "dark" : "light");
        const QJsonObject colors = from.value(QLatin1String("colors")).toObject().value(look).toObject();
        for (int i = 0; i < kRoles; ++i) {
            static const QRegularExpression ok(QStringLiteral("\\A#[0-9a-fA-F]{6}\\z"));
            const QString text = colors.value(QLatin1String(kRoleNames[i])).toString();
            if (ok.match(text).hasMatch()) {
                m_colors[dark][size_t(i)] = QColor(text);
            }
        }
        const QJsonObject shadows = from.value(QLatin1String("shadows")).toObject().value(look).toObject();
        for (const bool high : {false, true}) {
            const QJsonValue layers = shadows.value(QLatin1String(high ? "high" : "low"));
            if (!layers.isArray()) {
                continue;
            }
            QVector<Shadow> read;
            for (const QJsonValue& layer : layers.toArray()) {
                if (read.size() == 3) {
                    break;
                }
                Shadow shadow;
                const QJsonArray values = layer.toArray();
                readNumber(values.at(0), 0, 24, shadow.down);
                readNumber(values.at(1), 0, 40, shadow.blur);
                readNumber(values.at(2), 0, 12, shadow.grow);
                readNumber(values.at(3), 0, 100, shadow.black);
                read += shadow;
            }
            m_shadows[dark][high] = read;
        }
    }

    // name: "symbol", or ["symbol", "filled symbol"]; "a|b" is b where the system doesn't have a yet
    const QJsonObject symbols = from.value(QLatin1String("symbols")).toObject();
    for (auto it = symbols.begin(); it != symbols.end() && m_symbols.size() < 300; ++it) {
        const auto names = [](const QJsonValue& value) {
            return value.toString().left(200).split(QLatin1Char('|'), Qt::SkipEmptyParts);
        };
        const QStringList plain = names(it->isArray() ? it->toArray().at(0) : it.value());
        const QStringList filled = it->isArray() ? names(it->toArray().at(1)) : QStringList();
        m_symbols[it.key()] = {plain, filled.isEmpty() ? plain : filled};
    }

    const QJsonObject corners = from.value(QLatin1String("corners")).toObject();
    for (int i = 0; i < kCorners; ++i) {
        readNumber(corners.value(QLatin1String(kCornerNames[i])), 0, 40, m_corners[size_t(i)]);
    }

    if (const QStringList font = readNames(from.value(QLatin1String("font"))); !font.isEmpty()) {
        m_fonts = {};  // the families for strong and large text belong to the font
        m_fonts[false][false] = font;
    }
    const QJsonObject fonts = from.value(QLatin1String("fonts")).toObject();
    const auto readFont = [&fonts](const char* name, QStringList& into) {
        if (const QStringList names = readNames(fonts.value(QLatin1String(name))); !names.isEmpty()) {
            into = names;
        }
    };
    readFont("strong", m_fonts[true][false]);
    readFont("large", m_fonts[false][true]);
    readFont("largeStrong", m_fonts[true][true]);
    readNumber(from.value(QLatin1String("fontSize")), 12, 18, m_fontSize);
    readNumber(from.value(QLatin1String("strong")), 400, 800, m_strongWeight);
    readNumber(from.value(QLatin1String("iconSize")), 16, 28, m_iconSize);

    const QJsonObject looks = from.value(QLatin1String("looks")).toObject();
    const auto has = [&looks](const char* what, const char* value, bool& into) {
        if (const QString text = looks.value(QLatin1String(what)).toString(); !text.isEmpty()) {
            into = text == QLatin1String(value);
        }
    };
    has("tabs", "joined", m_joinedTabs);
    has("choice", "buttons", m_joinedChoice);
    if (const QString knob = looks.value(QLatin1String("knob")).toString(); !knob.isEmpty()) {
        m_knob = knob == QLatin1String("small")     ? Knob::Small
                 : knob == QLatin1String("growing") ? Knob::Growing
                                                    : Knob::Full;
    }
    readFlag(looks.value(QLatin1String("choiceBar")), m_choiceBar);
    readFlag(looks.value(QLatin1String("outlines")), m_outlines);
    readFlag(looks.value(QLatin1String("fieldOutline")), m_fieldOutline);
    readFlag(looks.value(QLatin1String("trackOutline")), m_trackOutline);
    readFlag(looks.value(QLatin1String("markedStrong")), m_markedStrong);
    readFlag(looks.value(QLatin1String("systemColors")), m_systemColors);
}

/// Some colours are the same as another one, unless a style says otherwise.
void Style::finish()
{
    for (const bool dark : {false, true}) {
        auto& all = m_colors[dark];
        const auto as = [&all](Role role, Role other) {
            if (!all[size_t(role)].isValid()) {
                all[size_t(role)] = all[size_t(other)];
            }
        };
        as(Role::TabInk, Role::Text);
        as(Role::Ring, Role::Accent);
        for (QColor& color : all) {
            if (!color.isValid()) {
                color = dark ? Qt::white : Qt::black;  // only without the app's own files
            }
        }
    }
}

QStringList Style::fonts(bool strong, bool large) const
{
    QStringList names = m_fonts[strong][large];
    if (strong && large) {
        names += m_fonts[true][false];
    } else if (large) {
        names += m_fonts[false][false];
    }
    if (strong) {
        names += m_fonts[false][large] + m_fonts[false][false];
    }
    names.removeDuplicates();
    return names;
}

// ============================================================================
// Another accent
// ============================================================================

double Style::contrast(const QColor& a, const QColor& b)
{
    const double x = luminance(a) + 0.05, y = luminance(b) + 0.05;
    return x > y ? x / y : y / x;
}

Style Style::withAccent(const QColor& accent) const
{
    if (!accent.isValid()) {
        return *this;
    }
    Style style = *this;
    const Seen wanted = seen(accent);
    for (const bool dark : {false, true}) {
        const auto& before = m_colors[dark];
        auto& now = style.m_colors[dark];
        const Seen own = seen(before[size_t(Role::Accent)]);
        for (int i = 0; i < kRoles; ++i) {
            if (Role(i) == Role::Danger) {
                continue;
            }
            Seen c = seen(before[size_t(i)]);
            // Greys stay grey. What has a touch of the accent gets one of the new one.
            const double apart = std::abs(std::remainder(c.hue - own.hue, 2 * M_PI));
            if (c.strong < 0.003 || apart > M_PI / 4) {
                continue;
            }
            c.hue = wanted.hue;
            c.strong *= own.strong > 0.01 ? std::min(wanted.strong / own.strong, 1.6) : 1.0;
            now[size_t(i)] = shown(c);
        }
        const auto readable = [&](Role what, Role on) {
            keepReadable(now[size_t(what)], now[size_t(on)],
                         std::min(contrast(before[size_t(what)], before[size_t(on)]) * 0.95, 7.0));
        };
        readable(Role::Accent, Role::AccentInk);
        readable(Role::AccentText, Role::Surface);
        readable(Role::ChosenInk, Role::Chosen);
        readable(Role::TabInk, Role::Chosen);
        readable(Role::Text, Role::Surface);
        readable(Role::Dim, Role::Surface);
    }
    return style;
}

Style Style::withScheme(const Scheme& own, const QColor& accent) const
{
    if (!m_systemColors || !own.window.isValid() || !own.text.isValid()) {
        return *this;
    }
    Style style = *this;
    const bool dark = own.window.lightness() < 128;
    const auto color = [&](Role role) -> QColor& { return style.m_colors[dark][size_t(role)]; };
    const auto mixed = [](const QColor& a, const QColor& b, float part) {
        return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * part, a.greenF() + (b.greenF() - a.greenF()) * part,
                                a.blueF() + (b.blueF() - a.blueF()) * part);
    };
    const auto either = [&own](const QColor& wanted) { return wanted.isValid() ? wanted : own.window; };
    color(Role::Side) = own.window;
    color(Role::Page) = either(own.view);
    color(Role::Bar) = either(own.header);
    color(Role::Surface) = dark ? either(own.button) : own.window;
    color(Role::Sunken) = dark ? either(own.view) : either(own.button);
    color(Role::Around) = mixed(own.window, Qt::black, dark ? 0.15f : 0.12f);
    color(Role::Outline) = mixed(color(Role::Surface), own.text, 0.2f);  // as Breeze mixes them
    color(Role::Text) = own.text;
    color(Role::Dim) = own.dim.isValid() ? own.dim : mixed(own.text, own.window, 0.3f);
    if (own.negative.isValid()) {
        color(Role::Danger) = own.negative;
    }

    if (const QColor chosen = accent.isValid() ? accent : own.accent; chosen.isValid()) {
        color(Role::Accent) = color(Role::AccentText) = color(Role::Ring) = chosen;
        // White on Breeze's blue isn't more than that either, and people know it
        constexpr double enough = 2.3;
        const QColor ink = own.accentInk.isValid() ? own.accentInk : QColor(Qt::white);
        color(Role::AccentInk) = contrast(ink, chosen) >= enough ? ink
            : contrast(Qt::white, chosen) > contrast(Qt::black, chosen) ? QColor(Qt::white) : QColor(Qt::black);
    }
    color(Role::Chosen) = mixed(color(Role::Surface), color(Role::Accent), 0.3f);
    color(Role::ChosenInk) = color(Role::TabInk) = own.text;

    // Small text is small here, too
    for (const Role what : {Role::Text, Role::Dim, Role::AccentText, Role::Danger}) {
        for (const Role on : {Role::Surface, Role::Bar}) {
            keepReadable(color(what), color(on), 4.5);
        }
    }
    keepReadable(color(Role::ChosenInk), color(Role::Chosen), 4.5);
    keepReadable(color(Role::TabInk), color(Role::Chosen), 4.5);

    if (!own.font.isEmpty()) {
        const QStringList before = m_fonts[false][false];
        style.m_fonts = {};
        style.m_fonts[false][false] = QStringList{own.font} + before;
    }
    return style;
}

Style Style::withContrast(const Contrast& own) const
{
    Style style = *this;
    style.m_outlines = style.m_fieldOutline = style.m_trackOutline = style.m_markedStrong = true;
    for (const bool dark : {false, true}) {
        const auto color = [&](Role role) -> QColor& { return style.m_colors[dark][size_t(role)]; };
        const QColor back = own.back.isValid() ? own.back : dark ? QColor(Qt::black) : QColor(Qt::white);
        const QColor text = own.text.isValid() ? own.text : dark ? QColor(Qt::white) : QColor(Qt::black);
        for (const Role role : {Role::Around, Role::Page, Role::Surface, Role::Bar, Role::Side, Role::Sunken}) {
            color(role) = back;
        }
        for (const Role role : {Role::Text, Role::Dim, Role::Outline, Role::Ring}) {
            color(role) = text;
        }
        if (own.accent.isValid() && own.accentInk.isValid()) {
            color(Role::Accent) = color(Role::Chosen) = own.accent;
            color(Role::AccentInk) = color(Role::ChosenInk) = color(Role::TabInk) = own.accentInk;
        } else {
            keepReadable(color(Role::Accent), back, 7);
            color(Role::AccentInk) = back;
            color(Role::Chosen) = text;
            color(Role::ChosenInk) = color(Role::TabInk) = back;
        }
        if (own.link.isValid()) {
            color(Role::AccentText) = own.link;
        }
        keepReadable(color(Role::AccentText), back, 7);
        keepReadable(color(Role::Danger), back, 7);
    }
    return style;
}

// ============================================================================
// Icons
// ============================================================================

QStringList Style::symbols(const QString& name, bool filled) const
{
    return m_symbols.value(name)[filled];
}

QString Style::iconFile(const QString& name, bool filled) const
{
    if (!isName(name)) {
        return {};
    }
    for (const QString& folder : m_iconFolders) {
        for (const char* form : {"-on.svg", ".svg"}) {
            if (!filled && form[0] == '-') {
                continue;
            }
            if (const QString file = folder + name + QLatin1String(form); QFile::exists(file)) {
                return file;
            }
        }
    }
    return {};
}
