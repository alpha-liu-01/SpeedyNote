#include "LatexMath.h"

#include <QCache>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QtMath>
#include <QTransform>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <memory>

namespace LatexMath {
namespace {

// ============================================================================
// Fonts and symbols
// ============================================================================

void ensureLatexFontsRegistered()
{
    static const bool done = []() {
        QStringList roots;
        auto addRoot = [&roots](const QString& root) {
            if (!root.isEmpty() && QDir(root).exists()
                && !roots.contains(root)) {
                roots.append(root);
            }
        };
        const QString texmfDist = qEnvironmentVariable("TEXMFDIST");
        addRoot(texmfDist);
        addRoot(QStringLiteral("/usr/share/texmf-dist"));
        addRoot(QStringLiteral("/usr/share/texlive/texmf-dist"));
        addRoot(QStringLiteral("/usr/share/texmf"));
        addRoot(QStringLiteral("/Library/TeX/Root/texmf-dist"));
        addRoot(QStringLiteral("/usr/local/texlive/texmf-dist"));
        addRoot(QStringLiteral("/opt/texlive/texmf-dist"));
        for (const QString& parent : {QStringLiteral("/usr/local/texlive"),
                                      QStringLiteral("/opt/texlive"),
                                      QStringLiteral("C:/texlive")}) {
            const QDir dir(parent);
            for (const QString& sub : dir.entryList(
                     QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
                addRoot(parent + QLatin1Char('/') + sub
                        + QStringLiteral("/texmf-dist"));
            }
        }
        addRoot(QStringLiteral("C:/Program Files/MiKTeX"));

        auto registerIfPresent = [](const QString& path) {
            if (QFileInfo::exists(path))
                QFontDatabase::addApplicationFont(path);
        };
        for (const QString& root : roots) {
            const QString lm = root + QStringLiteral("/fonts/opentype/public/lm");
            const QString lmMath = root
                + QStringLiteral("/fonts/opentype/public/lm-math");
            const QString cmu = root
                + QStringLiteral("/fonts/opentype/public/cm-unicode");

            for (const char* name : {
                     "lmroman10-regular.otf", "lmroman10-italic.otf",
                     "lmroman10-bold.otf", "lmroman10-bolditalic.otf",
                     "lmsans10-regular.otf", "lmsans10-oblique.otf",
                     "lmsans10-bold.otf", "lmsans10-boldoblique.otf",
                     "lmmono10-regular.otf", "lmmono10-italic.otf"}) {
                registerIfPresent(lm + QLatin1Char('/')
                                  + QString::fromLatin1(name));
            }
            registerIfPresent(lmMath
                              + QStringLiteral("/latinmodern-math.otf"));
            for (const char* name : {
                     "cmunrm.otf", "cmunri.otf", "cmunbx.otf", "cmunbi.otf",
                     "cmunss.otf", "cmunsi.otf", "cmuntt.otf", "cmunti.otf"}) {
                registerIfPresent(cmu + QLatin1Char('/')
                                  + QString::fromLatin1(name));
            }
        }
        return true;
    }();
    Q_UNUSED(done);
}

QStringList availableFamilies()
{
    ensureLatexFontsRegistered();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return QFontDatabase::families();
#else
    return QFontDatabase().families();
#endif
}

const QStringList& installedFamilies()
{
    ensureLatexFontsRegistered();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    static const QStringList families = QFontDatabase::families();
#else
    static const QStringList families = QFontDatabase().families();
#endif
    return families;
}

QString pickFirstFamily(std::initializer_list<QString> wanted)
{
    const QStringList& have = installedFamilies();
    for (const QString& candidate : wanted) {
        if (!candidate.isEmpty() && have.contains(candidate))
            return candidate;
    }
    return QString();
}

// LaTeX's default Computer Modern family, preferring the Unicode OpenType
// distribution (Latin Modern / CM Unicode / New Computer Modern).
QString latexTextFamily()
{
    static const QString family = pickFirstFamily({
        QStringLiteral("Latin Modern Roman"),
        QStringLiteral("CMU Serif"),
        QStringLiteral("Computer Modern"),
        QStringLiteral("New Computer Modern"),
        QStringLiteral("jsMath-cmr10"),
    });
    return family;
}

QString latexSansFamily()
{
    static const QString family = pickFirstFamily({
        QStringLiteral("Latin Modern Sans"),
        QStringLiteral("CMU Sans Serif"),
        QStringLiteral("Computer Modern Sans"),
        QStringLiteral("Noto Sans"),
        QStringLiteral("DejaVu Sans"),
        QStringLiteral("Liberation Sans"),
        QStringLiteral("Arial"),
    });
    return family;
}

QString latexMonoFamily()
{
    static const QString family = pickFirstFamily({
        QStringLiteral("Latin Modern Mono"),
        QStringLiteral("CMU Typewriter Text"),
        QStringLiteral("Computer Modern Typewriter"),
        QStringLiteral("DejaVu Sans Mono"),
        QStringLiteral("Liberation Mono"),
        QStringLiteral("Noto Sans Mono"),
        QStringLiteral("Consolas"),
        QStringLiteral("Courier New"),
    });
    return family;
}

QString latexMathFamily()
{
    static const QString family = pickFirstFamily({
        QStringLiteral("Latin Modern Math"),
        QStringLiteral("New Computer Modern Math"),
        QStringLiteral("STIX Two Math"),
        QStringLiteral("DejaVu Math TeX Gyre"),
        QStringLiteral("Cambria Math"),
        QStringLiteral("Noto Sans Math"),
    });
    return family;
}

QString latexMathFallback(const QString& primary)
{
    static const QStringList candidates = {
        QStringLiteral("Latin Modern Math"),
        QStringLiteral("New Computer Modern Math"),
        QStringLiteral("STIX Two Math"),
        QStringLiteral("DejaVu Math TeX Gyre"),
        QStringLiteral("Cambria Math"),
        QStringLiteral("Noto Sans Math"),
        QStringLiteral("DejaVu Sans"),
    };
    const QStringList& have = installedFamilies();
    for (const QString& candidate : candidates) {
        if (candidate != primary && have.contains(candidate))
            return candidate;
    }
    return QString();
}

void setFontFamilies(QFont& font, const QString& primary,
                     const QString& fallback)
{
    if (primary.isEmpty())
        return;
#if QT_VERSION >= QT_VERSION_CHECK(5, 13, 0)
    QStringList families;
    families.append(primary);
    if (!fallback.isEmpty() && fallback != primary)
        families.append(fallback);
    font.setFamilies(families);
#else
    font.setFamily(primary);
    Q_UNUSED(fallback);
#endif
}

QString mathFamily()
{
    return latexMathFamily();
}

QFont makeMathFont(const QFont& base, bool bold, bool italic, bool roman)
{
    QFont font = base;
    if (roman) {
        const QString family = latexTextFamily();
        setFontFamilies(font, family.isEmpty() ? base.family() : family,
                        base.family());
        font.setBold(bold);
        font.setItalic(italic);
    } else {
        const QString family = latexMathFamily();
        setFontFamilies(font, family.isEmpty() ? base.family() : family,
                        latexMathFallback(family));
        font.setBold(bold);
        // Math italic glyphs are selected by Unicode code point in
        // mathItalicGlyph(); never ask Qt to synthesize an oblique face on the
        // upright OpenType math font.
        font.setItalic(false);
    }
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

QString sansFamily()
{
    return latexSansFamily();
}

QString monoFamily()
{
    return latexMonoFamily();
}

const QHash<QString, QColor>& dvipsColors()
{
    static const QHash<QString, QColor> colors = []() {
        QHash<QString, QColor> c;
        const struct { const char* name; const char* hex; } entries[] = {
            {"Apricot", "#FBB982"}, {"Aquamarine", "#00B5BE"},
            {"Bittersweet", "#C04F17"}, {"Black", "#221E1F"},
            {"Blue", "#2D2F92"}, {"BlueGreen", "#00B3B8"},
            {"BlueViolet", "#473992"}, {"BrickRed", "#B6321C"},
            {"Brown", "#792500"}, {"BurntOrange", "#F7921D"},
            {"CadetBlue", "#74729A"}, {"CarnationPink", "#F282B4"},
            {"Cerulean", "#00A2E3"}, {"CornflowerBlue", "#41B0E4"},
            {"Cyan", "#00AEEF"}, {"Dandelion", "#FDBC42"},
            {"DarkOrchid", "#A4538A"}, {"Emerald", "#00A99D"},
            {"ForestGreen", "#009B55"}, {"Fuchsia", "#8C368C"},
            {"Goldenrod", "#FFDF42"}, {"Gray", "#949698"},
            {"Green", "#00A64F"}, {"GreenYellow", "#DFE674"},
            {"JungleGreen", "#00A99A"}, {"Lavender", "#F49EC4"},
            {"LimeGreen", "#8DC73E"}, {"Magenta", "#EC008C"},
            {"Mahogany", "#A9341F"}, {"Maroon", "#AF3235"},
            {"Melon", "#F89E7B"}, {"MidnightBlue", "#006795"},
            {"Mulberry", "#A93C93"}, {"NavyBlue", "#006EB8"},
            {"OliveGreen", "#3C8031"}, {"Orange", "#F58137"},
            {"OrangeRed", "#ED135A"}, {"Orchid", "#AF72B0"},
            {"Peach", "#F7965A"}, {"Periwinkle", "#7977B8"},
            {"PineGreen", "#008B72"}, {"Plum", "#92268F"},
            {"ProcessBlue", "#00B0F0"}, {"Purple", "#99479B"},
            {"RawSienna", "#974006"}, {"Red", "#ED1B23"},
            {"RedOrange", "#F26035"}, {"RedViolet", "#A1246B"},
            {"Rhodamine", "#EF559F"}, {"RoyalBlue", "#0071BC"},
            {"RoyalPurple", "#613F99"}, {"RubineRed", "#ED017D"},
            {"Salmon", "#F69289"}, {"SeaGreen", "#3FBC9D"},
            {"Sepia", "#671800"}, {"SkyBlue", "#46C5DD"},
            {"SpringGreen", "#C6DC67"}, {"Tan", "#DA9D76"},
            {"TealBlue", "#00AEB3"}, {"Thistle", "#D883B7"},
            {"Turquoise", "#00B4CE"}, {"Violet", "#58429B"},
            {"VioletRed", "#EF58A0"}, {"White", "#FFFFFF"},
            {"WildStrawberry", "#EE2967"}, {"Yellow", "#FFF200"},
            {"YellowGreen", "#98CC70"}, {"YellowOrange", "#FAA21A"},
        };
        for (const auto& e : entries)
            c.insert(QString::fromLatin1(e.name), QColor(QString::fromLatin1(e.hex)));
        return c;
    }();
    return colors;
}

QColor mixXColor(const QColor& a, const QColor& b, qreal t)
{
    return QColor::fromRgbF(a.redF() * (1.0 - t) + b.redF() * t,
                            a.greenF() * (1.0 - t) + b.greenF() * t,
                            a.blueF() * (1.0 - t) + b.blueF() * t,
                            a.alphaF() * (1.0 - t) + b.alphaF() * t);
}

QColor resolveMathColor(const QString& modelIn, const QString& valueIn,
                        const QHash<QString, QColor>& userColors)
{
    const QString model = modelIn.trimmed();
    const QString value = valueIn.trimmed();
    if (value.isEmpty())
        return QColor(Qt::black);

    auto lookupNamed = [&](const QString& name, bool* ok) {
        *ok = false;
        if (userColors.contains(name)) {
            *ok = true;
            return userColors.value(name);
        }
        const auto& table = dvipsColors();
        if (table.contains(name)) {
            *ok = true;
            return table.value(name);
        }
        for (auto it = table.constBegin(); it != table.constEnd(); ++it) {
            if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
                *ok = true;
                return it.value();
            }
        }
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
        QColor color = QColor::fromString(name);
#else
        QColor color;
        color.setNamedColor(name);
#endif
        if (color.isValid()) {
            *ok = true;
            return color;
        }
        return QColor();
    };

    if (model.isEmpty() || model == QLatin1String("named")) {
        // xcolor-style mixing: name!percentage!name2
        if (value.contains(QLatin1Char('!'))) {
            const QStringList parts = value.split(QLatin1Char('!'));
            bool ok = false;
            QColor base = lookupNamed(parts.value(0), &ok);
            if (!ok)
                return QColor();
            qreal percent = 50.0;
            if (parts.size() > 1 && !parts.at(1).isEmpty())
                percent = parts.at(1).toDouble();
            QColor other(Qt::white);
            if (parts.size() > 2 && !parts.at(2).isEmpty()) {
                bool ok2 = false;
                QColor mixed = lookupNamed(parts.at(2), &ok2);
                if (ok2)
                    other = mixed;
            }
            return mixXColor(base, other, qBound<qreal>(0.0, percent / 100.0, 1.0));
        }
        bool ok = false;
        const QColor named = lookupNamed(value, &ok);
        return ok ? named : QColor();
    }

    const QStringList parts = value.split(QLatin1Char(','),
                                          Qt::KeepEmptyParts);
    auto component = [](const QString& text, qreal scale, bool* ok) {
        *ok = false;
        bool good = false;
        const qreal number = text.trimmed().toDouble(&good);
        if (!good)
            return 0.0;
        *ok = true;
        return number * scale;
    };
    if (model == QLatin1String("rgb")) {
        if (parts.size() != 3)
            return QColor();
        bool ok = true;
        qreal comps[3];
        for (int i = 0; i < 3; ++i)
            comps[i] = component(parts.at(i), 255.0, &ok);
        if (!ok)
            return QColor();
        return QColor::fromRgbF(qBound<qreal>(0.0, comps[0] / 255.0, 1.0),
                                qBound<qreal>(0.0, comps[1] / 255.0, 1.0),
                                qBound<qreal>(0.0, comps[2] / 255.0, 1.0));
    }
    if (model == QLatin1String("RGB")) {
        if (parts.size() != 3)
            return QColor();
        bool ok = true;
        int comps[3];
        for (int i = 0; i < 3; ++i) {
            bool good = false;
            const int v = parts.at(i).trimmed().toInt(&good);
            if (!good)
                ok = false;
            comps[i] = qBound(0, v, 255);
        }
        if (!ok)
            return QColor();
        return QColor(comps[0], comps[1], comps[2]);
    }
    if (model == QLatin1String("gray") || model == QLatin1String("grey")) {
        if (parts.size() != 1)
            return QColor();
        bool ok = false;
        const qreal v = component(parts.at(0), 255.0, &ok);
        if (!ok)
            return QColor();
        const int g = qBound(0, qRound(v), 255);
        return QColor(g, g, g);
    }
    if (model == QLatin1String("cmyk")) {
        if (parts.size() != 4)
            return QColor();
        bool ok = true;
        qreal comps[4];
        for (int i = 0; i < 4; ++i)
            comps[i] = component(parts.at(i), 1.0, &ok);
        if (!ok)
            return QColor();
        return QColor::fromCmykF(qBound<qreal>(0.0, comps[0], 1.0),
                                 qBound<qreal>(0.0, comps[1], 1.0),
                                 qBound<qreal>(0.0, comps[2], 1.0),
                                 qBound<qreal>(0.0, comps[3], 1.0));
    }
    return QColor();
}

qreal fontPixels(const QFont& font)
{
    if (font.pixelSize() > 0)
        return qMax<qreal>(1.0, font.pixelSize());
    if (font.pointSizeF() > 0.0)
        return qMax<qreal>(1.0, font.pointSizeF() * 96.0 / 72.0);
    return 14.0;
}

qreal emOf(const QFont& font)
{
    return fontPixels(font);
}

enum SpacingClass {
    NormalSpacing = 0,
    BinarySpacing,
    RelationSpacing,
    PunctuationSpacing,
    OpenSpacing,
    CloseSpacing,
};

struct SymbolInfo {
    QString glyph;
    int spacing = NormalSpacing;
    bool bigOperator = false;
    bool upright = false;
};

const QHash<QString, SymbolInfo>& symbolTable()
{
    static const QHash<QString, SymbolInfo> table = []() {
        QHash<QString, SymbolInfo> t;
        auto add = [&t](const char* name, const QString& glyph,
                        int spacing = NormalSpacing, bool big = false) {
            t.insert(QString::fromLatin1(name), SymbolInfo{glyph, spacing, big, false});
        };
        auto addU = [&t](const char* name, const QString& glyph,
                         int spacing = NormalSpacing, bool big = false) {
            t.insert(QString::fromLatin1(name), SymbolInfo{glyph, spacing, big, true});
        };

        // Lower-case Greek (math italic).
        add("alpha", QStringLiteral("\u03B1"));
        add("beta", QStringLiteral("\u03B2"));
        add("gamma", QStringLiteral("\u03B3"));
        add("delta", QStringLiteral("\u03B4"));
        add("epsilon", QStringLiteral("\u03F5"));
        add("varepsilon", QStringLiteral("\u03B5"));
        add("zeta", QStringLiteral("\u03B6"));
        add("eta", QStringLiteral("\u03B7"));
        add("theta", QStringLiteral("\u03B8"));
        add("vartheta", QStringLiteral("\u03D1"));
        add("iota", QStringLiteral("\u03B9"));
        add("kappa", QStringLiteral("\u03BA"));
        add("varkappa", QStringLiteral("\u03F0"));
        add("lambda", QStringLiteral("\u03BB"));
        add("mu", QStringLiteral("\u03BC"));
        add("nu", QStringLiteral("\u03BD"));
        add("xi", QStringLiteral("\u03BE"));
        add("omicron", QStringLiteral("\u03BF"));
        add("pi", QStringLiteral("\u03C0"));
        add("varpi", QStringLiteral("\u03D6"));
        add("rho", QStringLiteral("\u03C1"));
        add("varrho", QStringLiteral("\u03F1"));
        add("sigma", QStringLiteral("\u03C3"));
        add("varsigma", QStringLiteral("\u03C2"));
        add("tau", QStringLiteral("\u03C4"));
        add("upsilon", QStringLiteral("\u03C5"));
        add("phi", QStringLiteral("\u03D5"));
        add("varphi", QStringLiteral("\u03C6"));
        add("chi", QStringLiteral("\u03C7"));
        add("psi", QStringLiteral("\u03C8"));
        add("omega", QStringLiteral("\u03C9"));

        // Upper-case Greek (upright).
        addU("Gamma", QStringLiteral("\u0393"));
        addU("Delta", QStringLiteral("\u0394"));
        addU("Theta", QStringLiteral("\u0398"));
        addU("Lambda", QStringLiteral("\u039B"));
        addU("Xi", QStringLiteral("\u039E"));
        addU("Pi", QStringLiteral("\u03A0"));
        addU("Sigma", QStringLiteral("\u03A3"));
        addU("Upsilon", QStringLiteral("\u03A5"));
        addU("Phi", QStringLiteral("\u03A6"));
        addU("Psi", QStringLiteral("\u03A8"));
        addU("Omega", QStringLiteral("\u03A9"));

        // Binary operators.
        add("pm", QStringLiteral("\u00B1"), BinarySpacing);
        add("mp", QStringLiteral("\u2213"), BinarySpacing);
        add("times", QStringLiteral("\u00D7"), BinarySpacing);
        add("div", QStringLiteral("\u00F7"), BinarySpacing);
        add("cdot", QStringLiteral("\u22C5"), BinarySpacing);
        add("ast", QStringLiteral("\u2217"), BinarySpacing);
        add("star", QStringLiteral("\u22C6"), BinarySpacing);
        add("circ", QStringLiteral("\u2218"), BinarySpacing);
        add("bullet", QStringLiteral("\u2219"), BinarySpacing);
        add("oplus", QStringLiteral("\u2295"), BinarySpacing);
        add("ominus", QStringLiteral("\u2296"), BinarySpacing);
        add("otimes", QStringLiteral("\u2297"), BinarySpacing);
        add("odot", QStringLiteral("\u2299"), BinarySpacing);
        add("cap", QStringLiteral("\u2229"), BinarySpacing);
        add("cup", QStringLiteral("\u222A"), BinarySpacing);
        add("wedge", QStringLiteral("\u2227"), BinarySpacing);
        add("land", QStringLiteral("\u2227"), BinarySpacing);
        add("vee", QStringLiteral("\u2228"), BinarySpacing);
        add("lor", QStringLiteral("\u2228"), BinarySpacing);
        add("setminus", QStringLiteral("\u2216"), BinarySpacing);
        add("smallsetminus", QStringLiteral("\u2216"), BinarySpacing);

        // Relations.
        add("leq", QStringLiteral("\u2264"), RelationSpacing);
        add("le", QStringLiteral("\u2264"), RelationSpacing);
        add("geq", QStringLiteral("\u2265"), RelationSpacing);
        add("ge", QStringLiteral("\u2265"), RelationSpacing);
        add("neq", QStringLiteral("\u2260"), RelationSpacing);
        add("ne", QStringLiteral("\u2260"), RelationSpacing);
        add("approx", QStringLiteral("\u2248"), RelationSpacing);
        add("equiv", QStringLiteral("\u2261"), RelationSpacing);
        add("sim", QStringLiteral("\u223C"), RelationSpacing);
        add("simeq", QStringLiteral("\u2243"), RelationSpacing);
        add("cong", QStringLiteral("\u2245"), RelationSpacing);
        add("propto", QStringLiteral("\u221D"), RelationSpacing);
        add("ll", QStringLiteral("\u226A"), RelationSpacing);
        add("gg", QStringLiteral("\u226B"), RelationSpacing);
        add("prec", QStringLiteral("\u227A"), RelationSpacing);
        add("succ", QStringLiteral("\u227B"), RelationSpacing);
        add("preceq", QStringLiteral("\u2AAF"), RelationSpacing);
        add("succeq", QStringLiteral("\u2AB0"), RelationSpacing);
        add("in", QStringLiteral("\u2208"), RelationSpacing);
        add("notin", QStringLiteral("\u2209"), RelationSpacing);
        add("ni", QStringLiteral("\u220B"), RelationSpacing);
        add("subset", QStringLiteral("\u2282"), RelationSpacing);
        add("subseteq", QStringLiteral("\u2286"), RelationSpacing);
        add("supset", QStringLiteral("\u2283"), RelationSpacing);
        add("supseteq", QStringLiteral("\u2287"), RelationSpacing);
        add("mid", QStringLiteral("\u2223"), RelationSpacing);
        add("parallel", QStringLiteral("\u2225"), RelationSpacing);
        add("perp", QStringLiteral("\u22A5"), RelationSpacing);
        add("models", QStringLiteral("\u22A8"), RelationSpacing);
        add("vdash", QStringLiteral("\u22A2"), RelationSpacing);
        add("dashv", QStringLiteral("\u22A3"), RelationSpacing);

        // Arrows.
        add("to", QStringLiteral("\u2192"), RelationSpacing);
        add("rightarrow", QStringLiteral("\u2192"), RelationSpacing);
        add("leftarrow", QStringLiteral("\u2190"), RelationSpacing);
        add("leftrightarrow", QStringLiteral("\u2194"), RelationSpacing);
        add("Rightarrow", QStringLiteral("\u21D2"), RelationSpacing);
        add("Leftarrow", QStringLiteral("\u21D0"), RelationSpacing);
        add("Leftrightarrow", QStringLiteral("\u21D4"), RelationSpacing);
        add("implies", QStringLiteral("\u21D2"), RelationSpacing);
        add("iff", QStringLiteral("\u21D4"), RelationSpacing);
        add("mapsto", QStringLiteral("\u21A6"), RelationSpacing);
        add("uparrow", QStringLiteral("\u2191"), RelationSpacing);
        add("downarrow", QStringLiteral("\u2193"), RelationSpacing);
        add("updownarrow", QStringLiteral("\u2195"), RelationSpacing);
        add("nearrow", QStringLiteral("\u2197"), RelationSpacing);
        add("searrow", QStringLiteral("\u2198"), RelationSpacing);
        add("swarrow", QStringLiteral("\u2199"), RelationSpacing);
        add("nwarrow", QStringLiteral("\u2196"), RelationSpacing);
        add("longrightarrow", QStringLiteral("\u27F6"), RelationSpacing);
        add("longleftarrow", QStringLiteral("\u27F5"), RelationSpacing);
        add("longleftrightarrow", QStringLiteral("\u27F7"), RelationSpacing);

        // Ordinary symbols.
        add("infty", QStringLiteral("\u221E"));
        add("partial", QStringLiteral("\u2202"));
        add("nabla", QStringLiteral("\u2207"));
        add("forall", QStringLiteral("\u2200"));
        add("exists", QStringLiteral("\u2203"));
        add("nexists", QStringLiteral("\u2204"));
        add("neg", QStringLiteral("\u00AC"));
        add("lnot", QStringLiteral("\u00AC"));
        add("emptyset", QStringLiteral("\u2205"));
        add("varnothing", QStringLiteral("\u2205"));
        add("hbar", QStringLiteral("\u210F"));
        add("ell", QStringLiteral("\u2113"));
        add("Re", QStringLiteral("\u211C"));
        add("Im", QStringLiteral("\u2111"));
        add("wp", QStringLiteral("\u2118"));
        add("aleph", QStringLiteral("\u2135"));
        add("angle", QStringLiteral("\u2220"));
        add("triangle", QStringLiteral("\u25B3"));
        add("degree", QStringLiteral("\u00B0"));
        add("prime", QStringLiteral("\u2032"));
        add("dots", QStringLiteral("\u2026"));
        add("ldots", QStringLiteral("\u2026"));
        add("cdots", QStringLiteral("\u22EF"));
        add("vdots", QStringLiteral("\u22EE"));
        add("ddots", QStringLiteral("\u22F1"));
        add("colon", QStringLiteral(":"));
        add("backslash", QStringLiteral("\\"));

        // Big operators.
        add("sum", QStringLiteral("\u2211"), NormalSpacing, true);
        add("prod", QStringLiteral("\u220F"), NormalSpacing, true);
        add("coprod", QStringLiteral("\u2210"), NormalSpacing, true);
        add("int", QStringLiteral("\u222B"), NormalSpacing, true);
        add("iint", QStringLiteral("\u222C"), NormalSpacing, true);
        add("iiint", QStringLiteral("\u222D"), NormalSpacing, true);
        add("oint", QStringLiteral("\u222E"), NormalSpacing, true);
        add("bigcup", QStringLiteral("\u22C3"), NormalSpacing, true);
        add("bigcap", QStringLiteral("\u22C2"), NormalSpacing, true);
        add("bigvee", QStringLiteral("\u22C1"), NormalSpacing, true);
        add("bigwedge", QStringLiteral("\u22C0"), NormalSpacing, true);
        add("bigoplus", QStringLiteral("\u2A01"), NormalSpacing, true);
        add("bigotimes", QStringLiteral("\u2A02"), NormalSpacing, true);

        // Delimiters and fences.
        add("langle", QStringLiteral("\u27E8"), OpenSpacing);
        add("rangle", QStringLiteral("\u27E9"), CloseSpacing);
        add("lvert", QStringLiteral("|"), OpenSpacing);
        add("rvert", QStringLiteral("|"), CloseSpacing);
        add("vert", QStringLiteral("|"));
        add("lVert", QStringLiteral("\u2016"), OpenSpacing);
        add("rVert", QStringLiteral("\u2016"), CloseSpacing);
        add("Vert", QStringLiteral("\u2016"));
        add("lfloor", QStringLiteral("\u230A"), OpenSpacing);
        add("rfloor", QStringLiteral("\u230B"), CloseSpacing);
        add("lceil", QStringLiteral("\u2308"), OpenSpacing);
        add("rceil", QStringLiteral("\u2309"), CloseSpacing);
        add("lbrace", QStringLiteral("{"), OpenSpacing);
        add("rbrace", QStringLiteral("}"), CloseSpacing);
        add("lbrack", QStringLiteral("["), OpenSpacing);
        add("rbrack", QStringLiteral("]"), CloseSpacing);


        // Extended base/AMS symbol set.
        add("amalg", QStringLiteral("\u2A3F"), BinarySpacing);
        add("And", QStringLiteral("&"));
        add("barwedge", QStringLiteral("\u22BC"), BinarySpacing);
        add("veebar", QStringLiteral("\u22BB"), BinarySpacing);
        add("doublebarwedge", QStringLiteral("\u2A5E"), BinarySpacing);
        add("curlywedge", QStringLiteral("\u22CF"), BinarySpacing);
        add("curlyvee", QStringLiteral("\u22CE"), BinarySpacing);
        add("boxplus", QStringLiteral("\u229E"), BinarySpacing);
        add("boxminus", QStringLiteral("\u229F"), BinarySpacing);
        add("boxtimes", QStringLiteral("\u22A0"), BinarySpacing);
        add("boxdot", QStringLiteral("\u22A1"), BinarySpacing);
        add("divideontimes", QStringLiteral("\u22C7"), BinarySpacing);
        add("dotplus", QStringLiteral("\u2214"), BinarySpacing);
        add("ltimes", QStringLiteral("\u22C9"), BinarySpacing);
        add("rtimes", QStringLiteral("\u22CA"), BinarySpacing);
        add("leftthreetimes", QStringLiteral("\u22CB"), BinarySpacing);
        add("rightthreetimes", QStringLiteral("\u22CC"), BinarySpacing);
        add("Cap", QStringLiteral("\u22D2"), BinarySpacing);
        add("Cup", QStringLiteral("\u22D3"), BinarySpacing);
        add("intercal", QStringLiteral("\u22BA"), BinarySpacing);
        add("centerdot", QStringLiteral("\u00B7"), BinarySpacing);
        add("circleddash", QStringLiteral("\u229D"), BinarySpacing);
        add("circledast", QStringLiteral("\u229B"), BinarySpacing);
        add("circledcirc", QStringLiteral("\u229A"), BinarySpacing);
        add("circledR", QStringLiteral("\u00AE"));
        add("circledS", QStringLiteral("\u24C8"));
        add("bigcirc", QStringLiteral("\u25EF"), BinarySpacing);
        add("bigsqcup", QStringLiteral("\u2A06"), NormalSpacing, true);
        add("biguplus", QStringLiteral("\u2A04"), NormalSpacing, true);
        add("bigtriangledown", QStringLiteral("\u25BD"));
        add("bigtriangleup", QStringLiteral("\u25B3"));

        add("approxeq", QStringLiteral("\u224A"), RelationSpacing);
        add("backsim", QStringLiteral("\u223D"), RelationSpacing);
        add("backsimeq", QStringLiteral("\u22CD"), RelationSpacing);
        add("because", QStringLiteral("\u2235"), RelationSpacing);
        add("between", QStringLiteral("\u226C"), RelationSpacing);
        add("bumpeq", QStringLiteral("\u224F"), RelationSpacing);
        add("Bumpeq", QStringLiteral("\u224E"), RelationSpacing);
        add("circeq", QStringLiteral("\u2257"), RelationSpacing);
        add("curlyeqprec", QStringLiteral("\u22DE"), RelationSpacing);
        add("curlyeqsucc", QStringLiteral("\u22DF"), RelationSpacing);
        add("doteq", QStringLiteral("\u2250"), RelationSpacing);
        add("Doteq", QStringLiteral("\u2251"), RelationSpacing);
        add("doteqdot", QStringLiteral("\u2251"), RelationSpacing);
        add("eqcirc", QStringLiteral("\u2256"), RelationSpacing);
        add("eqsim", QStringLiteral("\u2242"), RelationSpacing);
        add("eqslantgtr", QStringLiteral("\u2A96"), RelationSpacing);
        add("eqslantless", QStringLiteral("\u2A95"), RelationSpacing);
        add("fallingdotseq", QStringLiteral("\u2252"), RelationSpacing);
        add("risingdotseq", QStringLiteral("\u2253"), RelationSpacing);
        add("gtreqless", QStringLiteral("\u22DB"), RelationSpacing);
        add("gtreqqless", QStringLiteral("\u2A8C"), RelationSpacing);
        add("gtrless", QStringLiteral("\u2277"), RelationSpacing);
        add("lesseqgtr", QStringLiteral("\u22DA"), RelationSpacing);
        add("lesseqqgtr", QStringLiteral("\u2A8B"), RelationSpacing);
        add("lessgtr", QStringLiteral("\u2276"), RelationSpacing);
        add("lesssim", QStringLiteral("\u2272"), RelationSpacing);
        add("gtrsim", QStringLiteral("\u2273"), RelationSpacing);
        add("lessapprox", QStringLiteral("\u2A85"), RelationSpacing);
        add("gtrapprox", QStringLiteral("\u2A86"), RelationSpacing);
        add("leqq", QStringLiteral("\u2266"), RelationSpacing);
        add("geqq", QStringLiteral("\u2267"), RelationSpacing);
        add("leqslant", QStringLiteral("\u2A7D"), RelationSpacing);
        add("geqslant", QStringLiteral("\u2A7E"), RelationSpacing);
        add("lessdot", QStringLiteral("\u22D6"), RelationSpacing);
        add("gtrdot", QStringLiteral("\u22D7"), RelationSpacing);
        add("lll", QStringLiteral("\u22D8"), RelationSpacing);
        add("ggg", QStringLiteral("\u22D9"), RelationSpacing);
        add("preccurlyeq", QStringLiteral("\u227C"), RelationSpacing);
        add("succcurlyeq", QStringLiteral("\u227D"), RelationSpacing);
        add("precsim", QStringLiteral("\u227E"), RelationSpacing);
        add("succsim", QStringLiteral("\u227F"), RelationSpacing);
        add("shortmid", QStringLiteral("\u2223"), RelationSpacing);
        add("shortparallel", QStringLiteral("\u2225"), RelationSpacing);
        add("smallsmile", QStringLiteral("\u2323"), RelationSpacing);
        add("smallfrown", QStringLiteral("\u2322"), RelationSpacing);
        add("smile", QStringLiteral("\u2323"), RelationSpacing);
        add("frown", QStringLiteral("\u2322"), RelationSpacing);
        add("sqsubset", QStringLiteral("\u228F"), RelationSpacing);
        add("sqsupset", QStringLiteral("\u2290"), RelationSpacing);
        add("sqsubseteq", QStringLiteral("\u2291"), RelationSpacing);
        add("sqsupseteq", QStringLiteral("\u2292"), RelationSpacing);
        add("triangleq", QStringLiteral("\u225C"), RelationSpacing);
        add("triangleleft", QStringLiteral("\u25C1"), BinarySpacing);
        add("triangleright", QStringLiteral("\u25B7"), BinarySpacing);
        add("vartriangle", QStringLiteral("\u25B3"));
        add("vartriangleleft", QStringLiteral("\u22B2"), RelationSpacing);
        add("vartriangleright", QStringLiteral("\u22B3"), RelationSpacing);
        add("vDash", QStringLiteral("\u22A8"), RelationSpacing);
        add("Vdash", QStringLiteral("\u22A9"), RelationSpacing);
        add("Vvdash", QStringLiteral("\u22AA"), RelationSpacing);
        add("nvdash", QStringLiteral("\u22AC"), RelationSpacing);
        add("nVdash", QStringLiteral("\u22AE"), RelationSpacing);
        add("nvDash", QStringLiteral("\u22AD"), RelationSpacing);
        add("nVDash", QStringLiteral("\u22AF"), RelationSpacing);
        add("nless", QStringLiteral("\u226E"), RelationSpacing);
        add("ngtr", QStringLiteral("\u226F"), RelationSpacing);
        add("nleq", QStringLiteral("\u2270"), RelationSpacing);
        add("ngeq", QStringLiteral("\u2271"), RelationSpacing);
        add("nsim", QStringLiteral("\u2241"), RelationSpacing);
        add("ncong", QStringLiteral("\u2247"), RelationSpacing);
        add("napprox", QStringLiteral("\u2249"), RelationSpacing);
        add("nparallel", QStringLiteral("\u2226"), RelationSpacing);
        add("nmid", QStringLiteral("\u2224"), RelationSpacing);
        add("nsubset", QStringLiteral("\u2284"), RelationSpacing);
        add("nsupset", QStringLiteral("\u2285"), RelationSpacing);
        add("nsubseteq", QStringLiteral("\u2288"), RelationSpacing);
        add("nsupseteq", QStringLiteral("\u2289"), RelationSpacing);

        add("twoheadrightarrow", QStringLiteral("\u21A0"), RelationSpacing);
        add("twoheadleftarrow", QStringLiteral("\u219E"), RelationSpacing);
        add("rightarrowtail", QStringLiteral("\u21A3"), RelationSpacing);
        add("leftarrowtail", QStringLiteral("\u21A2"), RelationSpacing);
        add("hookrightarrow", QStringLiteral("\u21AA"), RelationSpacing);
        add("hookleftarrow", QStringLiteral("\u21A9"), RelationSpacing);
        add("leftharpoonup", QStringLiteral("\u21BC"), RelationSpacing);
        add("leftharpoondown", QStringLiteral("\u21BD"), RelationSpacing);
        add("rightharpoonup", QStringLiteral("\u21C0"), RelationSpacing);
        add("rightharpoondown", QStringLiteral("\u21C1"), RelationSpacing);
        add("upharpoonleft", QStringLiteral("\u21BF"), RelationSpacing);
        add("upharpoonright", QStringLiteral("\u21BE"), RelationSpacing);
        add("downharpoonleft", QStringLiteral("\u21C3"), RelationSpacing);
        add("downharpoonright", QStringLiteral("\u21C2"), RelationSpacing);
        add("rightleftharpoons", QStringLiteral("\u21CC"), RelationSpacing);
        add("leftrightharpoons", QStringLiteral("\u21CB"), RelationSpacing);
        add("rightleftarrows", QStringLiteral("\u21C4"), RelationSpacing);
        add("leftrightarrows", QStringLiteral("\u21C6"), RelationSpacing);
        add("curvearrowleft", QStringLiteral("\u21B6"), RelationSpacing);
        add("curvearrowright", QStringLiteral("\u21B7"), RelationSpacing);
        add("circlearrowleft", QStringLiteral("\u21BA"), RelationSpacing);
        add("circlearrowright", QStringLiteral("\u21BB"), RelationSpacing);
        add("downdownarrows", QStringLiteral("\u21CA"), RelationSpacing);
        add("upuparrows", QStringLiteral("\u21C8"), RelationSpacing);
        add("Lleftarrow", QStringLiteral("\u21DA"), RelationSpacing);
        add("Rrightarrow", QStringLiteral("\u21DB"), RelationSpacing);
        add("nleftarrow", QStringLiteral("\u219A"), RelationSpacing);
        add("nrightarrow", QStringLiteral("\u219B"), RelationSpacing);
        add("nLeftarrow", QStringLiteral("\u21CD"), RelationSpacing);
        add("nRightarrow", QStringLiteral("\u21CF"), RelationSpacing);
        add("nleftrightarrow", QStringLiteral("\u21AE"), RelationSpacing);
        add("nLeftrightarrow", QStringLiteral("\u21CE"), RelationSpacing);
        add("dashrightarrow", QStringLiteral("\u21E2"), RelationSpacing);
        add("dashleftarrow", QStringLiteral("\u21E0"), RelationSpacing);
        add("multimap", QStringLiteral("\u22B8"), RelationSpacing);
        add("leadsto", QStringLiteral("\u21DD"), RelationSpacing);
        add("Lsh", QStringLiteral("\u21B0"), RelationSpacing);
        add("Rsh", QStringLiteral("\u21B1"), RelationSpacing);

        add("Box", QStringLiteral("\u25A1"));
        add("Diamond", QStringLiteral("\u25C7"));
        add("diamond", QStringLiteral("\u22C4"), BinarySpacing);
        add("square", QStringLiteral("\u25A1"));
        add("blacksquare", QStringLiteral("\u25A0"));
        add("lozenge", QStringLiteral("\u25CA"));
        add("blacklozenge", QStringLiteral("\u29EB"));
        add("blacktriangle", QStringLiteral("\u25B2"));
        add("blacktriangledown", QStringLiteral("\u25BC"));
        add("blacktriangleleft", QStringLiteral("\u25C0"));
        add("blacktriangleright", QStringLiteral("\u25B6"));
        add("clubsuit", QStringLiteral("\u2663"));
        add("diamondsuit", QStringLiteral("\u2662"));
        add("heartsuit", QStringLiteral("\u2661"));
        add("spadesuit", QStringLiteral("\u2660"));
        add("flat", QStringLiteral("\u266D"));
        add("natural", QStringLiteral("\u266E"));
        add("sharp", QStringLiteral("\u266F"));
        add("checkmark", QStringLiteral("\u2713"));
        add("mho", QStringLiteral("\u2127"));
        add("Finv", QStringLiteral("\u2132"));
        add("Game", QStringLiteral("\u2141"));
        add("Bbbk", QStringLiteral("\U0001D55C"));
        add("digamma", QStringLiteral("\u03DD"));
        add("beth", QStringLiteral("\u2136"));
        add("gimel", QStringLiteral("\u2137"));
        add("daleth", QStringLiteral("\u2138"));
        add("complement", QStringLiteral("\u2201"));
        add("eth", QStringLiteral("\u00F0"));
        add("hslash", QStringLiteral("\u210F"));
        add("imath", QStringLiteral("\u0131"));
        add("jmath", QStringLiteral("\u0237"));
        add("surd", QStringLiteral("\u221A"));
        add("top", QStringLiteral("\u22A4"));
        add("bot", QStringLiteral("\u22A5"));
        add("measuredangle", QStringLiteral("\u2221"));
        add("sphericalangle", QStringLiteral("\u2222"));
        add("backprime", QStringLiteral("\u2035"));
        add("ldotp", QStringLiteral("."));
        add("cdotp", QStringLiteral("\u00B7"));
        add("yen", QStringLiteral("\u00A5"));
        add("pounds", QStringLiteral("\u00A3"));
        add("euro", QStringLiteral("\u20AC"));
        add("lt", QStringLiteral("<"), RelationSpacing);
        add("gt", QStringLiteral(">"), RelationSpacing);
        add("dotsb", QStringLiteral("\u22EF"));
        add("dotsc", QStringLiteral("\u2026"));
        add("dotsi", QStringLiteral("\u22EF"));
        add("dotsm", QStringLiteral("\u22EF"));
        add("dotso", QStringLiteral("\u2026"));

        add("ulcorner", QStringLiteral("\u231C"), OpenSpacing);
        add("urcorner", QStringLiteral("\u231D"), CloseSpacing);
        add("llcorner", QStringLiteral("\u231E"), OpenSpacing);
        add("lrcorner", QStringLiteral("\u231F"), CloseSpacing);
        add("lmoustache", QStringLiteral("\u23B0"), OpenSpacing);
        add("rmoustache", QStringLiteral("\u23B1"), CloseSpacing);
        add("lgroup", QStringLiteral("\u27EE"), OpenSpacing);
        add("rgroup", QStringLiteral("\u27EF"), CloseSpacing);
        add("arrowvert", QStringLiteral("\u2195"));
        add("Arrowvert", QStringLiteral("\u21D5"));
        add("bracevert", QStringLiteral("\u23AA"));

        // Remaining base and preloaded AMS symbols.
        addU("AA", QStringLiteral("\u00C5"));
        addU("S", QStringLiteral("\u00A7"));
        add("backepsilon", QStringLiteral("\u03F6"), RelationSpacing);
        add("bigstar", QStringLiteral("\u2605"), BinarySpacing);
        add("dagger", QStringLiteral("\u2020"), BinarySpacing);
        add("ddagger", QStringLiteral("\u2021"), BinarySpacing);
        add("diagdown", QStringLiteral("\u2572"));
        add("diagup", QStringLiteral("\u2571"));
        add("doublecap", QStringLiteral("\u22D2"), BinarySpacing);
        add("doublecup", QStringLiteral("\u22D3"), BinarySpacing);
        add("gggtr", QStringLiteral("\u22D9"), RelationSpacing);
        add("gnapprox", QStringLiteral("\u2A8A"), RelationSpacing);
        add("gneq", QStringLiteral("\u2A88"), RelationSpacing);
        add("gneqq", QStringLiteral("\u2269"), RelationSpacing);
        add("gnsim", QStringLiteral("\u22E7"), RelationSpacing);
        add("gvertneqq", QStringLiteral("\u2269"), RelationSpacing);
        add("idotsint", QStringLiteral("\u222B\u22EF\u222B"), NormalSpacing, true);
        add("iiiint", QStringLiteral("\u2A0C"), NormalSpacing, true);
        add("impliedby", QStringLiteral("\u21D0"), RelationSpacing);
        add("leftleftarrows", QStringLiteral("\u21C7"), RelationSpacing);
        add("leftrightsquigarrow", QStringLiteral("\u21AD"), RelationSpacing);
        add("lhd", QStringLiteral("\u22B2"), RelationSpacing);
        add("llless", QStringLiteral("\u22D8"), RelationSpacing);
        add("lnapprox", QStringLiteral("\u2A89"), RelationSpacing);
        add("lneq", QStringLiteral("\u2A87"), RelationSpacing);
        add("lneqq", QStringLiteral("\u2268"), RelationSpacing);
        add("lnsim", QStringLiteral("\u22E6"), RelationSpacing);
        add("looparrowleft", QStringLiteral("\u21AB"), RelationSpacing);
        add("looparrowright", QStringLiteral("\u21AC"), RelationSpacing);
        add("lvertneqq", QStringLiteral("\u2268"), RelationSpacing);
        add("maltese", QStringLiteral("\u2720"));
        add("ngeqq", QStringLiteral("\u2271"), RelationSpacing);
        add("ngeqslant", QStringLiteral("\u2271"), RelationSpacing);
        add("nleqq", QStringLiteral("\u2270"), RelationSpacing);
        add("nleqslant", QStringLiteral("\u2270"), RelationSpacing);
        add("nprec", QStringLiteral("\u2280"), RelationSpacing);
        add("npreceq", QStringLiteral("\u22E0"), RelationSpacing);
        add("nshortmid", QStringLiteral("\u2224"), RelationSpacing);
        add("nshortparallel", QStringLiteral("\u2226"), RelationSpacing);
        add("nsubseteqq", QStringLiteral("\u2288"), RelationSpacing);
        add("nsucc", QStringLiteral("\u2281"), RelationSpacing);
        add("nsucceq", QStringLiteral("\u22E1"), RelationSpacing);
        add("nsupseteqq", QStringLiteral("\u2289"), RelationSpacing);
        add("ntriangleleft", QStringLiteral("\u22EA"), RelationSpacing);
        add("ntrianglelefteq", QStringLiteral("\u22EC"), RelationSpacing);
        add("ntriangleright", QStringLiteral("\u22EB"), RelationSpacing);
        add("ntrianglerighteq", QStringLiteral("\u22ED"), RelationSpacing);
        add("pitchfork", QStringLiteral("\u22D4"), RelationSpacing);
        add("precapprox", QStringLiteral("\u2AB7"), RelationSpacing);
        add("precnapprox", QStringLiteral("\u2AB9"), RelationSpacing);
        add("precneqq", QStringLiteral("\u2AB5"), RelationSpacing);
        add("precnsim", QStringLiteral("\u22E8"), RelationSpacing);
        add("restriction", QStringLiteral("\u21BE"), RelationSpacing);
        add("rhd", QStringLiteral("\u22B3"), RelationSpacing);
        add("rightrightarrows", QStringLiteral("\u21C9"), RelationSpacing);
        add("rightsquigarrow", QStringLiteral("\u21DD"), RelationSpacing);
        add("subseteqq", QStringLiteral("\u2AC5"), RelationSpacing);
        add("subsetneq", QStringLiteral("\u228A"), RelationSpacing);
        add("subsetneqq", QStringLiteral("\u2ACB"), RelationSpacing);
        add("succapprox", QStringLiteral("\u2AB8"), RelationSpacing);
        add("succnapprox", QStringLiteral("\u2ABA"), RelationSpacing);
        add("succneqq", QStringLiteral("\u2AB6"), RelationSpacing);
        add("succnsim", QStringLiteral("\u22E9"), RelationSpacing);
        add("supseteqq", QStringLiteral("\u2AC6"), RelationSpacing);
        add("supsetneq", QStringLiteral("\u228B"), RelationSpacing);
        add("supsetneqq", QStringLiteral("\u2ACC"), RelationSpacing);
        add("therefore", QStringLiteral("\u2234"), RelationSpacing);
        add("thickapprox", QStringLiteral("\u2248"), RelationSpacing);
        add("thicksim", QStringLiteral("\u223C"), RelationSpacing);
        add("triangledown", QStringLiteral("\u25BF"));
        add("trianglelefteq", QStringLiteral("\u22B4"), RelationSpacing);
        add("trianglerighteq", QStringLiteral("\u22B5"), RelationSpacing);
        add("unlhd", QStringLiteral("\u22B4"), RelationSpacing);
        add("unrhd", QStringLiteral("\u22B5"), RelationSpacing);
        add("varDelta", QStringLiteral("\u0394"));
        add("varGamma", QStringLiteral("\u0393"));
        add("varLambda", QStringLiteral("\u039B"));
        add("varOmega", QStringLiteral("\u03A9"));
        add("varPhi", QStringLiteral("\u03A6"));
        add("varPi", QStringLiteral("\u03A0"));
        add("varPsi", QStringLiteral("\u03A8"));
        add("varSigma", QStringLiteral("\u03A3"));
        add("varTheta", QStringLiteral("\u0398"));
        add("varUpsilon", QStringLiteral("\u03A5"));
        add("varXi", QStringLiteral("\u039E"));
        add("varpropto", QStringLiteral("\u221D"), RelationSpacing);
        add("varsubsetneq", QStringLiteral("\u228A"), RelationSpacing);
        add("varsubsetneqq", QStringLiteral("\u2ACB"), RelationSpacing);
        add("varsupsetneq", QStringLiteral("\u228B"), RelationSpacing);
        add("varsupsetneqq", QStringLiteral("\u2ACC"), RelationSpacing);
        add("Subset", QStringLiteral("\u22D0"), RelationSpacing);
        add("Supset", QStringLiteral("\u22D1"), RelationSpacing);
        add("Join", QStringLiteral("\u22C8"), RelationSpacing);

        return t;
    }();
    return table;
}

const QSet<QString>& functionNames()
{
    static const QSet<QString> names = {
        QStringLiteral("sin"),  QStringLiteral("cos"),  QStringLiteral("tan"),
        QStringLiteral("cot"),  QStringLiteral("sec"),  QStringLiteral("csc"),
        QStringLiteral("arcsin"), QStringLiteral("arccos"), QStringLiteral("arctan"),
        QStringLiteral("sinh"), QStringLiteral("cosh"), QStringLiteral("tanh"),
        QStringLiteral("coth"), QStringLiteral("log"),  QStringLiteral("ln"),
        QStringLiteral("lg"),   QStringLiteral("exp"),  QStringLiteral("lim"),
        QStringLiteral("liminf"), QStringLiteral("limsup"),
        QStringLiteral("max"),  QStringLiteral("min"),  QStringLiteral("sup"),
        QStringLiteral("inf"),  QStringLiteral("det"),  QStringLiteral("dim"),
        QStringLiteral("ker"),  QStringLiteral("deg"),  QStringLiteral("gcd"),
        QStringLiteral("hom"),  QStringLiteral("arg"),  QStringLiteral("Pr"),
    };
    return names;
}

const QSet<QString>& limitFunctionNames()
{
    static const QSet<QString> names = {
        QStringLiteral("lim"), QStringLiteral("liminf"),
        QStringLiteral("limsup"), QStringLiteral("injlim"),
        QStringLiteral("projlim"), QStringLiteral("varinjlim"),
        QStringLiteral("varprojlim"), QStringLiteral("varliminf"),
        QStringLiteral("varlimsup"), QStringLiteral("max"),
        QStringLiteral("min"), QStringLiteral("sup"), QStringLiteral("inf"),
        QStringLiteral("det"),
        QStringLiteral("gcd"), QStringLiteral("Pr"),
    };
    return names;
}

QString fromCodePoint(uint cp)
{
    if (cp <= 0xFFFF)
        return QString(QChar(static_cast<ushort>(cp)));
    cp -= 0x10000;
    QString out;
    out.append(QChar(static_cast<ushort>(0xD800 + (cp >> 10))));
    out.append(QChar(static_cast<ushort>(0xDC00 + (cp & 0x3FF))));
    return out;
}

QString mathItalicGlyph(const QString& glyph)
{
    if (glyph.size() != 1)
        return glyph;
    const uint cp = glyph.at(0).unicode();
    if (cp >= 'A' && cp <= 'Z')
        return fromCodePoint(0x1D434u + (cp - 'A'));
    if (cp >= 'a' && cp <= 'z') {
        if (cp == 'h')
            return QStringLiteral("\u210E");
        return fromCodePoint(0x1D44Eu + (cp - 'a'));
    }
    if (cp >= 0x03B1 && cp <= 0x03C9)
        return fromCodePoint(0x1D6FCu + (cp - 0x03B1));
    static const QHash<uint, uint> greekVariants = {
        {0x03F5, 0x1D716}, {0x03D1, 0x1D717}, {0x03F0, 0x1D718},
        {0x03D5, 0x1D719}, {0x03F1, 0x1D71A}, {0x03D6, 0x1D71B},
    };
    const auto it = greekVariants.constFind(cp);
    if (it != greekVariants.constEnd())
        return fromCodePoint(it.value());
    return glyph;
}

const QHash<QString, QString>& mathbbTable()
{
    static const QHash<QString, QString> table = []() {
        QHash<QString, QString> t;
        const QString letters = QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
        const QVector<uint> blackboard = {
            0x1D538, 0x1D539, 0x2102, 0x1D53B,
            0x1D53C, 0x1D53D, 0x1D53E, 0x210D,
            0x1D540, 0x1D541, 0x1D542, 0x1D543,
            0x1D544, 0x2115, 0x1D546, 0x2119,
            0x211A, 0x211D, 0x1D54A, 0x1D54B,
            0x1D54C, 0x1D54D, 0x1D54E, 0x1D54F,
            0x1D548, 0x2124,
        };
        for (int i = 0; i < letters.size(); ++i)
            t.insert(QString(letters.at(i)), fromCodePoint(blackboard.at(i)));
        t.insert(QStringLiteral("0"), QStringLiteral("\U0001D7D8"));
        t.insert(QStringLiteral("1"), QStringLiteral("\U0001D7D9"));
        return t;
    }();
    return table;
}

QString mapBlackboard(const QString& text)
{
    const auto& t = mathbbTable();
    QString out;
    for (QChar c : text) {
        const auto it = t.constFind(QString(c));
        out.append(it != t.constEnd() ? it.value() : QString(c));
    }
    return out;
}

QString mapCalligraphic(const QString& text)
{
    static const QVector<uint> script = {
        0x1D49C, 0x212C, 0x1D49E, 0x1D49F,
        0x2130, 0x2131, 0x1D4A2, 0x210B,
        0x2110, 0x1D4A5, 0x1D4A6, 0x2112,
        0x2133, 0x1D4A9, 0x1D4AA, 0x1D4AB,
        0x1D4AC, 0x211B, 0x1D4AE, 0x1D4AF,
        0x1D4B0, 0x1D4B1, 0x1D4B2, 0x1D4B3,
        0x1D4B4, 0x1D4B5,
    };
    QString out;
    for (QChar c : text) {
        const int idx = c.unicode() - 'A';
        if (idx >= 0 && idx < script.size())
            out.append(fromCodePoint(script.at(idx)));
        else
            out.append(c);
    }
    return out;
}

QString mapFraktur(const QString& text)
{
    static const QVector<uint> upper = {
        0x1D504, 0x1D505, 0x212D, 0x1D507,
        0x1D508, 0x1D509, 0x1D50A, 0x210C,
        0x2111, 0x1D50D, 0x1D50E, 0x1D50F,
        0x1D510, 0x1D511, 0x1D512, 0x1D513,
        0x1D514, 0x211C, 0x1D516, 0x1D517,
        0x1D518, 0x1D519, 0x1D51A, 0x1D51B,
        0x1D51C, 0x2128,
    };
    QString out;
    for (QChar c : text) {
        const int idx = c.unicode() - 'A';
        if (idx >= 0 && idx < upper.size()) {
            out.append(fromCodePoint(upper.at(idx)));
        } else if (c >= QLatin1Char('a') && c <= QLatin1Char('z')) {
            out.append(fromCodePoint(0x1D51E + (c.unicode() - 'a')));
        } else {
            out.append(c);
        }
    }
    return out;
}

// ============================================================================
// Box tree
// ============================================================================

struct Box {
    qreal width = 0.0;
    qreal ascent = 0.0;
    qreal descent = 0.0;
    bool bigOperator = false;
    bool sideScripts = false;

    virtual ~Box() = default;
    virtual void paint(QPainter& painter, qreal x, qreal baseline) const = 0;
};

using BoxPtr = std::shared_ptr<Box>;

struct EmptyBox : Box {
    void paint(QPainter&, qreal, qreal) const override {}
};

struct SpaceBox : Box {
    explicit SpaceBox(qreal w) { width = w; }
    void paint(QPainter&, qreal, qreal) const override {}
};

struct RuleBox : Box {
    QColor color;
    RuleBox(qreal w, qreal h, const QColor& c) : color(c)
    {
        width = qMax<qreal>(0.0, w);
        ascent = qMax<qreal>(0.0, h);
        descent = 0.0;
    }
    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        painter.save();
        painter.fillRect(QRectF(x, baseline - ascent, width, ascent), color);
        painter.restore();
    }
};

struct TextBox : Box {
    QString text;
    QFont font;
    QColor color;

    TextBox(const QString& t, const QFont& f, const QColor& c)
        : text(t), font(f), color(c)
    {
        const QFontMetricsF fm(font);
        width = fm.horizontalAdvance(text);
        // Italic overhang is not part of the advance; keep a little room.
        if (font.italic())
            width += fontPixels(font) * 0.03;
        ascent = fm.ascent();
        descent = fm.descent();
        if (width < 0.0)
            width = 0.0;
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        painter.save();
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(QPointF(x, baseline), text);
        painter.restore();
    }
};

struct RowBox : Box {
    QVector<BoxPtr> items;

    void layout()
    {
        qreal x = 0.0;
        ascent = 0.0;
        descent = 0.0;
        for (const BoxPtr& item : items) {
            if (!item)
                continue;
            x += item->width;
            ascent = qMax(ascent, item->ascent);
            descent = qMax(descent, item->descent);
        }
        width = x;
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        qreal cursor = x;
        for (const BoxPtr& item : items) {
            if (!item)
                continue;
            item->paint(painter, cursor, baseline);
            cursor += item->width;
        }
    }
};

BoxPtr makeRow(QVector<BoxPtr> items)
{
    if (items.isEmpty())
        return std::make_shared<EmptyBox>();
    if (items.size() == 1)
        return items.first();
    auto row = std::make_shared<RowBox>();
    row->items = std::move(items);
    row->layout();
    return row;
}

struct FractionBox : Box {
    BoxPtr numerator;
    BoxPtr denominator;
    QColor color;
    qreal barThickness = 1.0;
    qreal axis = 0.0;
    qreal numeratorBaseline = 0.0;
    qreal denominatorBaseline = 0.0;
    qreal sidePad = 0.0;
    bool showBar = true;

    FractionBox(BoxPtr num, BoxPtr den, const QFont& font, const QColor& c,
                bool bar)
        : numerator(std::move(num)), denominator(std::move(den)), color(c),
          showBar(bar)
    {
        const qreal em = emOf(font);
        barThickness = qMax<qreal>(1.0, em / 15.0);
        axis = -0.23 * em;
        sidePad = 0.16 * em;
        const qreal gap = showBar ? 0.13 * em : 0.08 * em;

        const qreal barTop = axis - (showBar ? barThickness * 0.5 : 0.0);
        const qreal barBottom = axis + (showBar ? barThickness * 0.5 : 0.0);
        const qreal numBottom = barTop - gap;
        numeratorBaseline = numBottom - numerator->descent;
        const qreal denTop = barBottom + gap;
        denominatorBaseline = denTop + denominator->ascent;

        const qreal top = numeratorBaseline - numerator->ascent;
        const qreal bottom = denominatorBaseline + denominator->descent;
        ascent = qMax<qreal>(0.0, -top);
        descent = qMax<qreal>(0.0, bottom);
        width = qMax(numerator->width, denominator->width) + 2.0 * sidePad;
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        const qreal inner = qMax(numerator->width, denominator->width);
        const qreal numX = x + sidePad + (inner - numerator->width) * 0.5;
        const qreal denX = x + sidePad + (inner - denominator->width) * 0.5;
        numerator->paint(painter, numX, baseline + numeratorBaseline);
        if (showBar) {
            painter.save();
            painter.setPen(QPen(color, barThickness, Qt::SolidLine, Qt::FlatCap));
            painter.drawLine(QPointF(x + sidePad * 0.4, baseline + axis),
                             QPointF(x + width - sidePad * 0.4, baseline + axis));
            painter.restore();
        }
        denominator->paint(painter, denX, baseline + denominatorBaseline);
    }
};

struct ScriptBox : Box {
    BoxPtr base;
    BoxPtr upper;
    BoxPtr lower;
    qreal upperShift = 0.0;
    qreal lowerShift = 0.0;
    qreal gap = 0.0;
    bool limits = false;
    qreal upperBaseline = 0.0;
    qreal lowerBaseline = 0.0;
    qreal baseX = 0.0;
    qreal upperX = 0.0;
    qreal lowerX = 0.0;

    ScriptBox(BoxPtr b, BoxPtr sup, BoxPtr sub, const QFont& font,
              bool useLimits)
        : base(std::move(b)), upper(std::move(sup)), lower(std::move(sub)),
          limits(useLimits)
    {
        const qreal em = emOf(font);
        gap = 0.05 * em;
        if (limits && (upper || lower)) {
            width = qMax(base->width,
                         qMax(upper ? upper->width : 0.0,
                              lower ? lower->width : 0.0));
            baseX = (width - base->width) * 0.5;
            const qreal limGap = 0.16 * em;
            if (upper) {
                upperBaseline = -(base->ascent + limGap + upper->descent);
                upperX = (width - upper->width) * 0.5;
            }
            if (lower) {
                lowerBaseline = base->descent + limGap + lower->ascent;
                lowerX = (width - lower->width) * 0.5;
            }
            ascent = base->ascent;
            descent = base->descent;
            if (upper)
                ascent = qMax(ascent, -upperBaseline + upper->ascent);
            if (lower)
                descent = qMax(descent, lowerBaseline + lower->descent);
            return;
        }

        upperShift = qMax(0.38 * em, base->ascent * 0.45);
        lowerShift = qMax(0.20 * em, base->descent * 0.55);
        const qreal scriptWidth = qMax(upper ? upper->width : 0.0,
                                       lower ? lower->width : 0.0);
        width = base->width + (scriptWidth > 0.0 ? gap + scriptWidth : 0.0);
        upperX = base->width + gap;
        lowerX = base->width + gap;
        ascent = base->ascent;
        descent = base->descent;
        if (upper) {
            upperBaseline = -upperShift;
            ascent = qMax(ascent, upperShift + upper->ascent);
        }
        if (lower) {
            lowerBaseline = lowerShift;
            descent = qMax(descent, lowerShift + lower->descent);
        }
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        if (limits && (upper || lower)) {
            base->paint(painter, x + baseX, baseline);
            if (upper)
                upper->paint(painter, x + upperX, baseline + upperBaseline);
            if (lower)
                lower->paint(painter, x + lowerX, baseline + lowerBaseline);
            return;
        }
        base->paint(painter, x, baseline);
        if (upper)
            upper->paint(painter, x + upperX, baseline + upperBaseline);
        if (lower)
            lower->paint(painter, x + lowerX, baseline + lowerBaseline);
    }
};

struct RadicalBox : Box {
    BoxPtr radicand;
    BoxPtr index;
    QColor color;
    QFont font;
    qreal em = 14.0;
    qreal headerWidth = 0.0;
    qreal lineTop = 0.0;
    qreal padTop = 0.0;

    RadicalBox(BoxPtr rad, BoxPtr idx, const QFont& f, const QColor& c)
        : radicand(std::move(rad)), index(std::move(idx)), color(c), font(f)
    {
        em = emOf(font);
        headerWidth = index ? 0.95 * em : 0.62 * em;
        padTop = 0.12 * em;
        const qreal over = 0.10 * em;
        width = headerWidth + radicand->width + over;
        ascent = radicand->ascent + padTop + 0.05 * em;
        descent = qMax(radicand->descent, 0.14 * em);
        if (index)
            ascent += index->ascent * 0.55;
        lineTop = -radicand->ascent - padTop;
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        radicand->paint(painter, x + headerWidth, baseline);
        if (index) {
            index->paint(painter, x + 0.08 * em,
                         baseline + lineTop - 0.02 * em);
        }
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(color, qMax<qreal>(1.0, em / 15.0),
                            Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath path;
        const qreal topY = baseline + lineTop;
        const qreal rightX = x + width;
        path.moveTo(x + 0.06 * em, baseline - 0.04 * em);
        path.lineTo(x + 0.20 * em, baseline + 0.04 * em);
        path.lineTo(x + headerWidth * 0.53, topY);
        path.lineTo(rightX, topY);
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(path);
        painter.restore();
    }
};

struct StackBox : Box {
    BoxPtr base;
    BoxPtr over;
    BoxPtr under;
    qreal overBaseline = 0.0;
    qreal underBaseline = 0.0;

    StackBox(BoxPtr b, BoxPtr above, BoxPtr below, const QFont& font)
        : base(std::move(b)), over(std::move(above)), under(std::move(below))
    {
        const qreal em = emOf(font);
        width = qMax(base->width, qMax(over ? over->width : 0.0,
                                       under ? under->width : 0.0));
        ascent = base->ascent;
        descent = base->descent;
        if (over) {
            overBaseline = -(base->ascent + 0.12 * em + over->descent);
            ascent = qMax(ascent, -overBaseline + over->ascent);
        }
        if (under) {
            underBaseline = base->descent + 0.12 * em + under->ascent;
            descent = qMax(descent, underBaseline + under->descent);
        }
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        const qreal bx = x + (width - base->width) * 0.5;
        base->paint(painter, bx, baseline);
        if (over)
            over->paint(painter, x + (width - over->width) * 0.5,
                        baseline + overBaseline);
        if (under)
            under->paint(painter, x + (width - under->width) * 0.5,
                         baseline + underBaseline);
    }
};

QPainterPath delimiterPath(const QFont& font, const QString& glyph)
{
    if (glyph.isEmpty() || glyph == QLatin1String("."))
        return QPainterPath();
    QFont big = font;
    big.setPixelSize(200);
    big.setItalic(false);
    big.setBold(false);
    QPainterPath path;
    path.addText(0.0, 0.0, big, glyph);
    return path;
}

struct DelimiterBox : Box {
    BoxPtr content;
    QString leftGlyph;
    QString rightGlyph;
    QPainterPath leftPath;
    QPainterPath rightPath;
    QRectF leftBounds;
    QRectF rightBounds;
    qreal leftWidth = 0.0;
    qreal rightWidth = 0.0;
    qreal gap = 0.0;
    qreal targetHeight = 0.0;
    qreal centerY = 0.0;
    QColor color;
    qreal em = 14.0;

    DelimiterBox(const QString& left, const QString& right, BoxPtr body,
                 const QFont& font, const QColor& c)
        : content(std::move(body)), leftGlyph(left), rightGlyph(right),
          color(c)
    {
        em = emOf(font);
        gap = 0.12 * em;
        const qreal contentHeight = content->ascent + content->descent;
        const qreal minHeight = 1.15 * em;
        const qreal padded = contentHeight + 0.18 * em;
        targetHeight = qMax(minHeight, padded);
        centerY = (content->descent - content->ascent) * 0.5;

        leftPath = delimiterPath(font, leftGlyph);
        rightPath = delimiterPath(font, rightGlyph);
        leftBounds = leftPath.boundingRect();
        rightBounds = rightPath.boundingRect();

        auto delimiterWidth = [&](const QPainterPath& path, const QRectF& b) {
            if (path.isEmpty() || b.height() <= 0.0)
                return 0.0;
            const qreal ratio = b.width() / b.height();
            return qMax(0.07 * em, targetHeight * ratio * 0.72);
        };
        leftWidth = delimiterWidth(leftPath, leftBounds);
        rightWidth = delimiterWidth(rightPath, rightBounds);

        width = leftWidth + (leftWidth > 0 ? gap : 0.0) + content->width
                + (rightWidth > 0 ? gap : 0.0) + rightWidth;
        ascent = content->ascent + (targetHeight - contentHeight) * 0.5;
        descent = content->descent + (targetHeight - contentHeight) * 0.5;
    }

    void paintDelimiter(QPainter& painter, const QPainterPath& path,
                        const QRectF& bounds, qreal x, qreal width) const
    {
        if (path.isEmpty() || bounds.height() <= 0.0)
            return;
        QTransform transform;
        transform.translate(x, centerY - targetHeight * 0.5);
        transform.scale(width / bounds.width(), targetHeight / bounds.height());
        transform.translate(-bounds.left(), -bounds.top());
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.fillPath(transform.map(path), color);
        painter.restore();
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        if (!leftPath.isEmpty())
            paintDelimiter(painter, leftPath, leftBounds, x, leftWidth);
        const qreal contentX = x + leftWidth + (leftWidth > 0 ? gap : 0.0);
        content->paint(painter, contentX, baseline);
        if (!rightPath.isEmpty()) {
            const qreal rightX = contentX + content->width
                                 + (rightWidth > 0 ? gap : 0.0);
            paintDelimiter(painter, rightPath, rightBounds, rightX, rightWidth);
        }
    }
};

struct AccentBox : Box {
    BoxPtr base;
    QString accent;
    QColor color;
    qreal em = 14.0;
    qreal accentHeight = 0.0;
    bool under = false;
    bool wide = false;

    AccentBox(BoxPtr b, const QString& kind, const QFont& font,
              const QColor& c)
        : base(std::move(b)), accent(kind), color(c)
    {
        em = emOf(font);
        under = accent.startsWith(QLatin1String("under"));
        wide = accent.startsWith(QLatin1String("over"))
               || accent.startsWith(QLatin1String("under"));
        accentHeight = 0.24 * em;
        width = base->width;
        if (under) {
            ascent = base->ascent;
            descent = base->descent + accentHeight + 0.06 * em;
        } else {
            ascent = base->ascent + accentHeight + 0.04 * em;
            descent = base->descent;
        }
    }

    void drawArrow(QPainter& painter, qreal x0, qreal x1, qreal y,
                   bool left, bool right) const
    {
        painter.drawLine(QPointF(x0, y), QPointF(x1, y));
        const qreal head = 0.12 * em;
        if (right) {
            painter.drawLine(QPointF(x1, y), QPointF(x1 - head, y - head * 0.7));
            painter.drawLine(QPointF(x1, y), QPointF(x1 - head, y + head * 0.7));
        }
        if (left) {
            painter.drawLine(QPointF(x0, y), QPointF(x0 + head, y - head * 0.7));
            painter.drawLine(QPointF(x0, y), QPointF(x0 + head, y + head * 0.7));
        }
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        base->paint(painter, x, baseline);
        const qreal cx = x + width * 0.5;
        const qreal top = baseline - base->ascent - 0.04 * em;
        const qreal bottom = baseline + base->descent + 0.12 * em;
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(color, qMax<qreal>(1.0, em / 14.0),
                            Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);

        const QString a = accent;
        if (a == QLatin1String("hat") || a == QLatin1String("widehat")) {
            QPainterPath p;
            const qreal half = wide ? width * 0.42 : 0.24 * em;
            p.moveTo(cx - half, top);
            p.lineTo(cx, top - 0.16 * em);
            p.lineTo(cx + half, top);
            painter.drawPath(p);
        } else if (a == QLatin1String("check")) {
            QPainterPath p;
            p.moveTo(cx - 0.22 * em, top - 0.14 * em);
            p.lineTo(cx, top);
            p.lineTo(cx + 0.22 * em, top - 0.14 * em);
            painter.drawPath(p);
        } else if (a == QLatin1String("breve")) {
            QPainterPath p;
            p.moveTo(cx - 0.22 * em, top - 0.10 * em);
            p.quadTo(cx, top + 0.08 * em, cx + 0.22 * em, top - 0.10 * em);
            painter.drawPath(p);
        } else if (a == QLatin1String("acute") || a == QLatin1String("grave")) {
            const qreal dir = a == QLatin1String("acute") ? 1.0 : -1.0;
            painter.drawLine(QPointF(cx - 0.05 * em * dir, top - 0.14 * em),
                             QPointF(cx + 0.06 * em * dir, top));
        } else if (a == QLatin1String("mathring")) {
            painter.drawEllipse(QPointF(cx, top - 0.08 * em),
                                0.08 * em, 0.07 * em);
        } else if (a == QLatin1String("bar")) {
            painter.drawLine(QPointF(x + 0.05 * em, top - 0.08 * em),
                             QPointF(x + width - 0.05 * em, top - 0.08 * em));
        } else if (a == QLatin1String("vec")) {
            const qreal y = top - 0.08 * em;
            drawArrow(painter, cx - 0.26 * em, cx + 0.26 * em, y, false, true);
        } else if (a == QLatin1String("overleftarrow")
                   || a == QLatin1String("underleftarrow")) {
            const qreal y = under ? bottom : top - 0.08 * em;
            drawArrow(painter, x + 0.04 * em, x + width - 0.04 * em, y,
                      true, false);
        } else if (a == QLatin1String("overrightarrow")
                   || a == QLatin1String("underrightarrow")) {
            const qreal y = under ? bottom : top - 0.08 * em;
            drawArrow(painter, x + 0.04 * em, x + width - 0.04 * em, y,
                      false, true);
        } else if (a == QLatin1String("overleftrightarrow")
                   || a == QLatin1String("underleftrightarrow")) {
            const qreal y = under ? bottom : top - 0.08 * em;
            drawArrow(painter, x + 0.04 * em, x + width - 0.04 * em, y,
                      true, true);
        } else if (a == QLatin1String("tilde") || a == QLatin1String("widetilde")) {
            QPainterPath p;
            const qreal half = wide ? width * 0.42 : 0.24 * em;
            const qreal y = top - 0.09 * em;
            p.moveTo(cx - half, y + 0.04 * em);
            p.cubicTo(cx - half * 0.5, y - 0.10 * em,
                      cx + half * 0.2, y + 0.12 * em,
                      cx + half, y - 0.03 * em);
            painter.drawPath(p);
        } else if (a == QLatin1String("dot") || a == QLatin1String("ddot")
                   || a == QLatin1String("dddot")
                   || a == QLatin1String("ddddot")) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            const qreal r = 0.052 * em;
            QVector<qreal> offsets;
            if (a == QLatin1String("dot"))
                offsets = {0.0};
            else if (a == QLatin1String("ddot"))
                offsets = {-0.12, 0.12};
            else if (a == QLatin1String("dddot"))
                offsets = {-0.20, 0.0, 0.20};
            else
                offsets = {-0.28, -0.09, 0.09, 0.28};
            for (qreal dx : offsets)
                painter.drawEllipse(QPointF(cx + dx * em, top - 0.08 * em),
                                    r, r);
        } else if (a == QLatin1String("overline")) {
            painter.drawLine(QPointF(x + 0.02 * em, top - 0.04 * em),
                             QPointF(x + width - 0.02 * em, top - 0.04 * em));
        } else if (a == QLatin1String("underline")) {
            const qreal y = baseline + base->descent + 0.10 * em;
            painter.drawLine(QPointF(x + 0.02 * em, y),
                             QPointF(x + width - 0.02 * em, y));
        }
        painter.restore();
    }
};

struct UnderlineBox : Box {
    BoxPtr base;
    QColor color;
    qreal em = 14.0;

    UnderlineBox(BoxPtr b, const QFont& font, const QColor& c)
        : base(std::move(b)), color(c)
    {
        em = emOf(font);
        width = base->width;
        ascent = base->ascent;
        descent = base->descent + 0.14 * em;
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        base->paint(painter, x, baseline);
        painter.save();
        painter.setPen(QPen(color, qMax<qreal>(1.0, em / 15.0)));
        painter.drawLine(QPointF(x, baseline + base->descent + 0.08 * em),
                         QPointF(x + width, baseline + base->descent + 0.08 * em));
        painter.restore();
    }
};

struct BackgroundBox : Box {
    BoxPtr content;
    QColor background;
    QColor border;
    qreal borderWidth = 0.0;
    qreal pad = 0.0;

    BackgroundBox(BoxPtr body, const QColor& bg, const QColor& borderColor,
                  qreal borderPx, const QFont& font)
        : content(std::move(body)), background(bg), border(borderColor),
          borderWidth(borderPx)
    {
        const qreal em = emOf(font);
        pad = 0.20 * em;
        if (borderWidth <= 0.0 && border.isValid())
            borderWidth = qMax<qreal>(1.0, em / 14.0);
        width = content->width + 2.0 * (pad + borderWidth);
        ascent = content->ascent + pad + borderWidth;
        descent = content->descent + pad + borderWidth;
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        const QRectF rect(x, baseline - ascent, width, ascent + descent);
        painter.save();
        if (background.isValid())
            painter.fillRect(rect, background);
        if (borderWidth > 0.0 && border.isValid()) {
            painter.setPen(QPen(border, borderWidth));
            painter.setBrush(Qt::NoBrush);
            const qreal half = borderWidth * 0.5;
            painter.drawRect(rect.adjusted(half, half, -half, -half));
        }
        painter.restore();
        content->paint(painter, x + pad + borderWidth, baseline);
    }
};

struct BraceBox : Box {
    BoxPtr content;
    bool over = true;
    QColor color;
    qreal em = 14.0;

    BraceBox(BoxPtr body, bool isOver, const QFont& font, const QColor& c)
        : content(std::move(body)), over(isOver), color(c)
    {
        em = emOf(font);
        width = content->width;
        const qreal brace = 0.34 * em;
        ascent = content->ascent + (over ? brace : 0.0);
        descent = content->descent + (over ? 0.0 : brace);
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        content->paint(painter, x, baseline);
        const qreal brace = 0.28 * em;
        const qreal y = over ? baseline - content->ascent - 0.06 * em
                             : baseline + content->descent + 0.06 * em;
        const qreal dir = over ? -1.0 : 1.0;
        const qreal left = x + 0.04 * em;
        const qreal right = x + width - 0.04 * em;
        const qreal mid = (left + right) * 0.5;
        QPainterPath path;
        path.moveTo(left, y);
        path.cubicTo(left + 0.04 * em, y + dir * brace * 0.55,
                     mid - 0.10 * em, y + dir * brace * 0.55,
                     mid, y + dir * brace);
        path.cubicTo(mid + 0.10 * em, y + dir * brace * 0.55,
                     right - 0.04 * em, y + dir * brace * 0.55,
                     right, y);
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(color, qMax<qreal>(1.0, em / 15.0),
                            Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(path);
        painter.restore();
    }
};

struct SizedDelimiterBox : Box {
    QPainterPath path;
    QRectF bounds;
    qreal em = 14.0;
    qreal centerY = 0.0;
    QColor color;

    SizedDelimiterBox(const QString& glyph, const QFont& font,
                      const QColor& c, qreal sizeEm)
        : em(emOf(font)), color(c)
    {
        path = delimiterPath(font, glyph);
        bounds = path.boundingRect();
        const qreal targetHeight = sizeEm * em;
        if (path.isEmpty() || bounds.height() <= 0.0) {
            width = 0.0;
            ascent = 0.0;
            descent = 0.0;
            return;
        }
        const qreal ratio = bounds.width() / bounds.height();
        width = qMax(0.08 * em, targetHeight * ratio * 0.72);
        centerY = -0.25 * em;
        ascent = centerY + targetHeight * 0.5;
        descent = targetHeight * 0.5 - centerY;
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        if (path.isEmpty() || bounds.height() <= 0.0)
            return;
        const qreal targetHeight = ascent + descent;
        QTransform transform;
        transform.translate(x, baseline + centerY - targetHeight * 0.5);
        transform.scale(width / bounds.width(), targetHeight / bounds.height());
        transform.translate(-bounds.left(), -bounds.top());
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.fillPath(transform.map(path), color);
        painter.restore();
    }
};

struct PhantomBox : Box {
    BoxPtr content;
    bool showWidth = true;
    bool showHeight = true;
    bool showDepth = true;
    bool visible = false;

    PhantomBox(BoxPtr body, bool w, bool h, bool d, bool paintContent = false)
        : content(std::move(body)), showWidth(w), showHeight(h),
          showDepth(d), visible(paintContent)
    {
        width = showWidth ? content->width : 0.0;
        ascent = showHeight ? content->ascent : 0.0;
        descent = showDepth ? content->descent : 0.0;
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        if (visible)
            content->paint(painter, x, baseline);
    }
};

struct ShiftBox : Box {
    BoxPtr content;
    qreal dx = 0.0;
    qreal dy = 0.0;

    ShiftBox(BoxPtr body, qreal xShift, qreal yShift)
        : content(std::move(body)), dx(xShift), dy(yShift)
    {
        width = content->width + qMax<qreal>(0.0, dx);
        ascent = qMax<qreal>(0.0, content->ascent - dy);
        descent = qMax<qreal>(0.0, content->descent + dy);
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        content->paint(painter, x + dx, baseline + dy);
    }
};

struct OverlapBox : Box {
    BoxPtr content;
    int mode = 0;  // 0 = rlap, 1 = llap, 2 = clap
    qreal em = 14.0;

    OverlapBox(BoxPtr body, int kind, const QFont& font)
        : content(std::move(body)), mode(kind)
    {
        em = emOf(font);
        width = 0.0;
        ascent = content->ascent;
        descent = content->descent;
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        qreal px = x;
        if (mode == 1)
            px -= content->width;
        else if (mode == 2)
            px -= content->width * 0.5;
        content->paint(painter, px, baseline);
    }
};

struct CancelBox : Box {
    BoxPtr content;
    int mode = 0;  // 0 slash, 1 backslash, 2 both
    QColor color;
    qreal em = 14.0;

    CancelBox(BoxPtr body, int kind, const QFont& font, const QColor& c)
        : content(std::move(body)), mode(kind), color(c)
    {
        em = emOf(font);
        width = content->width;
        ascent = content->ascent;
        descent = content->descent;
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        content->paint(painter, x, baseline);
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(color, qMax<qreal>(1.0, em / 15.0),
                            Qt::SolidLine, Qt::RoundCap));
        const qreal x0 = x - 0.05 * em;
        const qreal x1 = x + width + 0.05 * em;
        const qreal top = baseline - ascent - 0.05 * em;
        const qreal bottom = baseline + descent + 0.05 * em;
        if (mode == 0 || mode == 2)
            painter.drawLine(QPointF(x0, bottom), QPointF(x1, top));
        if (mode == 1 || mode == 2)
            painter.drawLine(QPointF(x0, top), QPointF(x1, bottom));
        painter.restore();
    }
};

struct MatrixBox : Box {
    QVector<QVector<BoxPtr>> cells;
    QVector<qreal> columnWidths;
    QVector<qreal> rowAscents;
    QVector<qreal> rowDescents;
    QVector<qreal> rowBaselines;
    QVector<qreal> columnLefts;
    QString leftGlyph;
    QString rightGlyph;
    QPainterPath leftPath;
    QPainterPath rightPath;
    QRectF leftBounds;
    QRectF rightBounds;
    qreal leftWidth = 0.0;
    qreal rightWidth = 0.0;
    qreal columnGap = 0.0;
    qreal rowGap = 0.0;
    qreal bodyWidth = 0.0;
    qreal bodyTop = 0.0;
    qreal delimiterHeight = 0.0;
    QColor color;
    QFont font;
    qreal em = 14.0;
    int alignMode = 0;  // 0 = centered, 1 = left, 2 = right-then-left
    QVector<int> columnAlignments;  // per-column: 0 center, 1 left, 2 right

    MatrixBox(QString left, QString right, const QFont& f, const QColor& c,
              int alignment)
        : leftGlyph(std::move(left)), rightGlyph(std::move(right)), color(c),
          font(f), alignMode(alignment)
    {
        em = emOf(font);
        columnGap = 0.85 * em;
        rowGap = 0.30 * em;
        leftPath = delimiterPath(font, leftGlyph);
        rightPath = delimiterPath(font, rightGlyph);
        leftBounds = leftPath.boundingRect();
        rightBounds = rightPath.boundingRect();
    }

    void finish()
    {
        int columns = 0;
        for (const auto& row : cells)
            columns = qMax(columns, static_cast<int>(row.size()));
        if (columns == 0) {
            cells.clear();
            return;
        }
        columnWidths.fill(0.0, columns);
        rowAscents.fill(0.0, cells.size());
        rowDescents.fill(0.0, cells.size());
        rowBaselines.fill(0.0, cells.size());
        columnLefts.fill(0.0, columns);

        for (int r = 0; r < cells.size(); ++r) {
            for (int c = 0; c < cells[r].size(); ++c) {
                const BoxPtr& cell = cells[r][c];
                if (!cell)
                    continue;
                columnWidths[c] = qMax(columnWidths[c], cell->width);
                rowAscents[r] = qMax(rowAscents[r], cell->ascent);
                rowDescents[r] = qMax(rowDescents[r], cell->descent);
            }
        }
        bodyWidth = 0.0;
        qreal cx = 0.0;
        for (int c = 0; c < columns; ++c) {
            columnLefts[c] = cx;
            cx += columnWidths[c];
            if (c + 1 < columns)
                cx += columnGap;
        }
        bodyWidth = cx;

        qreal totalHeight = 0.0;
        for (int r = 0; r < cells.size(); ++r) {
            totalHeight += rowAscents[r] + rowDescents[r];
            if (r + 1 < cells.size())
                totalHeight += rowGap;
        }
        bodyTop = -totalHeight * 0.5;
        qreal cursor = bodyTop;
        for (int r = 0; r < cells.size(); ++r) {
            rowBaselines[r] = cursor + rowAscents[r];
            cursor += rowAscents[r] + rowDescents[r] + rowGap;
        }

        delimiterHeight = qMax(totalHeight + 0.30 * em, 1.15 * em);
        auto delimiterWidth = [&](const QPainterPath& path, const QRectF& b) {
            if (path.isEmpty() || b.height() <= 0.0)
                return 0.0;
            return qMax(0.07 * em,
                        delimiterHeight * (b.width() / b.height()) * 0.72);
        };
        leftWidth = delimiterWidth(leftPath, leftBounds);
        rightWidth = delimiterWidth(rightPath, rightBounds);
        const qreal gap = 0.12 * em;
        width = leftWidth + (leftWidth > 0 ? gap : 0.0) + bodyWidth
                + (rightWidth > 0 ? gap : 0.0) + rightWidth;
        ascent = delimiterHeight * 0.5;
        descent = delimiterHeight * 0.5;
    }

    void paintDelimiter(QPainter& painter, const QPainterPath& path,
                        const QRectF& bounds, qreal x, qreal width) const
    {
        if (path.isEmpty() || bounds.height() <= 0.0)
            return;
        const qreal center = (ascent - descent) * 0.5;
        QTransform transform;
        transform.translate(x, center - delimiterHeight * 0.5);
        transform.scale(width / bounds.width(), delimiterHeight / bounds.height());
        transform.translate(-bounds.left(), -bounds.top());
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.fillPath(transform.map(path), color);
        painter.restore();
    }

    void paint(QPainter& painter, qreal x, qreal baseline) const override
    {
        if (cells.isEmpty())
            return;
        if (!leftPath.isEmpty())
            paintDelimiter(painter, leftPath, leftBounds, x, leftWidth);
        const qreal gap = 0.12 * em;
        const qreal bodyX = x + leftWidth + (leftWidth > 0 ? gap : 0.0);
        for (int r = 0; r < cells.size(); ++r) {
            for (int c = 0; c < cells[r].size(); ++c) {
                const BoxPtr& cell = cells[r][c];
                if (!cell)
                    continue;
                qreal cellX = bodyX + columnLefts[c];
                int align = alignMode;
                if (c < columnAlignments.size())
                    align = columnAlignments.at(c);
                else if (alignMode == 2)
                    align = (c % 2 == 0) ? 2 : 1;
                if (align == 0) {
                    cellX += (columnWidths[c] - cell->width) * 0.5;
                } else if (align == 2) {
                    cellX += (columnWidths[c] - cell->width);
                }
                cell->paint(painter, cellX, baseline + rowBaselines[r]);
            }
        }
        if (!rightPath.isEmpty())
            paintDelimiter(painter, rightPath, rightBounds,
                           bodyX + bodyWidth + gap, rightWidth);
    }
};

// ============================================================================
// Parser
// ============================================================================

enum class MathCharMap {
    Normal,
    Blackboard,
    Calligraphic,
    Fraktur,
};

struct Style {
    QFont font;
    QColor color;
    bool italic = false;
    bool bold = false;
    bool roman = false;
    bool display = false;
    bool mathDefault = true;
    MathCharMap charMap = MathCharMap::Normal;
};

Style scriptStyle(const Style& style)
{
    Style out = style;
    qreal px = fontPixels(out.font) * 0.70;
    px = qMax<qreal>(8.0, px);
    out.font.setPixelSize(qRound(px));
    return out;
}

enum class Stop {
    None,
    Group,
    Right,
    Environment,
    CellOrRow,
    Substack,
};

class Parser {
public:
    Parser(const QString& source, const QFont& baseFont, const QColor& color,
           bool display)
        : m_source(source), m_color(color), m_display(display)
    {
        m_baseFont = baseFont;
        m_basePixel = fontPixels(baseFont);
        if (m_basePixel < 7.0)
            m_basePixel = 7.0;
        m_baseFont.setPixelSize(qRound(m_basePixel));
    }

    BoxPtr parse()
    {
        Style root;
        root.font = makeMathFont(m_baseFont, false, false, false);
        root.color = m_color;
        root.display = m_display;
        BoxPtr box = parseSequence(root, Stop::None);
        if (!box) {
            box = std::make_shared<EmptyBox>();
        }
        return box;
    }

private:
    QString m_source;
    QColor m_color;
    QHash<QString, QColor> m_userColors;
    QHash<QString, QString> m_userOperators;
    struct MacroDef {
        int args = 0;
        QString optionalDefault;
        bool hasOptional = false;
        QString body;
    };
    QHash<QString, MacroDef> m_macros;
    bool m_display = false;
    QFont m_baseFont;
    qreal m_basePixel = 14.0;
    int m_pos = 0;
    int m_macroDepth = 0;

    QColor ink(const Style& style) const
    {
        return style.color.isValid() ? style.color : m_color;
    }

    QFont fontFor(const Style& style, bool bold, bool italic) const
    {
        QFont font = style.font;
        if (style.mathDefault) {
            if (bold && style.roman && !italic) {
                // \mathbf / f: upright bold Computer Modern Roman.
                const QString family = latexTextFamily();
                if (!family.isEmpty())
                    setFontFamilies(font, family, m_baseFont.family());
                font.setBold(true);
                font.setItalic(false);
            } else {
                QString family = latexMathFamily();
                if (family.isEmpty())
                    family = latexTextFamily();
                if (!family.isEmpty())
                    setFontFamilies(font, family, latexMathFallback(family));
                font.setBold(bold);
                // Italic math glyphs come from Unicode math-italic code
                // points, not from a synthetically slanted face.
                font.setItalic(false);
            }
        } else {
            font.setBold(bold);
            font.setItalic(italic);
        }
        font.setHintingPreference(QFont::PreferNoHinting);
        return font;
    }

    bool atEnd() const { return m_pos >= m_source.size(); }
    QChar peek(int offset = 0) const
    {
        const int i = m_pos + offset;
        return i >= 0 && i < m_source.size() ? m_source.at(i) : QChar();
    }

    void skipSpaces()
    {
        while (m_pos < m_source.size()) {
            const QChar c = m_source.at(m_pos);
            if (c.isSpace() || c.unicode() == 0x00A0)
                ++m_pos;
            else
                break;
        }
    }

    QString readCommandName()
    {
        if (atEnd() || m_source.at(m_pos) != QLatin1Char('\\'))
            return QString();
        ++m_pos;
        if (atEnd())
            return QString();
        const QChar c = m_source.at(m_pos);
        if (c.isLetter()) {
            const int start = m_pos;
            while (m_pos < m_source.size() && m_source.at(m_pos).isLetter())
                ++m_pos;
            return m_source.mid(start, m_pos - start);
        }
        ++m_pos;
        return QString(c);
    }

    QString readRawGroup()
    {
        skipSpaces();
        if (atEnd() || m_source.at(m_pos) != QLatin1Char('{'))
            return QString();
        ++m_pos;
        int depth = 1;
        const int start = m_pos;
        while (m_pos < m_source.size()) {
            const QChar c = m_source.at(m_pos);
            if (c == QLatin1Char('\\') && m_pos + 1 < m_source.size()) {
                m_pos += 2;
                continue;
            }
            if (c == QLatin1Char('{')) {
                ++depth;
            } else if (c == QLatin1Char('}')) {
                --depth;
                if (depth == 0) {
                    const QString raw = m_source.mid(start, m_pos - start);
                    ++m_pos;
                    return raw;
                }
            }
            ++m_pos;
        }
        return m_source.mid(start);
    }

    QString readEnvName()
    {
        skipSpaces();
        if (atEnd() || m_source.at(m_pos) != QLatin1Char('{'))
            return QString();
        return readRawGroup().trimmed();
    }

    bool isStopToken(Stop stop)
    {
        if (atEnd())
            return true;
        const QChar c = m_source.at(m_pos);
        switch (stop) {
        case Stop::Group:
            return c == QLatin1Char('}');
        case Stop::Right:
            if (c != QLatin1Char('\\'))
                return false;
            {
                const int save = m_pos;
                const QString name = readCommandName();
                m_pos = save;
                return name == QLatin1String("right");
            }
        case Stop::Environment:
            if (c != QLatin1Char('\\'))
                return false;
            {
                const int save = m_pos;
                const QString name = readCommandName();
                m_pos = save;
                return name == QLatin1String("end");
            }
        case Stop::CellOrRow:
            if (c == QLatin1Char('&'))
                return true;
            if (c == QLatin1Char('\\')) {
                const int save = m_pos;
                const QString name = readCommandName();
                m_pos = save;
                return name == QLatin1String("\\") || name == QLatin1String("cr")
                       || name == QLatin1String("end");
            }
            return false;
        case Stop::Substack:
            if (c == QLatin1Char('&') || c == QLatin1Char('}'))
                return true;
            if (c == QLatin1Char('\\')) {
                const int save = m_pos;
                const QString name = readCommandName();
                m_pos = save;
                return name == QLatin1String("\\") || name == QLatin1String("cr")
                       || name == QLatin1String("end");
            }
            return false;
        case Stop::None:
        default:
            return false;
        }
    }

    // Reads one delimiter token (character or command) for \left / \right.
    QString readDelimiter()
    {
        skipSpaces();
        if (atEnd())
            return QString();
        if (m_source.at(m_pos) == QLatin1Char('\\')) {
            const QString name = readCommandName();
            if (name == QLatin1String("{") || name == QLatin1String("lbrace"))
                return QStringLiteral("{");
            if (name == QLatin1String("}") || name == QLatin1String("rbrace"))
                return QStringLiteral("}");
            if (name == QLatin1String("|"))
                return QStringLiteral("\u2016");
            const auto& table = symbolTable();
            const auto it = table.constFind(name);
            if (it != table.constEnd())
                return it->glyph;
            return QString();
        }
        const QChar c = m_source.at(m_pos);
        ++m_pos;
        if (c == QLatin1Char('.'))
            return QStringLiteral(".");
        return QString(c);
    }

    static bool isInfixFractionCommand(const QString& name)
    {
        return name == QLatin1String("over") || name == QLatin1String("atop")
               || name == QLatin1String("choose") || name == QLatin1String("above")
               || name == QLatin1String("brace") || name == QLatin1String("brack")
               || name == QLatin1String("atopwithdelims")
               || name == QLatin1String("abovewithdelims")
               || name == QLatin1String("overwithdelims");
    }

    BoxPtr parseInfixFraction(const QString& name, Style& style, Stop stop,
                              BoxPtr numerator)
    {
        bool showBar = true;
        QString left;
        QString right;
        qreal thickness = -1.0;
        if (name == QLatin1String("atop")
            || name == QLatin1String("choose")
            || name == QLatin1String("brace")
            || name == QLatin1String("brack")) {
            showBar = false;
        }
        if (name == QLatin1String("choose")) {
            left = QStringLiteral("(");
            right = QStringLiteral(")");
        } else if (name == QLatin1String("brace")) {
            left = QStringLiteral("{");
            right = QStringLiteral("}");
        } else if (name == QLatin1String("brack")) {
            left = QStringLiteral("[");
            right = QStringLiteral("]");
        }
        if (name == QLatin1String("above")
            || name == QLatin1String("abovewithdelims")) {
            if (name == QLatin1String("abovewithdelims")) {
                left = readDelimiter();
                right = readDelimiter();
            }
            thickness = parseDimension(readRawDimension(), emOf(style.font));
            showBar = true;
            if (thickness <= 0.0)
                showBar = false;
        } else if (name == QLatin1String("atopwithdelims")) {
            left = readDelimiter();
            right = readDelimiter();
        } else if (name == QLatin1String("overwithdelims")) {
            left = readDelimiter();
            right = readDelimiter();
        }
        BoxPtr denominator = parseSequence(style, stop);
        BoxPtr frac = std::make_shared<FractionBox>(numerator, denominator,
                                                    style.font, ink(style),
                                                    showBar);
        if (!left.isEmpty() || !right.isEmpty()) {
            if (left == QLatin1String("."))
                left.clear();
            if (right == QLatin1String("."))
                right.clear();
            return std::make_shared<DelimiterBox>(left, right, frac, style.font,
                                                  ink(style));
        }
        return frac;
    }

    BoxPtr parseSequence(const Style& styleIn, Stop stop)
    {
        Style style = styleIn;
        auto row = std::make_shared<RowBox>();
        bool expectOperand = true;
        bool pendingTrailingSpace = false;
        qreal pendingSpaceWidth = 0.0;
        const qreal em = emOf(style.font);

        while (!atEnd()) {
            if (isStopToken(stop))
                break;
            const int before = m_pos;
            skipSpaces();
            if (atEnd() || isStopToken(stop))
                break;

            if (peek() == QLatin1Char('\\')) {
                const int save = m_pos;
                const QString cmd = readCommandName();
                if (isInfixFractionCommand(cmd)) {
                    BoxPtr numerator = makeRow(std::move(row->items));
                    row->items.clear();
                    row->items.append(parseInfixFraction(cmd, style, stop,
                                                         numerator));
                    break;
                }
                m_pos = save;
            }

            // A stray script marker attaches to the previous atom; if there is
            // none yet, render an empty base.
            if (peek() == QLatin1Char('^') || peek() == QLatin1Char('_')) {
                // Let parseAtomWithScripts create an empty base at this point;
                // we cannot retroactively change an already appended box, so
                // append a fresh empty-base script box.
                BoxPtr atom = parseAtomWithScripts(style, nullptr, nullptr);
                if (atom) {
                    row->items.append(atom);
                    expectOperand = false;
                    pendingTrailingSpace = false;
                }
                continue;
            }

            int spacing = NormalSpacing;
            bool big = false;
            BoxPtr atom = parseAtomWithScripts(style, &spacing, &big);
            if (!atom) {
                if (m_pos == before)
                    ++m_pos;
                continue;
            }

            if (pendingTrailingSpace) {
                row->items.append(std::make_shared<SpaceBox>(pendingSpaceWidth));
                pendingTrailingSpace = false;
            }

            if (spacing == BinarySpacing) {
                if (expectOperand) {
                    spacing = NormalSpacing;  // unary sign
                } else {
                    row->items.append(std::make_shared<SpaceBox>(0.20 * em));
                }
            } else if (spacing == RelationSpacing) {
                if (!row->items.isEmpty() && !expectOperand)
                    row->items.append(std::make_shared<SpaceBox>(0.26 * em));
            } else if (spacing == PunctuationSpacing) {
                if (!row->items.isEmpty())
                    row->items.append(std::make_shared<SpaceBox>(0.08 * em));
            }

            row->items.append(atom);

            if (spacing == BinarySpacing || spacing == RelationSpacing) {
                pendingTrailingSpace = true;
                pendingSpaceWidth = spacing == RelationSpacing ? 0.26 * em
                                                               : 0.20 * em;
                expectOperand = true;
            } else if (spacing == PunctuationSpacing) {
                pendingTrailingSpace = true;
                pendingSpaceWidth = 0.12 * em;
                expectOperand = true;
            } else if (spacing == OpenSpacing) {
                expectOperand = true;
            } else if (spacing == CloseSpacing) {
                expectOperand = false;
            } else {
                expectOperand = false;
            }
        }
        return makeRow(std::move(row->items));
    }

    BoxPtr parseScriptArgument(const Style& style)
    {
        Style scripted = scriptStyle(style);
        skipSpaces();
        if (atEnd())
            return std::make_shared<EmptyBox>();
        if (peek() == QLatin1Char('{')) {
            ++m_pos;
            BoxPtr content = parseSequence(scripted, Stop::Group);
            if (!atEnd() && peek() == QLatin1Char('}'))
                ++m_pos;
            return content;
        }
        return parseAtom(scripted, nullptr, nullptr);
    }

    BoxPtr parseAtomWithScripts(Style& style, int* spacingOut,
                                bool* bigOut)
    {
        skipSpaces();
        BoxPtr base;
        int spacing = NormalSpacing;
        bool big = false;

        if (!atEnd()
            && (peek() == QLatin1Char('^') || peek() == QLatin1Char('_'))) {
            base = std::make_shared<EmptyBox>();
        } else {
            base = parseAtom(style, &spacing, &big);
        }

        if (!base) {
            if (spacingOut)
                *spacingOut = spacing;
            if (bigOut)
                *bigOut = big;
            return nullptr;
        }

        BoxPtr upper;
        BoxPtr lower;
        bool useLimits = false;
        const bool display = style.display;

        // \limits / \nolimits and scripts may appear in any order.
        for (;;) {
            skipSpaces();
            if (atEnd())
                break;
            if (peek() == QLatin1Char('\'')) {
                ++m_pos;
                Style supStyle = scriptStyle(style);
                BoxPtr prime = std::make_shared<TextBox>(
                    QStringLiteral("\u2032"), supStyle.font, ink(style));
                if (upper) {
                    auto row = std::make_shared<RowBox>();
                    row->items = {upper, prime};
                    row->layout();
                    upper = row;
                } else {
                    upper = prime;
                }
                continue;
            }
            if (peek() != QLatin1Char('^') && peek() != QLatin1Char('_')) {
                if (peek() == QLatin1Char('\\')) {
                    const int save = m_pos;
                    const QString name = readCommandName();
                    if (name == QLatin1String("limits")) {
                        useLimits = true;
                        continue;
                    }
                    if (name == QLatin1String("nolimits")) {
                        useLimits = false;
                        continue;
                    }
                    m_pos = save;
                }
                break;
            }
            const QChar marker = peek();
            ++m_pos;
            BoxPtr script = parseScriptArgument(style);
            if (marker == QLatin1Char('^')) {
                if (upper) {
                    auto row = std::make_shared<RowBox>();
                    row->items = {upper, std::make_shared<SpaceBox>(0.05 * emOf(style.font)), script};
                    row->layout();
                    upper = row;
                } else {
                    upper = script;
                }
            } else {
                if (lower) {
                    auto row = std::make_shared<RowBox>();
                    row->items = {lower, std::make_shared<SpaceBox>(0.05 * emOf(style.font)), script};
                    row->layout();
                    lower = row;
                } else {
                    lower = script;
                }
            }
        }

        if (upper || lower) {
            const bool limits = display && !base->sideScripts
                                   && (useLimits || big);
            base = std::make_shared<ScriptBox>(base, upper, lower, style.font,
                                               limits);
            base->bigOperator = big;
        }

        if (spacingOut)
            *spacingOut = spacing;
        if (bigOut)
            *bigOut = big;
        return base;
    }

    BoxPtr parseArgument(Style style)
    {
        skipSpaces();
        if (atEnd())
            return std::make_shared<EmptyBox>();
        if (peek() == QLatin1Char('{')) {
            ++m_pos;
            BoxPtr content = parseSequence(style, Stop::Group);
            if (!atEnd() && peek() == QLatin1Char('}'))
                ++m_pos;
            return content;
        }
        return parseAtom(style, nullptr, nullptr);
    }

    BoxPtr parseAtom(Style& style, int* spacingOut, bool* bigOut)
    {
        skipSpaces();
        if (atEnd())
            return nullptr;

        const QChar c = peek();
        if (c == QLatin1Char('{')) {
            ++m_pos;
            BoxPtr content = parseSequence(style, Stop::Group);
            if (!atEnd() && peek() == QLatin1Char('}'))
                ++m_pos;
            return content;
        }
        if (c == QLatin1Char('}')) {
            ++m_pos;
            return std::make_shared<EmptyBox>();
        }
        if (c == QLatin1Char('&')) {
            ++m_pos;
            return std::make_shared<EmptyBox>();
        }
        if (c == QLatin1Char('\\')) {
            return parseCommand(style, spacingOut, bigOut);
        }
        if (c == QLatin1Char('~')) {
            ++m_pos;
            return std::make_shared<SpaceBox>(0.28 * emOf(style.font));
        }
        if (c.isDigit()) {
            int start = m_pos;
            while (m_pos < m_source.size()
                   && (m_source.at(m_pos).isDigit()
                       || (m_source.at(m_pos) == QLatin1Char('.')
                           && m_pos + 1 < m_source.size()
                           && m_source.at(m_pos + 1).isDigit()))) {
                ++m_pos;
            }
            if (spacingOut)
                *spacingOut = NormalSpacing;
            QString digits = m_source.mid(start, m_pos - start);
            if (style.charMap == MathCharMap::Blackboard)
                digits = mapBlackboard(digits);
            QFont font = fontFor(style, style.bold, false);
            return std::make_shared<TextBox>(digits, font, ink(style));
        }
        if (c.isLetter()) {
            ++m_pos;
            if (spacingOut)
                *spacingOut = NormalSpacing;
            QString glyph(c);
            bool mapped = false;
            if (style.charMap == MathCharMap::Blackboard) {
                glyph = mapBlackboard(glyph);
                mapped = true;
            } else if (style.charMap == MathCharMap::Calligraphic) {
                glyph = mapCalligraphic(glyph);
                mapped = true;
            } else if (style.charMap == MathCharMap::Fraktur) {
                glyph = mapFraktur(glyph);
                mapped = true;
            }
            const bool upright = mapped || style.roman || c.unicode() > 0x2E80;
            const bool italic = !upright && (style.italic || !style.roman);
            if (italic && !mapped)
                glyph = mathItalicGlyph(glyph);
            QFont font = fontFor(style, style.bold, italic);
            return std::make_shared<TextBox>(glyph, font, ink(style));
        }

        // Single-character operators and punctuation.
        ++m_pos;
        int spacing = NormalSpacing;
        QString glyph(c);
        switch (c.unicode()) {
        case '+':
        case '-':
        case '*':
        case 0x2212:
            spacing = BinarySpacing;
            if (c == QLatin1Char('-'))
                glyph = QStringLiteral("\u2212");
            break;
        case '=':
        case '<':
        case '>':
            spacing = RelationSpacing;
            break;
        case ',':
        case ';':
            spacing = PunctuationSpacing;
            break;
        case '(':
        case '[':
            spacing = OpenSpacing;
            break;
        case ')':
        case ']':
            spacing = CloseSpacing;
            break;
        default:
            break;
        }
        if (spacingOut)
            *spacingOut = spacing;
        QFont font = fontFor(style, style.bold, false);
        return std::make_shared<TextBox>(glyph, font, ink(style));
    }

    QString readBracketGroup()
    {
        skipSpaces();
        if (atEnd() || peek() != QLatin1Char('['))
            return QString();
        ++m_pos;
        int depth = 1;
        const int start = m_pos;
        while (m_pos < m_source.size()) {
            const QChar c = m_source.at(m_pos);
            if (c == QLatin1Char('\\') && m_pos + 1 < m_source.size()) {
                m_pos += 2;
                continue;
            }
            if (c == QLatin1Char('[')) {
                ++depth;
            } else if (c == QLatin1Char(']')) {
                --depth;
                if (depth == 0) {
                    const QString raw = m_source.mid(start, m_pos - start);
                    ++m_pos;
                    return raw;
                }
            }
            ++m_pos;
        }
        return m_source.mid(start);
    }

    qreal parseDimension(const QString& raw, qreal em) const
    {
        static const QRegularExpression re(
            QStringLiteral("^\\s*([+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+))\\s*([a-zA-Z]*)\\s*$"));
        const QRegularExpressionMatch match = re.match(raw.trimmed());
        if (!match.hasMatch())
            return 0.0;
        qreal value = match.captured(1).toDouble();
        const QString unit = match.captured(2).toLower();
        if (unit.isEmpty() || unit == QLatin1String("pt") == false) {
            // handled below
        }
        if (unit.isEmpty() || unit == QLatin1String("em"))
            return value * em;
        if (unit == QLatin1String("ex"))
            return value * 0.45 * em;
        if (unit == QLatin1String("mu"))
            return value * em / 18.0;
        if (unit == QLatin1String("px"))
            return value;
        if (unit == QLatin1String("pt"))
            return value * 96.0 / 72.0;
        if (unit == QLatin1String("pc"))
            return value * 16.0;
        if (unit == QLatin1String("in"))
            return value * 96.0;
        if (unit == QLatin1String("cm"))
            return value * 37.7952756;
        if (unit == QLatin1String("mm"))
            return value * 3.77952756;
        if (unit == QLatin1String("bp"))
            return value * 96.0 / 72.0;
        if (unit == QLatin1String("dd"))
            return value * 1238.0 / 1157.0 * 96.0 / 72.0;
        if (unit == QLatin1String("cc"))
            return value * 12.0 * 1238.0 / 1157.0 * 96.0 / 72.0;
        if (unit == QLatin1String("sp"))
            return value * 96.0 / 72.0 / 65536.0;
        return value * em;
    }

    QString readRawDimension()
    {
        skipSpaces();
        if (atEnd())
            return QString();
        if (peek() == QLatin1Char('{'))
            return readRawGroup();
        const int start = m_pos;
        while (m_pos < m_source.size()) {
            const QChar c = m_source.at(m_pos);
            if (c.isSpace() || c == QLatin1Char('\\') || c == QLatin1Char('{')
                || c == QLatin1Char('}') || c == QLatin1Char('^')
                || c == QLatin1Char('_')) {
                break;
            }
            ++m_pos;
        }
        return m_source.mid(start, m_pos - start);
    }

    QFont textFontFor(bool bold, bool italic, int kind) const
    {
        QFont font = m_baseFont;
        if (kind == 1 && !sansFamily().isEmpty()) {
            setFontFamilies(font, sansFamily(), m_baseFont.family());
        } else if (kind == 2 && !monoFamily().isEmpty()) {
            setFontFamilies(font, monoFamily(), m_baseFont.family());
        } else {
            QString family = latexTextFamily();
            if (bold && family.startsWith(QLatin1String("jsMath-cmr"))) {
                const QString boldFamily = pickFirstFamily(
                    {QStringLiteral("jsMath-cmbx10")});
                if (!boldFamily.isEmpty()) {
                    family = boldFamily;
                    bold = false;
                }
            }
            if (!family.isEmpty())
                setFontFamilies(font, family, m_baseFont.family());
        }
        font.setBold(bold);
        font.setItalic(italic);
        font.setHintingPreference(QFont::PreferNoHinting);
        return font;
    }

    QString cleanTextRaw(QString raw) const
    {
        raw.replace(QStringLiteral("\\,"), QStringLiteral(" "));
        raw.replace(QStringLiteral("\\;"), QStringLiteral(" "));
        raw.replace(QStringLiteral("\\:"), QStringLiteral(" "));
        raw.replace(QStringLiteral("\\ "), QStringLiteral(" "));
        raw.replace(QStringLiteral("\\quad"), QStringLiteral(" "));
        raw.replace(QStringLiteral("\\qquad"), QStringLiteral("  "));
        raw.replace(QStringLiteral("\\!"), QString());
        raw.replace(QStringLiteral("\\%"), QStringLiteral("%"));
        raw.replace(QStringLiteral("\\$"), QStringLiteral("$"));
        raw.replace(QStringLiteral("\\#"), QStringLiteral("#"));
        raw.replace(QStringLiteral("\\&"), QStringLiteral("&"));
        raw.replace(QStringLiteral("\\_"), QStringLiteral("_"));
        raw.replace(QStringLiteral("\\{"), QStringLiteral("{"));
        raw.replace(QStringLiteral("\\}"), QStringLiteral("}"));
        return raw;
    }

    BoxPtr makeRawTextBox(const QString& raw, const QFont& font,
                          const QColor& color)
    {
        if (raw.isEmpty())
            return std::make_shared<EmptyBox>();
        if (!raw.contains(QLatin1Char(' ')) && !raw.contains(QLatin1Char('\t'))
            && !raw.contains(QLatin1Char('\n')))
            return std::make_shared<TextBox>(raw, font, color);
        auto row = std::make_shared<RowBox>();
        const qreal space = 0.33 * fontPixels(font);
        QString word;
        auto flush = [&]() {
            if (!word.isEmpty()) {
                row->items.append(std::make_shared<TextBox>(word, font, color));
                word.clear();
            }
        };
        for (QChar c : raw) {
            if (c.isSpace()) {
                flush();
                row->items.append(std::make_shared<SpaceBox>(space));
            } else {
                word.append(c);
            }
        }
        flush();
        row->layout();
        return row;
    }

    BoxPtr parseTextGroup(const Style& style, bool bold, bool italic, int kind)
    {
        const QString raw = cleanTextRaw(readRawGroup());
        QFont font = textFontFor(bold, italic, kind);
        return makeRawTextBox(raw, font, ink(style));
    }

    BoxPtr parseBoxContent(const Style& style)
    {
        const QString raw = readRawGroup();
        if (raw.contains(QLatin1Char('\\')) || raw.contains(QLatin1Char('$'))
            || raw.contains(QLatin1Char('^')) || raw.contains(QLatin1Char('_'))
            || raw.contains(QLatin1Char('{'))) {
            return parseExpandedFormula(raw, style);
        }
        QFont font = textFontFor(false, false, 0);
        return makeRawTextBox(cleanTextRaw(raw), font, ink(style));
    }

    QString delimiterFromRaw(QString raw) const
    {
        raw = raw.trimmed();
        if (raw.isEmpty() || raw == QLatin1String("."))
            return QString();
        if (raw.startsWith(QLatin1Char('\\'))) {
            const QString name = raw.mid(1);
            if (name == QLatin1String("{") || name == QLatin1String("lbrace"))
                return QStringLiteral("{");
            if (name == QLatin1String("}") || name == QLatin1String("rbrace"))
                return QStringLiteral("}");
            if (name == QLatin1String("|"))
                return QStringLiteral("\u2016");
            const auto& table = symbolTable();
            const auto it = table.constFind(name);
            if (it != table.constEnd())
                return it->glyph;
            return QString();
        }
        if (raw.size() == 1)
            return raw;
        const auto& table = symbolTable();
        const auto it = table.constFind(raw);
        return it != table.constEnd() ? it->glyph : QString();
    }

    BoxPtr parseExpandedFormula(const QString& source, const Style& style)
    {
        Parser sub(source, style.font, ink(style), style.display);
        sub.m_userColors = m_userColors;
        sub.m_userOperators = m_userOperators;
        sub.m_macros = m_macros;
        sub.m_macroDepth = m_macroDepth + 1;
        return sub.parse();
    }

    BoxPtr parseSubstack(const Style& style)
    {
        skipSpaces();
        if (atEnd() || peek() != QLatin1Char('{'))
            return std::make_shared<EmptyBox>();
        ++m_pos;
        auto matrix = std::make_shared<MatrixBox>(QString(), QString(),
                                                  style.font, ink(style), 0);
        QVector<BoxPtr> row;
        for (;;) {
            row.append(parseSequence(style, Stop::Substack));
            skipSpaces();
            if (atEnd())
                break;
            if (peek() == QLatin1Char('}')) {
                ++m_pos;
                break;
            }
            if (peek() == QLatin1Char('&')) {
                ++m_pos;
                continue;
            }
            if (peek() == QLatin1Char('\\')) {
                const int save = m_pos;
                const QString cmd = readCommandName();
                if (cmd == QLatin1String("\\") || cmd == QLatin1String("cr")) {
                    matrix->cells.append(row);
                    row.clear();
                    continue;
                }
                if (cmd == QLatin1String("end")) {
                    readEnvName();
                    matrix->cells.append(row);
                    row.clear();
                    break;
                }
                m_pos = save;
                ++m_pos;
                continue;
            }
            break;
        }
        if (!row.isEmpty())
            matrix->cells.append(row);
        matrix->finish();
        return matrix;
    }

    BoxPtr parseGenfrac(Style style)
    {
        const QString leftRaw = readRawGroup();
        const QString rightRaw = readRawGroup();
        const QString thickRaw = readRawGroup();
        const QString styleRaw = readRawGroup();

        Style cellStyle = style;
        const int styleCode = styleRaw.trimmed().toInt();
        if (styleCode == 2) {
            cellStyle = scriptStyle(style);
            cellStyle.display = false;
        } else if (styleCode == 3) {
            cellStyle = scriptStyle(scriptStyle(style));
            cellStyle.display = false;
        } else if (styleCode == 0) {
            cellStyle.display = true;
        } else {
            cellStyle.display = false;
        }
        BoxPtr num = parseArgument(cellStyle);
        BoxPtr den = parseArgument(cellStyle);

        bool showBar = true;
        if (!thickRaw.trimmed().isEmpty()) {
            const qreal thickness = parseDimension(thickRaw, emOf(style.font));
            showBar = thickness > 0.0;
        }
        BoxPtr frac = std::make_shared<FractionBox>(num, den, style.font,
                                                    ink(style), showBar);
        const QString left = delimiterFromRaw(leftRaw);
        const QString right = delimiterFromRaw(rightRaw);
        if (!left.isEmpty() || !right.isEmpty())
            return std::make_shared<DelimiterBox>(left, right, frac,
                                                  style.font, ink(style));
        return frac;
    }

    BoxPtr parseColorCommand(const QString& name, Style& style)
    {
        if (name == QLatin1String("definecolor")) {
            const QString colorName = readRawGroup().trimmed();
            const QString model = readRawGroup();
            const QString spec = readRawGroup();
            const QColor color = resolveMathColor(model, spec, m_userColors);
            if (!colorName.isEmpty() && color.isValid())
                m_userColors.insert(colorName, color);
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("color")) {
            const QString model = readBracketGroup();
            const QString spec = readRawGroup();
            const QColor color = resolveMathColor(model, spec, m_userColors);
            if (color.isValid())
                style.color = color;
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("textcolor")) {
            const QString model = readBracketGroup();
            const QString spec = readRawGroup();
            const QColor color = resolveMathColor(model, spec, m_userColors);
            Style argStyle = style;
            if (color.isValid())
                argStyle.color = color;
            return parseArgument(argStyle);
        }
        if (name == QLatin1String("colorbox")) {
            const QString model = readBracketGroup();
            const QString spec = readRawGroup();
            const QColor background = resolveMathColor(model, spec, m_userColors);
            BoxPtr content = parseBoxContent(style);
            return std::make_shared<BackgroundBox>(content, background,
                                                   QColor(), 0.0, style.font);
        }
        if (name == QLatin1String("fcolorbox")) {
            const QString borderModel = readBracketGroup();
            const QString borderSpec = readRawGroup();
            const QColor border = resolveMathColor(borderModel, borderSpec,
                                                   m_userColors);
            const QString bgModel = readBracketGroup();
            const QString bgSpec = readRawGroup();
            const QColor background = resolveMathColor(bgModel, bgSpec,
                                                       m_userColors);
            BoxPtr content = parseBoxContent(style);
            return std::make_shared<BackgroundBox>(
                content, background, border,
                border.isValid() ? qMax<qreal>(1.0, emOf(style.font) / 12.0)
                                 : 0.0,
                style.font);
        }
        return std::make_shared<EmptyBox>();
    }

    void applyFontDeclaration(Style& style, const QString& name)
    {
        const qreal px = fontPixels(style.font);
        if (name == QLatin1String("rm")) {
            style.mathDefault = true;
            style.roman = true;
            style.italic = false;
            style.font = makeMathFont(m_baseFont, style.bold, false, true);
            style.font.setPixelSize(qRound(px));
        } else if (name == QLatin1String("bf")) {
            style.mathDefault = true;
            style.bold = true;
            style.roman = true;
            style.italic = false;
            style.font = makeMathFont(m_baseFont, true, false, false);
            style.font.setPixelSize(qRound(px));
        } else if (name == QLatin1String("it")) {
            style.italic = true;
            style.roman = false;
            style.font = makeMathFont(m_baseFont, style.bold, true, false);
            style.font.setPixelSize(qRound(px));
        } else if (name == QLatin1String("sf")) {
            style.mathDefault = false;
            style.roman = true;
            style.italic = false;
            style.font = makeMathFont(m_baseFont, style.bold, false, true);
            if (!sansFamily().isEmpty())
                style.font.setFamily(sansFamily());
            style.font.setPixelSize(qRound(px));
        } else if (name == QLatin1String("tt")) {
            style.mathDefault = false;
            style.roman = true;
            style.italic = false;
            style.font = makeMathFont(m_baseFont, style.bold, false, true);
            if (!monoFamily().isEmpty())
                style.font.setFamily(monoFamily());
            style.font.setPixelSize(qRound(px));
        } else if (name == QLatin1String("cal")) {
            style.charMap = MathCharMap::Calligraphic;
            style.roman = true;
            style.italic = false;
            style.font = makeMathFont(m_baseFont, style.bold, false, false);
            style.font.setPixelSize(qRound(px));
        } else if (name == QLatin1String("Bbb")) {
            style.charMap = MathCharMap::Blackboard;
            style.roman = true;
            style.italic = false;
            style.font = makeMathFont(m_baseFont, style.bold, false, false);
            style.font.setPixelSize(qRound(px));
        } else if (name == QLatin1String("frak")) {
            style.charMap = MathCharMap::Fraktur;
            style.roman = true;
            style.italic = false;
            style.font = makeMathFont(m_baseFont, style.bold, false, false);
            style.font.setPixelSize(qRound(px));
        } else if (name == QLatin1String("mathnormal")) {
            style.mathDefault = true;
            style.bold = false;
            style.italic = false;
            style.roman = false;
            style.charMap = MathCharMap::Normal;
            style.font = makeMathFont(m_baseFont, false, false, false);
            style.font.setPixelSize(qRound(px));
        }
    }

    QString canonicalFontCommand(QString name) const
    {
        if (name == QLatin1String("mit"))
            return QStringLiteral("mathit");
        if (name.startsWith(QLatin1String("sym"))) {
            const QString tail = name.mid(3);
            static const QHash<QString, QString> map = {
                {QStringLiteral("rm"), QStringLiteral("mathrm")},
                {QStringLiteral("up"), QStringLiteral("mathup")},
                {QStringLiteral("it"), QStringLiteral("mathit")},
                {QStringLiteral("normal"), QStringLiteral("mathnormal")},
                {QStringLiteral("bf"), QStringLiteral("mathbf")},
                {QStringLiteral("bfit"), QStringLiteral("mathbfit")},
                {QStringLiteral("bfup"), QStringLiteral("mathbfup")},
                {QStringLiteral("cal"), QStringLiteral("mathcal")},
                {QStringLiteral("scr"), QStringLiteral("mathscr")},
                {QStringLiteral("bfcal"), QStringLiteral("mathbfcal")},
                {QStringLiteral("bfscr"), QStringLiteral("mathbfscr")},
                {QStringLiteral("frak"), QStringLiteral("mathfrak")},
                {QStringLiteral("bffrak"), QStringLiteral("mathbffrak")},
                {QStringLiteral("sf"), QStringLiteral("mathsf")},
                {QStringLiteral("sfit"), QStringLiteral("mathsfit")},
                {QStringLiteral("sfup"), QStringLiteral("mathsfup")},
                {QStringLiteral("bfsf"), QStringLiteral("mathbfsf")},
                {QStringLiteral("bfsfit"), QStringLiteral("mathbfsfit")},
                {QStringLiteral("bfsfup"), QStringLiteral("mathbfsfup")},
                {QStringLiteral("tt"), QStringLiteral("mathtt")},
            };
            return map.value(tail, name);
        }
        return name;
    }

    bool isFontArgumentCommand(const QString& name) const
    {
        static const QSet<QString> set = {
            QStringLiteral("mathrm"), QStringLiteral("mathup"),
            QStringLiteral("mathbf"), QStringLiteral("mathbfit"),
            QStringLiteral("mathbfup"), QStringLiteral("mathit"),
            QStringLiteral("boldsymbol"), QStringLiteral("bm"),
            QStringLiteral("pmb"), QStringLiteral("mathbb"),
            QStringLiteral("mathcal"), QStringLiteral("mathscr"),
            QStringLiteral("mathbfcal"), QStringLiteral("mathbfscr"),
            QStringLiteral("mathfrak"), QStringLiteral("mathbffrak"),
            QStringLiteral("mathsf"), QStringLiteral("mathsfit"),
            QStringLiteral("mathsfup"), QStringLiteral("mathbfsf"),
            QStringLiteral("mathbfsfit"), QStringLiteral("mathbfsfup"),
            QStringLiteral("mathtt"), QStringLiteral("mathnormal"),
            QStringLiteral("mit"),
        };
        return set.contains(name) || name.startsWith(QLatin1String("sym"));
    }

    Style fontArgumentStyle(const Style& style, const QString& rawName) const
    {
        Style out = style;
        const qreal px = fontPixels(style.font);
        const QString name = canonicalFontCommand(rawName);
        if (name == QLatin1String("mathrm") || name == QLatin1String("mathup")) {
            out.mathDefault = false;
            out.font = makeMathFont(m_baseFont, style.bold, false, true);
            out.font.setPixelSize(qRound(px));
            out.roman = true;
            out.italic = false;
            out.charMap = MathCharMap::Normal;
        } else if (name == QLatin1String("mathbf")
                   || name == QLatin1String("mathbfup")) {
            out.mathDefault = true;
            out.font = makeMathFont(m_baseFont, true, false, false);
            out.font.setPixelSize(qRound(px));
            out.bold = true;
            out.roman = true;
            out.italic = false;
            out.charMap = MathCharMap::Normal;
        } else if (name == QLatin1String("mathbfit")) {
            out.mathDefault = true;
            out.font = makeMathFont(m_baseFont, true, true, false);
            out.font.setPixelSize(qRound(px));
            out.bold = true;
            out.roman = false;
            out.italic = true;
        } else if (name == QLatin1String("mathit")) {
            out.mathDefault = true;
            out.font = makeMathFont(m_baseFont, style.bold, true, false);
            out.font.setPixelSize(qRound(px));
            out.italic = true;
            out.roman = false;
        } else if (name == QLatin1String("boldsymbol")
                   || name == QLatin1String("bm")
                   || name == QLatin1String("pmb")) {
            out.bold = true;
        } else if (name == QLatin1String("mathbb")) {
            out.mathDefault = true;
            out.charMap = MathCharMap::Blackboard;
            out.roman = true;
            out.italic = false;
        } else if (name == QLatin1String("mathcal")
                   || name == QLatin1String("mathscr")) {
            out.mathDefault = true;
            out.charMap = MathCharMap::Calligraphic;
            out.roman = true;
            out.italic = false;
        } else if (name == QLatin1String("mathbfcal")
                   || name == QLatin1String("mathbfscr")) {
            out.mathDefault = true;
            out.charMap = MathCharMap::Calligraphic;
            out.bold = true;
            out.roman = true;
            out.italic = false;
        } else if (name == QLatin1String("mathfrak")) {
            out.mathDefault = true;
            out.charMap = MathCharMap::Fraktur;
            out.roman = true;
            out.italic = false;
        } else if (name == QLatin1String("mathbffrak")) {
            out.mathDefault = true;
            out.charMap = MathCharMap::Fraktur;
            out.bold = true;
            out.roman = true;
            out.italic = false;
        } else if (name == QLatin1String("mathsf")
                   || name == QLatin1String("mathsfit")
                   || name == QLatin1String("mathsfup")
                   || name == QLatin1String("mathbfsf")
                   || name == QLatin1String("mathbfsfit")
                   || name == QLatin1String("mathbfsfup")) {
            out.mathDefault = false;
            const bool bold = name.startsWith(QLatin1String("mathbf"));
            const bool italic = name.endsWith(QLatin1String("sfit"));
            out.font = makeMathFont(m_baseFont, bold, false, true);
            if (!sansFamily().isEmpty())
                out.font.setFamily(sansFamily());
            out.font.setPixelSize(qRound(px));
            out.bold = bold;
            out.italic = italic;
            out.roman = !italic;
        } else if (name == QLatin1String("mathtt")) {
            out.mathDefault = false;
            out.font = makeMathFont(m_baseFont, style.bold, false, true);
            if (!monoFamily().isEmpty())
                out.font.setFamily(monoFamily());
            out.font.setPixelSize(qRound(px));
            out.roman = true;
            out.italic = false;
        } else if (name == QLatin1String("mathnormal")) {
            out.mathDefault = true;
            out.font = makeMathFont(m_baseFont, false, false, false);
            out.font.setPixelSize(qRound(px));
            out.bold = false;
            out.italic = false;
            out.roman = false;
            out.charMap = MathCharMap::Normal;
        }
        return out;
    }

    BoxPtr parseCommand(Style& style, int* spacingOut, bool* bigOut)
    {
        const QString name = readCommandName();
        if (name.isEmpty())
            return std::make_shared<EmptyBox>();

        // User-defined macros and operators.
        if (m_macros.contains(name))
            return invokeMacro(name, style, spacingOut, bigOut);
        if (m_userOperators.contains(name)) {
            const QString text = m_userOperators.value(name);
            QFont font = textFontFor(false, false, 0);
            auto box = std::make_shared<TextBox>(text, font, ink(style));
            if (spacingOut)
                *spacingOut = NormalSpacing;
            return box;
        }

        if (name == QLatin1String("require")) {
            readRawGroup();
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("\\") || name == QLatin1String("cr")) {
            return std::make_shared<SpaceBox>(0.5 * emOf(style.font));
        }
        if (name == QLatin1String("newcommand")
            || name == QLatin1String("renewcommand")
            || name == QLatin1String("providecommand")) {
            defineNewCommand();
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("def") || name == QLatin1String("gdef")
            || name == QLatin1String("edef") || name == QLatin1String("xdef")) {
            definePlainDef();
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("DeclareMathOperator")) {
            if (!atEnd() && peek() == QLatin1Char('*'))
                ++m_pos;
            const QString macroRaw = readRawGroup().trimmed();
            QString macroName = macroRaw;
            if (macroName.startsWith(QLatin1Char('\\')))
                macroName.remove(0, 1);
            const QString body = readRawGroup();
            if (!macroName.isEmpty() && !body.isEmpty())
                m_userOperators.insert(macroName, body);
            return std::make_shared<EmptyBox>();
        }

        // Fractions.
        if (name == QLatin1String("frac") || name == QLatin1String("dfrac")
            || name == QLatin1String("tfrac") || name == QLatin1String("cfrac")) {
            if (name == QLatin1String("cfrac"))
                readBracketGroup();
            Style fracStyle = style;
            if (name == QLatin1String("dfrac"))
                fracStyle.display = true;
            else if (name == QLatin1String("tfrac"))
                fracStyle.display = false;
            BoxPtr num = parseArgument(fracStyle);
            BoxPtr den = parseArgument(fracStyle);
            return std::make_shared<FractionBox>(num, den, style.font,
                                                 ink(style), true);
        }
        if (name == QLatin1String("binom") || name == QLatin1String("dbinom")
            || name == QLatin1String("tbinom")) {
            BoxPtr num = parseArgument(style);
            BoxPtr den = parseArgument(style);
            BoxPtr frac = std::make_shared<FractionBox>(num, den, style.font,
                                                        ink(style), false);
            return std::make_shared<DelimiterBox>(
                QStringLiteral("("), QStringLiteral(")"), frac, style.font,
                ink(style));
        }
        if (name == QLatin1String("genfrac"))
            return parseGenfrac(style);
        if (name == QLatin1String("sqrt"))
            return parseSqrt(style);

        // Color and font declarations.
        if (name == QLatin1String("color") || name == QLatin1String("textcolor")
            || name == QLatin1String("definecolor")
            || name == QLatin1String("colorbox")
            || name == QLatin1String("fcolorbox"))
            return parseColorCommand(name, style);

        if (name == QLatin1String("rm") || name == QLatin1String("bf")
            || name == QLatin1String("it") || name == QLatin1String("sf")
            || name == QLatin1String("tt") || name == QLatin1String("cal")
            || name == QLatin1String("Bbb") || name == QLatin1String("frak")
            || name == QLatin1String("mathnormal")) {
            applyFontDeclaration(style, name);
            return std::make_shared<EmptyBox>();
        }
        if (isFontArgumentCommand(name))
            return parseArgument(fontArgumentStyle(style, name));
        if (name == QLatin1String("mit")) {
            applyFontDeclaration(style, QStringLiteral("it"));
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("oldstyle"))
            return std::make_shared<EmptyBox>();

        // Text-mode macros.
        if (name == QLatin1String("text") || name == QLatin1String("textrm")
            || name == QLatin1String("textnormal")
            || name == QLatin1String("textup")
            || name == QLatin1String("textmd")
            || name == QLatin1String("mbox")
            || name == QLatin1String("hbox")) {
            return parseTextGroup(style, false, false, 0);
        }
        if (name == QLatin1String("textbf")) {
            return parseTextGroup(style, true, false, 0);
        }
        if (name == QLatin1String("textit") || name == QLatin1String("emph")
            || name == QLatin1String("textsl")) {
            return parseTextGroup(style, false, true, 0);
        }
        if (name == QLatin1String("textsf")) {
            return parseTextGroup(style, false, false, 1);
        }
        if (name == QLatin1String("texttt")) {
            return parseTextGroup(style, false, false, 2);
        }
        if (name == QLatin1String("textsc")) {
            return parseTextGroup(style, false, false, 0);
        }

        if (name == QLatin1String("operatorname")) {
            const bool star = (!atEnd() && peek() == QLatin1Char('*'));
            if (star)
                ++m_pos;
            const QString raw = cleanTextRaw(readRawGroup());
            QFont font = textFontFor(false, false, 0);
            auto box = std::make_shared<TextBox>(raw, font, ink(style));
            box->bigOperator = star;
            auto row = std::make_shared<RowBox>();
            row->items = {box, std::make_shared<SpaceBox>(0.16 * emOf(style.font))};
            row->layout();
            row->bigOperator = star;
            if (bigOut)
                *bigOut = star;
            if (spacingOut)
                *spacingOut = NormalSpacing;
            return row;
        }
        if (name == QLatin1String("mathop") || name == QLatin1String("mathrel")
            || name == QLatin1String("mathbin") || name == QLatin1String("mathord")
            || name == QLatin1String("mathopen")
            || name == QLatin1String("mathclose")
            || name == QLatin1String("mathpunct")
            || name == QLatin1String("mathinner")) {
            BoxPtr box = parseArgument(style);
            if (name == QLatin1String("mathop") && box) {
                box->bigOperator = true;
                if (bigOut)
                    *bigOut = true;
            }
            if (spacingOut) {
                if (name == QLatin1String("mathrel"))
                    *spacingOut = RelationSpacing;
                else if (name == QLatin1String("mathbin"))
                    *spacingOut = BinarySpacing;
                else if (name == QLatin1String("mathopen"))
                    *spacingOut = OpenSpacing;
                else if (name == QLatin1String("mathclose"))
                    *spacingOut = CloseSpacing;
                else if (name == QLatin1String("mathpunct"))
                    *spacingOut = PunctuationSpacing;
                else
                    *spacingOut = NormalSpacing;
            }
            return box;
        }

        // Delimiters.
        if (name == QLatin1String("left"))
            return parseLeftRight(style);
        if (name == QLatin1String("right")) {
            const QString delim = readDelimiter();
            if (delim.isEmpty() || delim == QLatin1String("."))
                return std::make_shared<EmptyBox>();
            return makeSymbolBox(delim, style, NormalSpacing, false);
        }
        if (name == QLatin1String("middle")) {
            const QString delim = readDelimiter();
            if (delim.isEmpty() || delim == QLatin1String("."))
                return std::make_shared<EmptyBox>();
            return std::make_shared<SizedDelimiterBox>(delim, style.font,
                                                       ink(style), 1.35);
        }
        if (name == QLatin1String("big") || name == QLatin1String("bigl")
            || name == QLatin1String("bigr") || name == QLatin1String("bigm")
            || name == QLatin1String("Big") || name == QLatin1String("Bigl")
            || name == QLatin1String("Bigr") || name == QLatin1String("Bigm")
            || name == QLatin1String("bigg") || name == QLatin1String("biggl")
            || name == QLatin1String("biggr") || name == QLatin1String("biggm")
            || name == QLatin1String("Bigg") || name == QLatin1String("Biggl")
            || name == QLatin1String("Biggr") || name == QLatin1String("Biggm")) {
            const QString delim = readDelimiter();
            if (delim.isEmpty() || delim == QLatin1String("."))
                return std::make_shared<EmptyBox>();
            qreal size = 1.2;
            if (name.startsWith(QLatin1String("Bigg")))
                size = 3.0;
            else if (name.startsWith(QLatin1String("bigg")))
                size = 2.4;
            else if (name.startsWith(QLatin1String("Big")))
                size = 1.8;
            if (spacingOut) {
                if (name.endsWith(QLatin1String("l")))
                    *spacingOut = OpenSpacing;
                else if (name.endsWith(QLatin1String("r")))
                    *spacingOut = CloseSpacing;
                else if (name.endsWith(QLatin1String("m")))
                    *spacingOut = RelationSpacing;
            }
            return std::make_shared<SizedDelimiterBox>(delim, style.font,
                                                       ink(style), size);
        }

        if (name == QLatin1String("begin"))
            return parseEnvironment(style);
        if (name == QLatin1String("end")) {
            readEnvName();
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("substack"))
            return parseSubstack(style);

        // Accents and decorations.
        if (name == QLatin1String("overline") || name == QLatin1String("bar")
            || name == QLatin1String("underline") || name == QLatin1String("hat")
            || name == QLatin1String("widehat") || name == QLatin1String("tilde")
            || name == QLatin1String("widetilde") || name == QLatin1String("vec")
            || name == QLatin1String("dot") || name == QLatin1String("ddot")
            || name == QLatin1String("dddot") || name == QLatin1String("ddddot")
            || name == QLatin1String("acute") || name == QLatin1String("grave")
            || name == QLatin1String("breve") || name == QLatin1String("check")
            || name == QLatin1String("mathring")
            || name == QLatin1String("overleftarrow")
            || name == QLatin1String("overrightarrow")
            || name == QLatin1String("overleftrightarrow")
            || name == QLatin1String("underleftarrow")
            || name == QLatin1String("underrightarrow")
            || name == QLatin1String("underleftrightarrow")) {
            BoxPtr base = parseArgument(style);
            if (name == QLatin1String("underline"))
                return std::make_shared<UnderlineBox>(base, style.font,
                                                      ink(style));
            QString kind = name;
            if (name == QLatin1String("bar"))
                kind = QStringLiteral("bar");
            return std::make_shared<AccentBox>(base, kind, style.font,
                                               ink(style));
        }
        if (name == QLatin1String("overbrace") || name == QLatin1String("underbrace")
            || name == QLatin1String("overbracket")
            || name == QLatin1String("underbracket")) {
            BoxPtr base = parseArgument(style);
            const bool over = name.startsWith(QLatin1String("over"));
            auto brace = std::make_shared<BraceBox>(base, over, style.font,
                                                    ink(style));
            brace->bigOperator = true;
            if (bigOut)
                *bigOut = true;
            return brace;
        }
        if (name == QLatin1String("boxed") || name == QLatin1String("fbox")
            || name == QLatin1String("framebox")) {
            if (name == QLatin1String("framebox")) {
                readBracketGroup();
                readBracketGroup();
            }
            BoxPtr base = parseArgument(style);
            return std::make_shared<BackgroundBox>(
                base, QColor(), ink(style),
                qMax<qreal>(1.0, emOf(style.font) / 14.0), style.font);
        }
        if (name == QLatin1String("bbox")) {
            const QString opts = readBracketGroup();
            BoxPtr base = parseArgument(style);
            QColor bg;
            QColor border;
            const QStringList parts = opts.split(QLatin1Char(','));
            for (const QString& part : parts) {
                const QString trimmed = part.trimmed();
                if (trimmed.contains(QLatin1Char(':'))) {
                    const QString key = trimmed.section(QLatin1Char(':'), 0, 0).trimmed().toLower();
                    const QString value = trimmed.section(QLatin1Char(':'), 1).trimmed();
                    if (key == QLatin1String("background")
                        || key == QLatin1String("bgcolor")) {
                        bg = resolveMathColor(QString(), value, m_userColors);
                    } else if (key == QLatin1String("border")
                               || key == QLatin1String("color")) {
                        const QString colorWord = value.split(QLatin1Char(' ')).last();
                        border = resolveMathColor(QString(), colorWord, m_userColors);
                    }
                } else {
                    const QColor c = resolveMathColor(QString(), trimmed, m_userColors);
                    if (c.isValid())
                        bg = c;
                }
            }
            if (bg.isValid() || border.isValid())
                return std::make_shared<BackgroundBox>(base, bg, border,
                                                       border.isValid() ? 1.5 : 0.0,
                                                       style.font);
            return base;
        }
        if (name == QLatin1String("enclose")) {
            const QString spec = readRawGroup();
            BoxPtr base = parseArgument(style);
            if (spec.contains(QLatin1String("box")))
                return std::make_shared<BackgroundBox>(
                    base, QColor(), ink(style),
                    qMax<qreal>(1.0, emOf(style.font) / 14.0), style.font);
            if (spec.contains(QLatin1String("strike"))) {
                int mode = 0;
                if (spec.contains(QLatin1String("down")))
                    mode = 1;
                if (spec.contains(QLatin1String("updown"))
                    || spec.contains(QLatin1String("both")))
                    mode = 2;
                return std::make_shared<CancelBox>(base, mode, style.font,
                                                   ink(style));
            }
            return base;
        }
        if (name == QLatin1String("cancel") || name == QLatin1String("bcancel")
            || name == QLatin1String("xcancel")) {
            BoxPtr base = parseArgument(style);
            int mode = 0;
            if (name == QLatin1String("bcancel"))
                mode = 1;
            else if (name == QLatin1String("xcancel"))
                mode = 2;
            return std::make_shared<CancelBox>(base, mode, style.font,
                                               ink(style));
        }
        if (name == QLatin1String("cancelto")) {
            BoxPtr target = parseArgument(scriptStyle(style));
            BoxPtr base = parseArgument(style);
            auto cancelled = std::make_shared<CancelBox>(base, 0, style.font,
                                                         ink(style));
            return std::make_shared<ScriptBox>(cancelled, target, nullptr,
                                               style.font, false);
        }

        if (name == QLatin1String("overset") || name == QLatin1String("stackrel")) {
            BoxPtr above = parseArgument(style);
            BoxPtr base = parseArgument(style);
            return std::make_shared<StackBox>(base, above, nullptr, style.font);
        }
        if (name == QLatin1String("underset")) {
            BoxPtr below = parseArgument(style);
            BoxPtr base = parseArgument(style);
            return std::make_shared<StackBox>(base, nullptr, below, style.font);
        }

        if (name == QLatin1String("phantom") || name == QLatin1String("hphantom")
            || name == QLatin1String("vphantom")) {
            BoxPtr base = parseArgument(style);
            const bool w = name != QLatin1String("vphantom");
            const bool h = name != QLatin1String("hphantom");
            return std::make_shared<PhantomBox>(base, w, h, h);
        }
        if (name == QLatin1String("smash")) {
            readBracketGroup();
            BoxPtr base = parseArgument(style);
            auto box = std::make_shared<PhantomBox>(base, true, false, false,
                                                    true);
            return box;
        }
        if (name == QLatin1String("rlap") || name == QLatin1String("llap")
            || name == QLatin1String("clap") || name == QLatin1String("mathrlap")
            || name == QLatin1String("mathllap")
            || name == QLatin1String("mathclap")) {
            BoxPtr base = parseArgument(style);
            int mode = 0;
            if (name.contains(QLatin1String("llap")))
                mode = 1;
            else if (name.contains(QLatin1String("clap")))
                mode = 2;
            return std::make_shared<OverlapBox>(base, mode, style.font);
        }
        if (name == QLatin1String("raise") || name == QLatin1String("lower")
            || name == QLatin1String("raisebox") || name == QLatin1String("lowerbox")) {
            qreal amount = 0.0;
            skipSpaces();
            if (peek() == QLatin1Char('{'))
                amount = parseDimension(readRawGroup(), emOf(style.font));
            else
                amount = parseDimension(readRawDimension(), emOf(style.font));
            if (name.startsWith(QLatin1String("lower")))
                amount = -amount;
            BoxPtr base = parseArgument(style);
            return std::make_shared<ShiftBox>(base, 0.0, -amount);
        }

        if (name == QLatin1String("not")) {
            skipSpaces();
            BoxPtr next = parseAtom(style, nullptr, nullptr);
            if (auto* text = dynamic_cast<TextBox*>(next.get())) {
                static const QHash<QString, QString> negated = {
                    {QStringLiteral("="), QStringLiteral("\u2260")},
                    {QStringLiteral("<"), QStringLiteral("\u226E")},
                    {QStringLiteral(">"), QStringLiteral("\u226F")},
                    {QStringLiteral("\u2208"), QStringLiteral("\u2209")},
                    {QStringLiteral("\u2261"), QStringLiteral("\u2262")},
                    {QStringLiteral("\u2264"), QStringLiteral("\u2270")},
                    {QStringLiteral("\u2265"), QStringLiteral("\u2271")},
                    {QStringLiteral("\u223C"), QStringLiteral("\u2241")},
                    {QStringLiteral("\u2248"), QStringLiteral("\u2249")},
                    {QStringLiteral("\u2243"), QStringLiteral("\u2244")},
                    {QStringLiteral("\u2245"), QStringLiteral("\u2247")},
                    {QStringLiteral("\u2282"), QStringLiteral("\u2284")},
                    {QStringLiteral("\u2283"), QStringLiteral("\u2285")},
                    {QStringLiteral("\u2286"), QStringLiteral("\u2288")},
                    {QStringLiteral("\u2287"), QStringLiteral("\u2289")},
                    {QStringLiteral("\u2203"), QStringLiteral("\u2204")},
                    {QStringLiteral("\u2223"), QStringLiteral("\u2224")},
                    {QStringLiteral("\u2225"), QStringLiteral("\u2226")},
                    {QStringLiteral("\u227A"), QStringLiteral("\u2280")},
                    {QStringLiteral("\u227B"), QStringLiteral("\u2281")},
                    {QStringLiteral("\u220B"), QStringLiteral("\u220C")},
                };
                const auto it = negated.constFind(text->text);
                if (it != negated.constEnd())
                    return std::make_shared<TextBox>(it.value(), text->font,
                                                     text->color);
            }
            return std::make_shared<CancelBox>(next, 0, style.font, ink(style));
        }

        // Font-size declarations.
        if (name == QLatin1String("Tiny") || name == QLatin1String("tiny")
            || name == QLatin1String("scriptsize")
            || name == QLatin1String("SMALL") || name == QLatin1String("Small")
            || name == QLatin1String("footnotesize")
            || name == QLatin1String("small")
            || name == QLatin1String("normalsize")
            || name == QLatin1String("large") || name == QLatin1String("Large")
            || name == QLatin1String("LARGE") || name == QLatin1String("huge")
            || name == QLatin1String("Huge") || name == QLatin1String("HUGE")) {
            static const QHash<QString, qreal> sizes = {
                {QStringLiteral("Tiny"), 0.50}, {QStringLiteral("tiny"), 0.60},
                {QStringLiteral("scriptsize"), 0.70},
                {QStringLiteral("SMALL"), 0.70}, {QStringLiteral("Small"), 0.80},
                {QStringLiteral("footnotesize"), 0.80}, {QStringLiteral("small"), 0.90},
                {QStringLiteral("normalsize"), 1.00}, {QStringLiteral("large"), 1.20},
                {QStringLiteral("Large"), 1.44}, {QStringLiteral("LARGE"), 1.73},
                {QStringLiteral("huge"), 2.07}, {QStringLiteral("Huge"), 2.49},
                {QStringLiteral("HUGE"), 2.99},
            };
            const qreal px = qMax<qreal>(7.0, m_basePixel * sizes.value(name, 1.0));
            style.font.setPixelSize(qRound(px));
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("rule") || name == QLatin1String("Rule")) {
            if (!atEnd() && peek() == QLatin1Char('[')) {
                const QString raise = readBracketGroup();
                Q_UNUSED(raise);
            }
            qreal width = parseDimension(readRawGroup(), emOf(style.font));
            qreal height = parseDimension(readRawGroup(), emOf(style.font));
            return std::make_shared<RuleBox>(width, height, ink(style));
        }

        // Style declarations.
        if (name == QLatin1String("displaystyle")) {
            style.display = true;
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("textstyle")) {
            style.display = false;
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("scriptstyle")
            || name == QLatin1String("scriptscriptstyle")) {
            style.display = false;
            const qreal factor = name == QLatin1String("scriptstyle") ? 0.72 : 0.52;
            qreal px = qMax<qreal>(7.0, fontPixels(style.font) * factor);
            style.font.setPixelSize(qRound(px));
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("mathchoice")) {
            BoxPtr display = parseArgument(style);
            BoxPtr text = parseArgument(style);
            BoxPtr script = parseArgument(style);
            BoxPtr scriptscript = parseArgument(style);
            const qreal ratio = fontPixels(style.font) / qMax<qreal>(1.0, m_basePixel);
            if (style.display)
                return display;
            if (ratio > 0.82)
                return text;
            if (ratio > 0.58)
                return script;
            return scriptscript;
        }
        if (name == QLatin1String("limits") || name == QLatin1String("nolimits")) {
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("bmod")) {
            auto row = std::make_shared<RowBox>();
            row->items = {
                std::make_shared<SpaceBox>(0.20 * emOf(style.font)),
                std::make_shared<TextBox>(QStringLiteral("mod"),
                                          textFontFor(false, false, 0), ink(style)),
                std::make_shared<SpaceBox>(0.20 * emOf(style.font)),
            };
            row->layout();
            if (spacingOut)
                *spacingOut = BinarySpacing;
            return row;
        }
        if (name == QLatin1String("pmod") || name == QLatin1String("pod")) {
            BoxPtr arg = parseArgument(style);
            auto row = std::make_shared<RowBox>();
            row->items.append(std::make_shared<TextBox>(QStringLiteral("("),
                                                        textFontFor(false, false, 0), ink(style)));
            if (name == QLatin1String("pmod")) {
                row->items.append(std::make_shared<TextBox>(QStringLiteral("mod"),
                                                            textFontFor(false, false, 0), ink(style)));
                row->items.append(std::make_shared<SpaceBox>(0.17 * emOf(style.font)));
            }
            row->items.append(arg);
            row->items.append(std::make_shared<TextBox>(QStringLiteral(")"),
                                                        textFontFor(false, false, 0), ink(style)));
            row->layout();
            return row;
        }
        if (name == QLatin1String("mod")) {
            BoxPtr arg = parseArgument(style);
            auto row = std::make_shared<RowBox>();
            row->items = {std::make_shared<SpaceBox>(0.17 * emOf(style.font)),
                          std::make_shared<TextBox>(QStringLiteral("mod"),
                                                    textFontFor(false, false, 0), ink(style)),
                          std::make_shared<SpaceBox>(0.17 * emOf(style.font)),
                          arg};
            row->layout();
            if (spacingOut)
                *spacingOut = BinarySpacing;
            return row;
        }

        // Spacing.
        if (name == QLatin1String("nobreakspace"))
            return std::make_shared<SpaceBox>(0.30 * emOf(style.font));
        if (name == QLatin1String("Space"))
            return std::make_shared<SpaceBox>(0.50 * emOf(style.font));
        if (name == QLatin1String("hfill") || name == QLatin1String("hfil")
            || name == QLatin1String("hfilll") || name == QLatin1String("hsize"))
            return std::make_shared<SpaceBox>(0.0);
        if (name == QLatin1String("strut"))
            return std::make_shared<EmptyBox>();
        if (name == QLatin1String("quad"))
            return std::make_shared<SpaceBox>(1.0 * emOf(style.font));
        if (name == QLatin1String("qquad"))
            return std::make_shared<SpaceBox>(2.0 * emOf(style.font));
        if (name == QLatin1String("enspace"))
            return std::make_shared<SpaceBox>(0.5 * emOf(style.font));
        if (name == QLatin1String("enskip"))
            return std::make_shared<SpaceBox>(0.5 * emOf(style.font));
        if (name == QLatin1String(" ") || name == QLatin1String("space"))
            return std::make_shared<SpaceBox>(0.33 * emOf(style.font));
        if (name == QLatin1String(",") || name == QLatin1String("thinspace"))
            return std::make_shared<SpaceBox>(0.17 * emOf(style.font));
        if (name == QLatin1String(":") || name == QLatin1String("medspace")
            || name == QLatin1String(">"))
            return std::make_shared<SpaceBox>(0.22 * emOf(style.font));
        if (name == QLatin1String(";") || name == QLatin1String("thickspace"))
            return std::make_shared<SpaceBox>(0.28 * emOf(style.font));
        if (name == QLatin1String("!"))
            return std::make_shared<SpaceBox>(-0.17 * emOf(style.font));
        if (name == QLatin1String("negthinspace"))
            return std::make_shared<SpaceBox>(-0.17 * emOf(style.font));
        if (name == QLatin1String("negmedspace"))
            return std::make_shared<SpaceBox>(-0.22 * emOf(style.font));
        if (name == QLatin1String("negthickspace"))
            return std::make_shared<SpaceBox>(-0.28 * emOf(style.font));
        if (name == QLatin1String("kern") || name == QLatin1String("mkern")
            || name == QLatin1String("hskip") || name == QLatin1String("mskip")) {
            const QString raw = readRawDimension();
            return std::make_shared<SpaceBox>(parseDimension(raw, emOf(style.font)));
        }
        if (name == QLatin1String("hspace") || name == QLatin1String("mspace")) {
            if (!atEnd() && peek() == QLatin1Char('*'))
                ++m_pos;
            const QString raw = readRawGroup();
            return std::make_shared<SpaceBox>(parseDimension(raw, emOf(style.font)));
        }
        if (name == QLatin1String("allowbreak") || name == QLatin1String("nobreak")
            || name == QLatin1String("goodbreak") || name == QLatin1String("badbreak")
            || name == QLatin1String("break") || name == QLatin1String("noalign")
            || name == QLatin1String("hline") || name == QLatin1String("hdashline")
            || name == QLatin1String("toprule") || name == QLatin1String("midrule")
            || name == QLatin1String("bottomrule"))
            return std::make_shared<EmptyBox>();
        if (name == QLatin1String("newline") || name == QLatin1String("linebreak")
            || name == QLatin1String("cr"))
            return std::make_shared<SpaceBox>(0.5 * emOf(style.font));
        if (name == QLatin1String("mathstrut"))
            return std::make_shared<SpaceBox>(0.0);

        // Escaped literal characters.
        if (name == QLatin1String("%") || name == QLatin1String("$")
            || name == QLatin1String("#") || name == QLatin1String("_")
            || name == QLatin1String("&") || name == QLatin1String("{")
            || name == QLatin1String("}")) {
            QFont font = fontFor(style, style.bold, false);
            return std::make_shared<TextBox>(name, font, ink(style));
        }
        if (name == QLatin1String("|")) {
            QFont font = fontFor(style, style.bold, false);
            return std::make_shared<TextBox>(QStringLiteral("\u2016"), font,
                                             ink(style));
        }
        if (name == QLatin1String("setminus")) {
            QFont font = fontFor(style, style.bold, false);
            if (spacingOut)
                *spacingOut = BinarySpacing;
            return std::make_shared<TextBox>(QStringLiteral("\u2216"), font,
                                             ink(style));
        }

        if (name == QLatin1String("LaTeX") || name == QLatin1String("TeX")) {
            QFont font = textFontFor(false, name == QLatin1String("LaTeX"), 0);
            return std::make_shared<TextBox>(name, font, ink(style));
        }
        if (name == QLatin1String("href")) {
            readRawGroup();  // URL
            return parseArgument(style);
        }
        if (name == QLatin1String("url")) {
            const QString raw = cleanTextRaw(readRawGroup());
            return makeRawTextBox(raw, textFontFor(false, false, 2), ink(style));
        }
        if (name == QLatin1String("class") || name == QLatin1String("cssId")
            || name == QLatin1String("style") || name == QLatin1String("data")) {
            readRawGroup();
            return parseArgument(style);
        }
        if (name == QLatin1String("makebox") || name == QLatin1String("framebox")) {
            readBracketGroup();
            readBracketGroup();
            return parseArgument(style);
        }
        if (name == QLatin1String("parbox")) {
            readBracketGroup();
            readRawGroup();
            return parseArgument(style);
        }
        if (name == QLatin1String("vbox") || name == QLatin1String("vtop")
            || name == QLatin1String("vcenter")) {
            return parseArgument(style);
        }
        if (name == QLatin1String("sideset")) {
            readRawGroup();
            readRawGroup();
            return parseArgument(style);
        }
        if (name == QLatin1String("shoveleft") || name == QLatin1String("shoveright"))
            return parseArgument(style);
        if (name == QLatin1String("newcolumntype")) {
            readRawGroup();
            readRawGroup();
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("leftroot") || name == QLatin1String("uproot")) {
            readRawGroup();
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("mmlToken")) {
            readRawGroup();
            if (!atEnd() && peek() == QLatin1Char('['))
                readBracketGroup();
            return parseArgument(style);
        }
        if (name == QLatin1String("xleftarrow") || name == QLatin1String("xrightarrow")) {
            BoxPtr below;
            if (!atEnd() && peek() == QLatin1Char('['))
                below = parseExpandedFormula(readBracketGroup(), style);
            BoxPtr above = parseArgument(style);
            QFont font = fontFor(style, style.bold, false);
            BoxPtr arrow = std::make_shared<TextBox>(
                name == QLatin1String("xleftarrow") ? QStringLiteral("⟵")
                                                    : QStringLiteral("⟶"),
                font, ink(style));
            return std::make_shared<StackBox>(arrow, above, below, style.font);
        }
        if (name == QLatin1String("overunderset")) {
            BoxPtr above = parseArgument(style);
            BoxPtr below = parseArgument(style);
            BoxPtr base = parseArgument(style);
            return std::make_shared<StackBox>(base, above, below, style.font);
        }
        if (name == QLatin1String("overparen") || name == QLatin1String("underparen")) {
            BoxPtr base = parseArgument(style);
            const bool over = name.startsWith(QLatin1String("over"));
            auto brace = std::make_shared<BraceBox>(base, over, style.font,
                                                    ink(style));
            brace->bigOperator = true;
            if (bigOut)
                *bigOut = true;
            return brace;
        }

        // Unicode character macros.
        if (name == QLatin1String("unicode") || name == QLatin1String("char")) {
            QString raw = (name == QLatin1String("unicode")) ? readRawGroup()
                                                             : readRawDimension();
            raw = raw.trimmed();
            int code = 0;
            bool ok = false;
            if (raw.startsWith(QLatin1Char('x'), Qt::CaseInsensitive)) {
                code = raw.mid(1).toInt(&ok, 16);
            } else if (raw.startsWith(QLatin1Char('"'))) {
                code = raw.mid(1).toInt(&ok, 16);
            } else {
                code = raw.toInt(&ok, 16);
                if (!ok)
                    code = raw.toInt(&ok, 10);
            }
            if (ok && code > 0) {
                QString glyph;
                if (code <= 0xFFFF) {
                    glyph.append(QChar(static_cast<ushort>(code)));
                } else {
                    const uint cp = static_cast<uint>(code) - 0x10000;
                    glyph.append(QChar(static_cast<ushort>(0xD800 + (cp >> 10))));
                    glyph.append(QChar(static_cast<ushort>(0xDC00 + (cp & 0x3FF))));
                }
                QFont font = fontFor(style, style.bold, style.italic);
                return std::make_shared<TextBox>(glyph, font, ink(style));
            }
            return std::make_shared<EmptyBox>();
        }

        // Tag/label macros used inside display equations: consume and render
        // the tag text when possible rather than leaking TeX source.
        if (name == QLatin1String("tag") || name == QLatin1String("label")
            || name == QLatin1String("ref") || name == QLatin1String("eqref")) {
            if (!atEnd() && peek() == QLatin1Char('*'))
                ++m_pos;
            const QString raw = readRawGroup();
            if (name == QLatin1String("tag")) {
                QFont font = textFontFor(false, false, 0);
                return std::make_shared<TextBox>(QStringLiteral("(") + raw
                                                 + QStringLiteral(")"),
                                                 font, ink(style));
            }
            return std::make_shared<EmptyBox>();
        }
        if (name == QLatin1String("notag") || name == QLatin1String("nonumber"))
            return std::make_shared<EmptyBox>();

        // Function names such as \sin, \log, \lim.
        if (functionNames().contains(name)) {
            static const QHash<QString, QString> displayNames = {
                {QStringLiteral("liminf"), QStringLiteral("lim inf")},
                {QStringLiteral("limsup"), QStringLiteral("lim sup")},
                {QStringLiteral("injlim"), QStringLiteral("inj lim")},
                {QStringLiteral("projlim"), QStringLiteral("proj lim")},
                {QStringLiteral("varinjlim"), QStringLiteral("inj lim")},
                {QStringLiteral("varprojlim"), QStringLiteral("proj lim")},
                {QStringLiteral("varliminf"), QStringLiteral("lim inf")},
                {QStringLiteral("varlimsup"), QStringLiteral("lim sup")},
            };
            const QString shown = displayNames.value(name, name);
            QFont font = textFontFor(style.bold, false, 0);
            BoxPtr box = std::make_shared<TextBox>(shown, font, ink(style));
            if (limitFunctionNames().contains(name))
                box->bigOperator = true;
            auto row = std::make_shared<RowBox>();
            row->items = {box,
                          std::make_shared<SpaceBox>(0.16 * emOf(style.font))};
            row->layout();
            row->bigOperator = box->bigOperator;
            if (bigOut)
                *bigOut = limitFunctionNames().contains(name);
            if (spacingOut)
                *spacingOut = NormalSpacing;
            return row;
        }

        const auto& table = symbolTable();
        const auto it = table.constFind(name);
        if (it != table.constEnd()) {
            const SymbolInfo& info = it.value();
            const bool italic = !info.upright && !style.roman
                                && info.glyph.size() == 1
                                && info.glyph.at(0).unicode() < 0x2E80;
            QFont font = fontFor(style, style.bold, italic);
            if (info.bigOperator) {
                const qreal factor = style.display ? 1.42 : 1.18;
                font.setPixelSize(qRound(fontPixels(font) * factor));
                if (bigOut)
                    *bigOut = true;
            }
            if (spacingOut)
                *spacingOut = info.spacing;
            QString glyph = info.glyph;
            if (italic)
                glyph = mathItalicGlyph(glyph);
            BoxPtr box = std::make_shared<TextBox>(glyph, font, ink(style));
            box->bigOperator = info.bigOperator;
            box->sideScripts = info.bigOperator
                && (name == QLatin1String("int")
                    || name == QLatin1String("iint")
                    || name == QLatin1String("iiint")
                    || name == QLatin1String("oint"));
            return box;
        }

        // Unknown command: keep the literal command visible so the user can
        // see what the preview did not understand.
        QFont font = textFontFor(false, false, 0);
        if (spacingOut)
            *spacingOut = NormalSpacing;
        return std::make_shared<TextBox>(QStringLiteral("\\") + name, font,
                                         ink(style));
    }

    void defineNewCommand()
    {
        QString macroRaw = readRawGroup().trimmed();
        if (macroRaw.startsWith(QLatin1Char('\\')))
            macroRaw.remove(0, 1);
        if (macroRaw.isEmpty())
            return;
        MacroDef def;
        QString first = readBracketGroup();
        if (!first.isEmpty()) {
            bool ok = false;
            const int n = first.trimmed().toInt(&ok);
            if (ok) {
                def.args = n;
                const QString second = readBracketGroup();
                if (!second.isEmpty()) {
                    def.hasOptional = true;
                    def.optionalDefault = second;
                }
            } else {
                def.args = 1;
                def.hasOptional = true;
                def.optionalDefault = first;
            }
        }
        def.body = readRawGroup();
        m_macros.insert(macroRaw, def);
    }

    void definePlainDef()
    {
        skipSpaces();
        QString macroName;
        if (!atEnd() && peek() == QLatin1Char('\\')) {
            macroName = readCommandName();
        } else if (!atEnd()) {
            macroName = QString(peek());
            ++m_pos;
        }
        if (macroName.isEmpty())
            return;
        int maxArg = 0;
        while (!atEnd() && peek() != QLatin1Char('{')) {
            if (peek() == QLatin1Char('#') && m_pos + 1 < m_source.size()
                && m_source.at(m_pos + 1).isDigit()) {
                maxArg = qMax(maxArg, m_source.at(m_pos + 1).digitValue());
                m_pos += 2;
            } else {
                ++m_pos;
            }
        }
        MacroDef def;
        def.args = maxArg;
        def.body = readRawGroup();
        m_macros.insert(macroName, def);
    }

    BoxPtr invokeMacro(const QString& name, Style& style, int* spacingOut,
                       bool* bigOut)
    {
        MacroDef def = m_macros.value(name);
        if (m_macroDepth > 24) {
            if (spacingOut)
                *spacingOut = NormalSpacing;
            return std::make_shared<TextBox>(QStringLiteral("\\") + name,
                                             textFontFor(false, false, 0),
                                             ink(style));
        }
        QVector<QString> args;
        int required = def.args;
        if (def.hasOptional) {
            const QString opt = readBracketGroup();
            args.append(opt.isEmpty() ? def.optionalDefault : opt);
            required = qMax(0, required - 1);
        }
        for (int i = 0; i < required; ++i) {
            skipSpaces();
            if (atEnd())
                break;
            if (peek() == QLatin1Char('{')) {
                args.append(readRawGroup());
            } else if (peek() == QLatin1Char('\\')) {
                const int save = m_pos;
                const QString cmd = readCommandName();
                m_pos = save;
                args.append(QStringLiteral("\\") + cmd);
            } else {
                args.append(QString(peek()));
                ++m_pos;
            }
        }
        QString body = def.body;
        for (int i = args.size(); i >= 1; --i)
            body.replace(QStringLiteral("#%1").arg(i), args.at(i - 1));
        BoxPtr box = parseExpandedFormula(body, style);
        if (spacingOut)
            *spacingOut = NormalSpacing;
        if (bigOut)
            *bigOut = false;
        return box ? box : std::make_shared<EmptyBox>();
    }

    BoxPtr makeSymbolBox(const QString& glyph, const Style& style, int spacing,
                         bool big)
    {
        QFont font = makeMathFont(style.font, style.bold, false, true);
        auto box = std::make_shared<TextBox>(glyph, font, ink(style));
        box->bigOperator = big;
        Q_UNUSED(spacing);
        return box;
    }

    BoxPtr parseSqrt(const Style& style)
    {
        BoxPtr index;
        skipSpaces();
        if (!atEnd() && peek() == QLatin1Char('[')) {
            ++m_pos;
            const int start = m_pos;
            int depth = 1;
            while (m_pos < m_source.size()) {
                const QChar ch = m_source.at(m_pos);
                if (ch == QLatin1Char('\\') && m_pos + 1 < m_source.size()) {
                    m_pos += 2;
                    continue;
                }
                if (ch == QLatin1Char('['))
                    ++depth;
                else if (ch == QLatin1Char(']')) {
                    --depth;
                    if (depth == 0)
                        break;
                }
                ++m_pos;
            }
            const QString indexSource = m_source.mid(start, m_pos - start);
            if (m_pos < m_source.size() && m_source.at(m_pos) == QLatin1Char(']'))
                ++m_pos;
            Parser subParser(indexSource, scriptStyle(style).font, ink(style),
                             style.display);
            index = subParser.parse();
        }
        BoxPtr radicand = parseArgument(style);
        return std::make_shared<RadicalBox>(radicand, index, style.font, ink(style));
    }

    BoxPtr parseLeftRight(const Style& style)
    {
        const QString left = readDelimiter();
        BoxPtr content = parseSequence(style, Stop::Right);
        QString right;
        skipSpaces();
        if (!atEnd() && peek() == QLatin1Char('\\')) {
            const int save = m_pos;
            const QString name = readCommandName();
            if (name == QLatin1String("right")) {
                right = readDelimiter();
            } else {
                m_pos = save;
            }
        }
        if (left.isEmpty() && right.isEmpty())
            return content;
        return std::make_shared<DelimiterBox>(left, right, content, style.font,
                                              ink(style));
    }

    BoxPtr parseEnvironment(const Style& style)
    {
        const QString env = readEnvName();
        if (env.isEmpty())
            return std::make_shared<EmptyBox>();

        QString leftGlyph;
        QString rightGlyph;
        int alignMode = 0;
        if (env == QLatin1String("pmatrix")
            || env == QLatin1String("pmatrix*")) {
            leftGlyph = QStringLiteral("(");
            rightGlyph = QStringLiteral(")");
        } else if (env == QLatin1String("bmatrix")
                   || env == QLatin1String("bmatrix*")) {
            leftGlyph = QStringLiteral("[");
            rightGlyph = QStringLiteral("]");
        } else if (env == QLatin1String("Bmatrix")
                   || env == QLatin1String("Bmatrix*")) {
            leftGlyph = QStringLiteral("{");
            rightGlyph = QStringLiteral("}");
        } else if (env == QLatin1String("vmatrix")
                   || env == QLatin1String("vmatrix*")) {
            leftGlyph = QStringLiteral("|");
            rightGlyph = QStringLiteral("|");
        } else if (env == QLatin1String("Vmatrix")
                   || env == QLatin1String("Vmatrix*")) {
            leftGlyph = QStringLiteral("\u2016");
            rightGlyph = QStringLiteral("\u2016");
        } else if (env == QLatin1String("cases")
                   || env == QLatin1String("dcases")
                   || env == QLatin1String("dcases*")
                   || env == QLatin1String("rcases")) {
            leftGlyph = env == QLatin1String("rcases") ? QString() : QStringLiteral("{");
            rightGlyph = env == QLatin1String("rcases") ? QStringLiteral("}") : QString();
            alignMode = 1;
        } else if (env == QLatin1String("aligned") || env == QLatin1String("align")
                   || env == QLatin1String("align*")
                   || env == QLatin1String("alignat")
                   || env == QLatin1String("alignat*")
                   || env == QLatin1String("eqalign")
                   || env == QLatin1String("eqalignno")
                   || env == QLatin1String("alignedat")
                   || env == QLatin1String("flalign")
                   || env == QLatin1String("flalign*")
                   || env == QLatin1String("xalignat")
                   || env == QLatin1String("xalignat*")
                   || env == QLatin1String("xxalignat")
                   || env == QLatin1String("split")) {
            alignMode = 2;
        } else if (env == QLatin1String("gather")
                   || env == QLatin1String("gather*")
                   || env == QLatin1String("gathered")
                   || env == QLatin1String("multline")
                   || env == QLatin1String("multline*")
                   || env == QLatin1String("eqnarray")
                   || env == QLatin1String("eqnarray*")
                   || env == QLatin1String("displaylines")) {
            alignMode = 0;
        }

        // Optional [t] / [b] placement argument, then array column spec.
        if (!atEnd() && peek() == QLatin1Char('['))
            readBracketGroup();
        QString columnSpec;
        if (env == QLatin1String("array") || env == QLatin1String("darray")
            || env == QLatin1String("subarray"))
            columnSpec = readRawGroup();

        Style cellStyle = style;
        if (env == QLatin1String("smallmatrix")
            || env == QLatin1String("smallmatrix*")
            || env == QLatin1String("bsmallmatrix")
            || env == QLatin1String("Bsmallmatrix")
            || env == QLatin1String("bsmallmatrix*")
            || env == QLatin1String("Bsmallmatrix*")) {
            qreal px = qMax<qreal>(7.0, fontPixels(cellStyle.font) * 0.75);
            cellStyle.font.setPixelSize(qRound(px));
        }
        if (env == QLatin1String("subarray"))
            cellStyle.display = false;

        auto matrix = std::make_shared<MatrixBox>(leftGlyph, rightGlyph,
                                                  cellStyle.font, ink(style),
                                                  alignMode);
        if (!columnSpec.isEmpty()) {
            for (int i = 0; i < columnSpec.size(); ++i) {
                const QChar c = columnSpec.at(i);
                if (c == QLatin1Char('l') || c == QLatin1Char('p'))
                    matrix->columnAlignments.append(1);
                else if (c == QLatin1Char('r'))
                    matrix->columnAlignments.append(2);
                else if (c == QLatin1Char('c'))
                    matrix->columnAlignments.append(0);
            }
        }
        // Detect \hline markers in rows (they do not create cells).
        QVector<BoxPtr> row;
        for (;;) {
            row.append(parseSequence(cellStyle, Stop::CellOrRow));
            skipSpaces();
            if (atEnd())
                break;
            if (peek() == QLatin1Char('&')) {
                ++m_pos;
                continue;
            }
            if (peek() == QLatin1Char('\\')) {
                const int save = m_pos;
                const QString name = readCommandName();
                if (name == QLatin1String("\\") || name == QLatin1String("cr")) {
                    // Optional row spacing argument such as \\[2pt].
                    if (!atEnd() && peek() == QLatin1Char('['))
                        readBracketGroup();
                    matrix->cells.append(row);
                    row.clear();
                    continue;
                }
                if (name == QLatin1String("end")) {
                    matrix->cells.append(row);
                    row.clear();
                    readEnvName();
                    break;
                }
                if (name == QLatin1String("hline")
                    || name == QLatin1String("hdashline")
                    || name == QLatin1String("noalign")) {
                    continue;
                }
                m_pos = save;
                ++m_pos;
                continue;
            }
            if (peek() == QLatin1Char('}')) {
                ++m_pos;
                continue;
            }
            break;
        }
        if (!row.isEmpty()) {
            bool empty = true;
            for (const BoxPtr& b : row)
                if (b && (b->width > 0.0 || b->ascent > 0.0 || b->descent > 0.0))
                    empty = false;
            if (!empty || matrix->cells.isEmpty())
                matrix->cells.append(row);
        }
        matrix->finish();
        return matrix;
    }
};

// ============================================================================
// Rendering and caching
// ============================================================================

struct CacheEntry {
    RenderResult result;
};

RenderResult renderUncached(const QString& source, const QFont& baseFont,
                            const QColor& color, bool displayStyle,
                            qreal maxWidth, qreal devicePixelRatio)
{
    RenderResult result;
    const QString trimmed = source.trimmed();
    if (trimmed.isEmpty()) {
        result.error = QStringLiteral("empty formula");
        return result;
    }

    Parser parser(trimmed, baseFont, color, displayStyle);
    BoxPtr root = parser.parse();
    if (!root || (root->width <= 0.0 && root->ascent <= 0.0 && root->descent <= 0.0)) {
        result.error = QStringLiteral("empty layout");
        return result;
    }

    qreal scale = 1.0;
    if (maxWidth > 0.0 && root->width > maxWidth)
        scale = maxWidth / root->width;
    scale = qBound<qreal>(0.15, scale, 4.0);

    const qreal contentWidth = root->width * scale;
    const qreal contentAscent = root->ascent * scale;
    const qreal contentDescent = root->descent * scale;
    const qreal padX = 1.0;
    const qreal padTop = 1.0;
    const qreal logicalWidth = contentWidth + 2.0 * padX;
    const qreal logicalHeight = contentAscent + contentDescent + padTop;

    qreal dpr = devicePixelRatio > 0.0 ? devicePixelRatio : 1.0;
    dpr = qBound<qreal>(1.0, dpr, 6.0);
    const int pixelWidth = qMax(1, qCeil(logicalWidth * dpr));
    const int pixelHeight = qMax(1, qCeil(logicalHeight * dpr));

    QImage image(pixelWidth, pixelHeight, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.scale(dpr, dpr);
    painter.translate(padX, padTop);
    painter.scale(scale, scale);
    painter.translate(0.0, root->ascent);
    root->paint(painter, 0.0, 0.0);
    painter.end();

    result.image = image;
    result.logicalSize = QSizeF(logicalWidth, logicalHeight);
    result.ascent = contentAscent + padTop;
    result.descent = contentDescent;
    result.ok = true;
    return result;
}

RenderResult renderCached(const QString& source, const QFont& baseFont,
                          const QColor& color, bool displayStyle,
                          qreal maxWidth, qreal devicePixelRatio)
{
    static QCache<QString, CacheEntry> cache(96 * 1024);  // ~96 MB of small images
    const QFont effective = baseFont;
    const QString key = QStringLiteral("%1|%2|%3|%4|%5|%6|%7|%8|%9")
                            .arg(source)
                            .arg(QString::number(effective.pixelSize()))
                            .arg(effective.family())
                            .arg(QString::number(effective.weight()))
                            .arg(effective.italic() ? 1 : 0)
                            .arg(color.rgba())
                            .arg(displayStyle ? 1 : 0)
                            .arg(QString::number(maxWidth, 'f', 1))
                            .arg(QString::number(devicePixelRatio, 'f', 1));
    if (CacheEntry* hit = cache.object(key)) {
        return hit->result;
    }
    RenderResult result = renderUncached(source, effective, color,
                                         displayStyle, maxWidth,
                                         devicePixelRatio);
    if (result.ok) {
        auto* entry = new CacheEntry{result};
        const int cost = qMax<int>(1, static_cast<int>(result.image.sizeInBytes() / 1024));
        cache.insert(key, entry, cost);
    }
    return result;
}

} // namespace

RenderResult render(const QString& source, const QFont& baseFont,
                    const QColor& color, bool displayStyle, qreal maxWidth,
                    qreal devicePixelRatio)
{
    return renderCached(source, baseFont, color, displayStyle, maxWidth,
                        devicePixelRatio);
}

} // namespace LatexMath
