#include "ThoroughText.h"

#include "CjkText.h"

#include <QHash>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>

using InkWords::Span;

namespace ThoroughText {

namespace {

const QHash<QString, QString>& signs()
{
    static const QHash<QString, QString> all{
        {QStringLiteral("rightarrow"), QStringLiteral("→")}, {QStringLiteral("to"), QStringLiteral("→")},
        {QStringLiteral("leftarrow"), QStringLiteral("←")}, {QStringLiteral("leftrightarrow"), QStringLiteral("↔")},
        {QStringLiteral("uparrow"), QStringLiteral("↑")}, {QStringLiteral("downarrow"), QStringLiteral("↓")},
        {QStringLiteral("Rightarrow"), QStringLiteral("⇒")}, {QStringLiteral("Leftrightarrow"), QStringLiteral("⇔")},
        {QStringLiteral("therefore"), QStringLiteral("∴")}, {QStringLiteral("because"), QStringLiteral("∵")},
        {QStringLiteral("times"), QStringLiteral("×")}, {QStringLiteral("div"), QStringLiteral("÷")},
        {QStringLiteral("cdot"), QStringLiteral("·")}, {QStringLiteral("bullet"), QStringLiteral("•")},
        {QStringLiteral("cdots"), QStringLiteral("…")}, {QStringLiteral("dots"), QStringLiteral("…")}, {QStringLiteral("ldots"), QStringLiteral("…")},
        {QStringLiteral("pm"), QStringLiteral("±")}, {QStringLiteral("approx"), QStringLiteral("≈")}, {QStringLiteral("sim"), QStringLiteral("~")},
        {QStringLiteral("leq"), QStringLiteral("≤")}, {QStringLiteral("le"), QStringLiteral("≤")}, {QStringLiteral("geq"), QStringLiteral("≥")},
        {QStringLiteral("ge"), QStringLiteral("≥")}, {QStringLiteral("neq"), QStringLiteral("≠")}, {QStringLiteral("ne"), QStringLiteral("≠")},
        {QStringLiteral("infty"), QStringLiteral("∞")}, {QStringLiteral("sqrt"), QStringLiteral("√")}, {QStringLiteral("int"), QStringLiteral("∫")},
        {QStringLiteral("sum"), QStringLiteral("∑")}, {QStringLiteral("partial"), QStringLiteral("∂")}, {QStringLiteral("in"), QStringLiteral("∈")},
        {QStringLiteral("alpha"), QStringLiteral("α")}, {QStringLiteral("beta"), QStringLiteral("β")}, {QStringLiteral("gamma"), QStringLiteral("γ")},
        {QStringLiteral("delta"), QStringLiteral("δ")}, {QStringLiteral("epsilon"), QStringLiteral("ε")}, {QStringLiteral("theta"), QStringLiteral("θ")},
        {QStringLiteral("lambda"), QStringLiteral("λ")}, {QStringLiteral("mu"), QStringLiteral("μ")}, {QStringLiteral("pi"), QStringLiteral("π")},
        {QStringLiteral("rho"), QStringLiteral("ρ")}, {QStringLiteral("sigma"), QStringLiteral("σ")}, {QStringLiteral("tau"), QStringLiteral("τ")},
        {QStringLiteral("phi"), QStringLiteral("φ")}, {QStringLiteral("omega"), QStringLiteral("ω")}, {QStringLiteral("Delta"), QStringLiteral("Δ")},
        {QStringLiteral("Sigma"), QStringLiteral("Σ")}, {QStringLiteral("Omega"), QStringLiteral("Ω")}, {QStringLiteral("checkmark"), QStringLiteral("✓")}};
    return all;
}

bool isLetter(QChar ch)
{
    return (ch >= QLatin1Char('a') && ch <= QLatin1Char('z')) || (ch >= QLatin1Char('A') && ch <= QLatin1Char('Z'));
}

/// The name of the command that begins at @p at, where the backslash is. Of \% it is %
QString commandAt(const QString& text, qsizetype at)
{
    qsizetype end = at + 1;
    while (end < text.size() && isLetter(text[end])) {
        ++end;
    }
    return text.mid(at + 1, std::max<qsizetype>(1, end - at - 1));
}

void append(Said& to, const QString& text, float sure)
{
    to.text += text;
    to.sure.resize(to.text.size(), sure);
}

Said trimmed(const Said& said)
{
    qsizetype from = 0, to = said.text.size();
    while (from < to && said.text[from].isSpace()) {
        ++from;
    }
    while (to > from && said.text[to - 1].isSpace()) {
        --to;
    }
    return {said.text.mid(from, to - from), said.sure.mid(from, to - from)};
}

/// All braces that are opened are closed, and every \left and \begin has its end
bool isComplete(const QString& formula)
{
    int braces = 0, sides = 0, parts = 0;
    for (qsizetype i = 0; i < formula.size(); ++i) {
        if (formula[i] == QLatin1Char('\\') && i + 1 < formula.size()) {
            const QString name = commandAt(formula, i);
            i += name.size();
            sides += name == QLatin1String("left") ? 1 : name == QLatin1String("right") ? -1 : 0;
            parts += name == QLatin1String("begin") ? 1 : name == QLatin1String("end") ? -1 : 0;
        } else {
            braces += formula[i] == QLatin1Char('{') ? 1 : formula[i] == QLatin1Char('}') ? -1 : 0;
        }
        if (braces < 0 || sides < 0 || parts < 0) {
            return false;
        }
    }
    return braces == 0 && sides == 0 && parts == 0;
}

/// Without spaces that mean nothing in LaTeX
Said tight(const Said& formula)
{
    Said out;
    bool isCommand = false;  // the last thing was a command with letters
    for (qsizetype i = 0; i < formula.text.size(); ++i) {
        const QChar ch = formula.text[i];
        if (ch == QLatin1Char('\\') && i + 1 < formula.text.size()) {
            const QString name = commandAt(formula.text, i);
            append(out, QLatin1Char('\\') + name, formula.sure[i]);
            i += name.size();
            isCommand = isLetter(name.front());
            continue;
        }
        if (ch.isSpace()) {
            qsizetype next = i;
            while (next < formula.text.size() && formula.text[next].isSpace()) {
                ++next;
            }
            if (isCommand && next < formula.text.size() && isLetter(formula.text[next])) {
                append(out, QStringLiteral(" "), formula.sure[i]);
            }
            i = next - 1;
        } else {
            append(out, ch, formula.sure[i]);
        }
        isCommand = false;
    }
    return out;
}

/// A formula that is none: an arrow, a number, a percentage. Empty: it is one
Said asText(const Said& formula)
{
    Said out;
    for (qsizetype i = 0; i < formula.text.size(); ++i) {
        const QChar ch = formula.text[i];
        if (ch == QLatin1Char('\\') && i + 1 < formula.text.size()) {
            const QString name = commandAt(formula.text, i);
            const QString sign = isLetter(name.front()) ? signs().value(name) : name;
            if (sign.isEmpty() || (isLetter(name.front()) && sign.front().isLetter())) {
                return {};  // π by itself is a formula
            }
            append(out, sign, formula.sure[i]);
            i += name.size();
        } else if (ch.isDigit() || ch.isSpace() || QStringLiteral(".,:;%!?()-–/").contains(ch)) {
            append(out, ch, formula.sure[i]);
        } else {
            return {};
        }
    }
    return out;
}

/// Ordinary words that were taken for a formula, like $q_{Uiz}$考$^{ch}_{apter}$: as words. Empty: it is a formula
Said asWords(const Said& formula)
{
    static const QHash<QString, char16_t> accents{{QStringLiteral("ddot"), 0x0308}, {QStringLiteral("hat"), 0x0302}, {QStringLiteral("acute"), 0x0301},
                                                  {QStringLiteral("grave"), 0x0300}, {QStringLiteral("tilde"), 0x0303}, {QStringLiteral("check"), 0x030C}};
    static const QSet<QString> looks{QStringLiteral("mathrm"), QStringLiteral("mathbf"), QStringLiteral("mathit"), QStringLiteral("text")};
    const QString& text = formula.text;
    Said out;
    QStringList lowered;          // what is below or above
    int depth = 0, lowFrom = -1;  // of the one that is open
    int letters = 0, run = 0, longest = 0, base = 0;
    bool hasCjk = false, hasSigns = false;
    char16_t accent = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text[i];
        if (ch == QLatin1Char('\\') && i + 1 < text.size()) {
            const QString name = commandAt(text, i);
            i += name.size();
            if (accents.contains(name)) {
                accent = accents.value(name);
            } else if (!looks.contains(name)) {
                return {};
            }
        } else if (ch == QLatin1Char('{')) {
            ++depth;
        } else if (ch == QLatin1Char('}')) {
            if (--depth == lowFrom) {
                lowFrom = -1;
            }
        } else if (ch == QLatin1Char('_') || ch == QLatin1Char('^')) {
            if (lowFrom < 0) {
                lowered.append(QString());
                lowFrom = i + 1 < text.size() && text[i + 1] == QLatin1Char('{') ? depth : -1;
                if (lowFrom < 0 && i + 1 < text.size()) {
                    lowered.last() += text[i + 1];
                }
            }
        } else {
            if (ch.isLetter()) {
                ++letters;
                hasCjk = hasCjk || isCjkLikeChar(ch);
                const bool isLow = lowFrom >= 0 || (i > 0 && (text[i - 1] == QLatin1Char('_') || text[i - 1] == QLatin1Char('^')));
                base += !isLow;
                run = isLow ? 0 : run + 1;
                longest = std::max(longest, run);
            } else {
                run = 0;
                hasSigns = hasSigns || !(ch.isSpace() || ch == QLatin1Char('.') || ch == QLatin1Char(','));
            }
            if (lowFrom >= 0) {
                lowered.last() += ch;
            }
            append(out, ch, formula.sure[i]);
            if (accent != 0 && ch.isLetter()) {
                const QString one = (QString(ch) + QChar(accent)).normalized(QString::NormalizationForm_C);
                if (one.size() == 1) {
                    out.text.back() = one.front();
                }
                accent = 0;
            }
        }
    }
    const bool allAlike = std::all_of(lowered.cbegin(), lowered.cend(), [&](const QString& one) { return one == lowered.first(); });
    const bool letterBelow = std::any_of(lowered.cbegin(), lowered.cend(), [](const QString& one) { return !one.isEmpty() && one.front().isLetter(); });
    const bool isWord = hasCjk || longest >= 4
        || (!hasSigns && letterBelow && (QStringLiteral("_^").contains(text.front()) || (lowered.size() >= 2 && base >= 2 && letters >= 5 && !allAlike)));
    return isWord ? out : Said();
}

/// Goes through an answer once and takes it apart
class Cleaner
{
public:
    QVector<Said> rows;

    void run(const Said& all)
    {
        const QString& text = all.text;
        for (qsizetype i = 0; i < text.size(); ++i) {
            const QChar ch = text[i];
            const float sure = all.sure[i];
            if (ch == QLatin1Char('\n')) {
                m_parts == 0 && (m_braces.isEmpty() || m_braces.last() == Plain) ? newRow() : append(here(), QStringLiteral(" "), sure);
                continue;
            }
            if (ch == QLatin1Char('\\') && i + 1 < text.size()) {
                const QString name = commandAt(text, i);
                i += name.size();
                command(name, text, i, sure);
                continue;
            }
            if (m_inFormula) {
                if (ch == QLatin1Char('{')) {
                    m_braces.append(Kept);
                } else if (ch == QLatin1Char('}')) {
                    if (const Brace brace = m_braces.isEmpty() ? Kept : m_braces.takeLast(); brace != Kept) {
                        if (brace == Words) {
                            m_inFormula = true;  // after \text{…}
                        }
                        continue;
                    }
                } else if (ch == QLatin1Char('&') && m_parts == 0) {
                    continue;
                }
            } else if (ch == QLatin1Char('}') && !m_braces.isEmpty() && m_braces.last() == Words) {
                m_braces.removeLast();
                m_inFormula = true;
                continue;
            } else if (ch == QLatin1Char('}') && !m_braces.isEmpty() && m_braces.last() == Plain) {
                m_braces.removeLast();
                continue;
            } else if (ch == QLatin1Char('}') && !m_row.text.contains(QLatin1Char('{')) && text.indexOf(QLatin1String("\\text{"), i) > 0) {
                continue;  // the end of a \text{ that it forgot to begin
            }
            if (!m_inFormula && ch == QLatin1Char(' ') && m_row.text.endsWith(ch)) {
                continue;
            }
            append(here(), ch, sure);
        }
        newRow();
    }

private:
    enum Brace { Kept, Gone, Words, Plain };  ///< Part of the formula; of a command that was left out; of \text within a formula; and outside

    static const QSet<QString>& words()
    {
        static const QSet<QString> all{QStringLiteral("text"), QStringLiteral("textbf"), QStringLiteral("textit"), QStringLiteral("textrm"), QStringLiteral("mbox")};
        return all;
    }

    Said& here() { return m_inFormula ? m_formula : m_row; }
    bool isOutside() const { return m_parts == 0 && std::none_of(m_braces.cbegin(), m_braces.cend(), [](Brace b) { return b == Kept; }); }

    void command(const QString& name, const QString& text, qsizetype& i, float sure)
    {
        if (name == QLatin1String("(") || name == QLatin1String("[")) {
            m_inFormula = true;
            return;
        }
        if (name == QLatin1String(")") || name == QLatin1String("]")) {
            finishFormula();
            m_inFormula = false;
            m_braces.clear();
            m_parts = 0;
            return;
        }
        if (name == QLatin1String("\\") && m_parts == 0) {
            newRow();
            return;
        }
        const auto opens = [&] { return i + 1 < text.size() && text[i + 1] == QLatin1Char('{'); };
        if (name == QLatin1String("begin") || name == QLatin1String("end")) {
            const qsizetype close = opens() ? text.indexOf(QLatin1Char('}'), i) : -1;
            const QString what = close > 0 ? text.mid(i + 2, close - i - 2) : QString();
            static const QSet<QString> onlyRows{QStringLiteral("aligned"), QStringLiteral("align"), QStringLiteral("align*"), QStringLiteral("gathered"),
                                                QStringLiteral("gather"), QStringLiteral("gather*"), QStringLiteral("split"), QStringLiteral("equation"), QStringLiteral("equation*")};
            if (onlyRows.contains(what)) {
                i = close;
                m_inFormula = true;
                return;
            }
            m_parts += name == QLatin1String("begin") ? 1 : m_parts > 0 ? -1 : 0;
        } else if (!m_inFormula && opens() && words().contains(name)) {
            m_braces.append(Plain);
            ++i;
            return;
        } else if (m_inFormula && isOutside()) {
            static const QSet<QString> lines{QStringLiteral("underline"), QStringLiteral("boxed"), QStringLiteral("uline")};
            if (words().contains(name) && opens()) {
                finishFormula();
                m_inFormula = false;
                m_braces.append(Words);
                ++i;
                return;
            }
            if (lines.contains(name) && opens()) {
                m_braces.append(Gone);
                ++i;
                return;
            }
            if (name == QLatin1String("quad") || name == QLatin1String("qquad")) {
                finishFormula();
                append(m_row, QStringLiteral(" "), sure);
                return;
            }
        }
        if (!m_inFormula) {
            if (!isLetter(name.front())) {
                append(m_row, name, sure);  // \_ and the like
                return;
            }
            if (const QString sign = signs().value(name); !sign.isEmpty()) {
                append(m_row, sign, sure);
                return;
            }
        }
        append(here(), QLatin1Char('\\') + name, sure);
    }

    void finishFormula()
    {
        const Said formula = trimmed(tight(std::exchange(m_formula, {})));
        if (formula.text.isEmpty()) {
            return;
        }
        ++m_formulas;
        if (const Said text = asText(trimmed(formula)); !text.text.isEmpty()) {
            space();
            m_row.text += text.text;
            m_row.sure += text.sure;
            m_hasText = true;
        } else if (const Said words = asWords(formula); !words.text.isEmpty()) {
            m_row.text += words.text;
            m_row.sure += words.sure;
            m_hasText = true;
        } else if (!isComplete(formula.text) || formula.text.contains(QLatin1Char('$'))) {
            space();  // shown as what it is
            m_row.text += formula.text;
            m_row.sure += formula.sure;
            m_hasText = true;
        } else {
            space();
            append(m_row, QStringLiteral("$"), formula.sure.first());
            m_row.text += formula.text;
            m_row.sure += formula.sure;
            append(m_row, QStringLiteral("$"), formula.sure.last());
        }
        m_wasFormula = true;
    }

    /// Before a formula, unless Chinese or a bracket is there
    void space()
    {
        if (!m_row.text.isEmpty() && !m_row.text.back().isSpace() && m_row.text.back() == QLatin1Char('$')) {
            append(m_row, QStringLiteral(" "), 1);
        }
    }

    void newRow()
    {
        const bool inFormula = m_inFormula;
        finishFormula();
        Said row = trimmed(std::exchange(m_row, {}));
        // Two formulas or a word that follow each other without a space would run together
        Said out;
        bool open = false;
        for (qsizetype i = 0; i < row.text.size(); ++i) {
            const QChar ch = row.text[i];
            const bool isSign = ch == QLatin1Char('$');
            if (isSign && !open && !out.text.isEmpty() && (out.text.back().isLetterOrNumber() && !isCjkLikeChar(out.text.back()))) {
                append(out, QStringLiteral(" "), row.sure[i]);
            }
            append(out, ch, row.sure[i]);
            if (isSign) {
                if (open && i + 1 < row.text.size() && row.text[i + 1].isLetterOrNumber() && !isCjkLikeChar(row.text[i + 1])) {
                    append(out, QStringLiteral(" "), row.sure[i]);
                }
                open = !open;
            }
        }
        if (m_formulas == 1 && !m_hasText && out.text.size() > 2 && out.text.startsWith(QLatin1Char('$')) && out.text.indexOf(QLatin1Char('$'), 1) == out.text.size() - 1) {
            out.text = QLatin1Char('$') + out.text + QLatin1Char('$');  // a line of its own
            out.sure.prepend(out.sure.first());
            out.sure.append(out.sure.last());
        }
        if (!plain(out.text).isEmpty()) {
            rows.append(out);
        }
        m_formulas = 0;
        m_hasText = false;
        m_inFormula = inFormula;
    }

    Said m_row, m_formula;
    bool m_inFormula = false, m_hasText = false, m_wasFormula = false;
    int m_formulas = 0;
    int m_parts = 0;  ///< How deep in a matrix or the like
    QVector<Brace> m_braces;
};

/// The characters that are compared, with what they belong to
struct Character {
    QChar ch;
    int word;
    double from = 0, to = 0;
};

QString plainOf(QChar ch)
{
    static const QHash<QChar, QChar> same{
        {QChar(0x201E), QLatin1Char('"')}, {QChar(0x201C), QLatin1Char('"')}, {QChar(0x201D), QLatin1Char('"')}, {QChar(0x2018), QLatin1Char('\'')},
        {QChar(0x2019), QLatin1Char('\'')}, {QChar(0x2013), QLatin1Char('-')}, {QChar(0x2014), QLatin1Char('-')}, {QChar(0x3002), QLatin1Char('.')},
        {QChar(0x3001), QLatin1Char(',')}};
    if (ch.isSpace()) {
        return {};
    }
    if (const auto it = same.constFind(ch); it != same.cend()) {
        return *it;
    }
    if (ch.unicode() < 0x80) {
        return ch.toLower();
    }
    return ch.isSurrogate() ? QString(ch) : QString(ch).normalized(QString::NormalizationForm_KC).toCaseFolded();
}

int distance(const QString& a, const QString& b)
{
    QVector<int> row(b.size() + 1);
    for (int j = 0; j <= b.size(); ++j) {
        row[j] = j;
    }
    for (int i = 1; i <= a.size(); ++i) {
        int before = row[0];
        row[0] = i;
        for (int j = 1; j <= b.size(); ++j) {
            const int up = row[j];
            row[j] = std::min({up + 1, row[j - 1] + 1, before + (a[i - 1] != b[j - 1])});
            before = up;
        }
    }
    return row.last();
}

} // namespace

double Said::log() const
{
    if (sure.isEmpty()) {
        return -99;
    }
    double sum = 0;
    for (const float one : sure) {
        sum += std::log(std::max(1e-6, double(one)));
    }
    return sum / double(sure.size());
}

QVector<Said> rows(const QVector<Piece>& pieces)
{
    QByteArray bytes;
    QVector<float> sure;
    for (const Piece& piece : pieces) {
        bytes += piece.text;
        sure.resize(bytes.size(), piece.sure);
    }
    Said all;
    for (qsizetype i = 0; i < bytes.size();) {
        const uchar first = uchar(bytes[i]);
        const qsizetype length = std::min<qsizetype>(first < 0xC0 ? 1 : first < 0xE0 ? 2 : first < 0xF0 ? 3 : 4, bytes.size() - i);
        append(all, QString::fromUtf8(bytes.constData() + i, length), sure[i]);
        i += length;
    }
    Cleaner cleaner;
    cleaner.run(all);
    return cleaner.rows;
}

static QString without(const QString& text, bool isFolded)
{
    const auto plainOf = [isFolded](QChar ch) { return isFolded ? ThoroughText::plainOf(ch) : ch.isSpace() ? QString() : QString(ch); };
    QString out;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text[i];
        if (ch == QLatin1Char('\\') && i + 1 < text.size()) {
            const QString name = commandAt(text, i);
            i += name.size();
            if (!isLetter(name.front())) {
                out += plainOf(name.front());
            } else if (const QString sign = signs().value(name); !sign.isEmpty()) {
                out += isFolded ? sign.toLower() : sign;
            } else if (name == QLatin1String("sin") || name == QLatin1String("cos") || name == QLatin1String("tan") || name == QLatin1String("lim")
                       || name == QLatin1String("log") || name == QLatin1String("ln") || name == QLatin1String("max") || name == QLatin1String("min")) {
                out += name;
            } else if (name == QLatin1String("begin") || name == QLatin1String("end")) {
                const qsizetype close = text.indexOf(QLatin1Char('}'), i);
                i = close > i ? close : i;
            }
            continue;
        }
        if (!QStringLiteral("{}^_$&").contains(ch)) {
            out += plainOf(ch);
        }
    }
    return out;
}

QString plain(const QString& text) { return without(text, true); }
QString seen(const QString& formula) { return without(formula, false); }

double apart(const QString& a, const QString& b)
{
    const QString x = plain(a), y = plain(b);
    const qsizetype most = std::max(x.size(), y.size());
    return most == 0 ? 0 : double(distance(x, y)) / double(most);
}

QVector<int> match(const QVector<Said>& rows, const QStringList& lines)
{
    const int count = int(lines.size()), many = int(rows.size());
    QVector<int> found(count, -1);
    QVector<double> best((count + 1) * (many + 1), 0.0);
    QVector<char> way((count + 1) * (many + 1), 0);
    const auto at = [many](int line, int row) { return line * (many + 1) + row; };
    for (int line = 1; line <= count; ++line) {
        for (int row = 1; row <= many; ++row) {
            const double together = best[at(line - 1, row - 1)] + 1.05 - apart(rows[row - 1].text, lines[line - 1]);
            double most = best[at(line - 1, row)];
            char step = 1;  // the line has none
            if (best[at(line, row - 1)] > most) {
                most = best[at(line, row - 1)];
                step = 2;   // the row belongs to none
            }
            if (together >= most) {
                most = together;
                step = 3;
            }
            best[at(line, row)] = most;
            way[at(line, row)] = step;
        }
    }
    for (int line = count, row = many; line > 0 && row > 0;) {
        const char step = way[at(line, row)];
        if (step == 3) {
            found[--line] = --row;
        } else if (step == 2) {
            --row;
        } else {
            --line;
        }
    }
    return found;
}

QVector<Said> divide(const QVector<Said>& rows, const QStringList& lines)
{
    const QVector<int> rowOf = match(rows, lines);
    QVector<Said> said(lines.size());
    QVector<QString> plainLines;
    for (const QString& line : lines) {
        plainLines.append(plain(line));
    }
    int next = 0;  // the first line that may still get something
    for (int line = 0; line < lines.size(); ++line) {
        if (rowOf[line] < 0) {
            continue;
        }
        const Said& row = rows[rowOf[line]];
        int last = line;
        while (last + 1 < lines.size() && rowOf[last + 1] < 0) {
            ++last;
        }
        const int count = last - next + 1;
        if (count == 1) {
            said[line] = row;
            next = line + 1;
            continue;
        }
        // Its words, one line after the other, so that the least is different
        const QStringList words = split(row.text);
        const int many = int(words.size());
        QVector<qsizetype> begins;
        QVector<QString> plainWords;
        qsizetype in = 0;
        for (const QString& word : words) {
            const QString bare = word.trimmed();
            const qsizetype found = std::max(in, row.text.indexOf(bare, in));
            begins.append(found);
            in = found + bare.size();
            plainWords.append(plain(word));
        }
        begins.append(row.text.size());
        constexpr int kNever = 1 << 28;
        QVector<int> best((count + 1) * (many + 1), kNever), from((count + 1) * (many + 1), 0);
        const auto at = [many](int l, int w) { return l * (many + 1) + w; };
        best[at(0, 0)] = 0;
        for (int l = 1; l <= count; ++l) {
            const QString& wanted = plainLines[next + l - 1];
            for (int begin = 0; begin <= many; ++begin) {
                const int before = best[at(l - 1, begin)];
                if (before >= kNever) {
                    continue;
                }
                // As in distance(), a word more each time
                QVector<int> cost(wanted.size() + 1);
                for (int j = 0; j <= wanted.size(); ++j) {
                    cost[j] = j;
                }
                for (int end = begin;; ++end) {
                    // Nothing is better than something that only has a few of its letters
                    const int now = before + (end == begin ? 6 * int(wanted.size()) : 10 * cost.last());
                    if (now < best[at(l, end)]) {
                        best[at(l, end)] = now;
                        from[at(l, end)] = begin;
                    }
                    if (end == many) {
                        break;
                    }
                    for (const QChar ch : std::as_const(plainWords[end])) {
                        int corner = cost[0]++;
                        for (int j = 1; j <= wanted.size(); ++j) {
                            const int up = cost[j];
                            cost[j] = std::min({up + 1, cost[j - 1] + 1, corner + (ch != wanted[j - 1])});
                            corner = up;
                        }
                    }
                }
            }
        }
        int end = many, lastUsed = line;
        for (int l = count; l > 0; --l) {
            const int begin = from[at(l, end)];
            if (begin < end) {
                const qsizetype a = begins[begin], b = begins[end];
                said[next + l - 1] = trimmed({row.text.mid(a, b - a), row.sure.mid(a, b - a)});
                lastUsed = std::max(lastUsed, next + l - 1);
            }
            end = begin;
        }
        next = lastUsed + 1;
    }
    return said;
}

bool isInvented(const QString& text)
{
    int letters = 0, foreign = 0, others = 0;
    for (const QChar ch : text) {
        if (ch.script() == QChar::Script_Tibetan || ch.script() == QChar::Script_Mongolian) {
            return true;  // what it says about scribbles
        }
        if (ch.isLetter()) {
            ++letters;
        }
        if (!ch.isLetterOrNumber() && !ch.isMark()) {
            continue;
        }
        switch (ch.script()) {
        case QChar::Script_Latin: case QChar::Script_Greek: case QChar::Script_Cyrillic: case QChar::Script_Han: case QChar::Script_Hiragana:
        case QChar::Script_Katakana: case QChar::Script_Hangul: case QChar::Script_Common: case QChar::Script_Inherited: case QChar::Script_Bopomofo:
        case QChar::Script_Unknown:
            break;
        default:
            ch.isLetter() ? ++foreign : ++others;
        }
    }
    if (foreign + others > 0 && (foreign < 3 || foreign < 0.8 * letters)) {
        return true;  // somebody who writes Arabic writes more than a word of it
    }
    if (foreign > 0 && !text.trimmed().contains(QLatin1Char(' '))) {
        return true;  // a word of Arabic is also what it says about scribbles
    }
    const QString all = plain(text);
    for (int length = 1; length <= 8; ++length) {
        int same = 0;
        for (qsizetype i = length; i < all.size(); ++i) {
            same = all[i] == all[i - length] ? same + 1 : 0;
            if (same + length >= std::max(6, 4 * length)) {
                const QString part = all.mid(i - length + 1, length);
                if (std::any_of(part.cbegin(), part.cend(), [](QChar ch) { return ch.isLetter(); })) {
                    return true;
                }
            }
        }
    }
    return false;
}

// The numbers were found with docs/private/ocr_plan/large/rule.py, on real notes
bool isDoubtful(const Said& said, const QString& small)
{
    return said.log() < -0.6 || apart(said.text, small) > 0.5 || isWorse(said, small);
}

// With docs/private/ocr_plan/large/words.py, on 2282 lines of other people
bool isWorse(const Said& said, const QString& small)
{
    const qsizetype size = plain(said.text).size(), before = plain(small).size();
    if (size == 0 || isInvented(said.text) || size > 3 * before + 30 || (said.log() < -0.6 && apart(said.text, small) > 0.7)) {
        return true;
    }
    const bool hasFormula = said.text.contains(QLatin1Char('$'));
    if (!hasFormula && before >= 6 && 2 * size < before) {
        return true;  // it gave up
    }
    // It knows a real formula well (-0.2 and better). Scribbles are formulas to it, too
    return said.text.startsWith(QLatin1String("$$")) && said.log() < -0.25;
}

bool isFormula(const QString& word)
{
    return word.size() > 2 && word.startsWith(QLatin1Char('$')) && word.indexOf(QLatin1Char('$'), 1) > 0;
}

QStringList split(const QString& text)
{
    QStringList words;
    qsizetype from = 0;
    const auto addText = [&](const QString& part) { words += InkWords::split(part); };
    while (from < text.size()) {
        const qsizetype begin = text.indexOf(QLatin1Char('$'), from);
        const bool isOwn = begin >= 0 && begin + 1 < text.size() && text[begin + 1] == QLatin1Char('$');
        const QString sign = isOwn ? QStringLiteral("$$") : QStringLiteral("$");
        const qsizetype end = begin < 0 ? -1 : text.indexOf(sign, begin + sign.size());
        if (end < 0) {
            addText(text.mid(from));
            break;
        }
        addText(text.mid(from, begin - from));
        qsizetype after = end + sign.size();
        QString word = text.mid(begin, after - begin);
        // A comma or a full stop belongs to it, as with any other word
        while (after < text.size() && QStringLiteral(".,;:!?)").contains(text[after])) {
            word += text[after++];
        }
        // So does a bracket before it
        if (!words.isEmpty() && begin > from && !text[begin - 1].isSpace() && QStringLiteral("([").contains(text[begin - 1]) && words.last().endsWith(text[begin - 1])) {
            QString& last = words.last();
            word.prepend(last.back());
            last.chop(1);
            if (last.isEmpty()) {
                words.removeLast();
            }
        }
        words.append(word);
        from = after;
    }
    return words;
}

/// For each character of @p mine the one of @p theirs that it stands for, or -1
static QVector<int> partners(const QVector<Character>& mine, const QVector<Character>& theirs)
{
    const int a = int(mine.size()), b = int(theirs.size());
    QVector<int> partner(a, -1);
    if (a > 0 && b > 0 && double(a) * b < 4e6) {
        QVector<int> cost((a + 1) * (b + 1));
        const auto at = [b](int i, int j) { return i * (b + 1) + j; };
        for (int i = 0; i <= a; ++i) {
            for (int j = 0; j <= b; ++j) {
                cost[at(i, j)] = i == 0 ? 2 * j : j == 0 ? 2 * i
                    : std::min({cost[at(i - 1, j)] + 2, cost[at(i, j - 1)] + 2, cost[at(i - 1, j - 1)] + (mine[i - 1].ch == theirs[j - 1].ch ? 0 : 3)});
            }
        }
        for (int i = a, j = b; i > 0 && j > 0;) {
            const int now = cost[at(i, j)];
            if (now == cost[at(i - 1, j - 1)] + (mine[i - 1].ch == theirs[j - 1].ch ? 0 : 3)) {
                partner[--i] = --j;
            } else if (now == cost[at(i - 1, j)] + 2) {
                --i;
            } else {
                --j;
            }
        }
    }
    return partner;
}

/// @p said, with the words of the small engine where that was surer of them
static Said withSurer(const Said& said, const QVector<InkWord>& small)
{
    const QStringList tokens = split(said.text);
    if (tokens.isEmpty() || small.isEmpty() || said.sure.size() != said.text.size()) {
        return said;
    }
    struct Token {
        qsizetype from = 0, to = 0;
        QString plain;
        float least = 1;
        double log = 0;
    };
    QVector<Token> all;
    QVector<Character> mine, theirs;
    qsizetype in = 0;
    for (int i = 0; i < tokens.size(); ++i) {
        Token token;
        const QString bare = tokens[i].trimmed();
        token.from = said.text.indexOf(bare, in);
        if (token.from < 0) {
            return said;
        }
        in = token.to = token.from + bare.size();
        token.plain = plain(bare);
        const Said part{bare, said.sure.mid(token.from, bare.size())};
        token.log = part.log();
        token.least = part.sure.isEmpty() ? 0.f : *std::min_element(part.sure.cbegin(), part.sure.cend());
        for (const QChar ch : std::as_const(token.plain)) {
            mine.append({ch, i});
        }
        all.append(token);
    }
    for (int i = 0; i < small.size(); ++i) {
        const QString characters = plain(small[i].text);
        for (const QChar ch : characters) {
            theirs.append({ch, i});
        }
    }
    // From which to which of their words each of mine goes. Those that share one belong together
    QVector<std::pair<int, int>> words(all.size(), {int(small.size()), -1});
    const QVector<int> partner = partners(mine, theirs);
    for (int i = 0; i < mine.size(); ++i) {
        if (partner[i] >= 0) {
            auto& [first, last] = words[mine[i].word];
            first = std::min(first, theirs[partner[i]].word);
            last = std::max(last, theirs[partner[i]].word);
        }
    }

    Said out;
    qsizetype done = 0;  // said.text
    for (int begin = 0; begin < all.size();) {
        auto [first, last] = words[begin];
        int end = begin + 1;
        while (end < all.size() && last >= 0 && words[end].second >= 0 && words[end].first <= last) {
            last = std::max(last, words[end++].second);
        }
        const int from = begin;
        begin = end;
        if (last < 0) {
            continue;  // only I have seen it
        }
        QString mineSays, theirsSays;
        float least = 1, sure = 1;
        bool hasFormula = false, hasCommand = false, isUnsure = false;
        for (int i = from; i < end; ++i) {
            const QStringView word = QStringView(said.text).mid(all[i].from, all[i].to - all[i].from);
            mineSays += all[i].plain;
            least = std::min(least, all[i].least);
            if (word.contains(QLatin1Char('$'))) {
                hasFormula = true;
                hasCommand |= word.contains(QLatin1Char('\\'));
                isUnsure |= all[i].log < -0.35;
            }
        }
        int letters = 0;
        bool isWord = true;  // and nothing that is calculated
        for (int i = first; i <= last; ++i) {
            if (InkText::isApart(theirsSays, small[i].text)) {
                theirsSays += QLatin1Char(' ');
            }
            theirsSays += small[i].text;
            sure = std::min(sure, float(small[i].sure));
            for (const QChar ch : small[i].text) {
                letters += ch.isLetter() && ch.script() == QChar::Script_Latin;
                isWord &= ch.isLetterOrNumber() || ch.isSpace() || QStringLiteral(".,;:!?'\"()").contains(ch);
            }
        }
        // "rank" is no formula, and neither is CO2
        const bool isTheirs = hasFormula ? isUnsure || (!hasCommand && isWord && letters >= 2 && sure >= 0.7f)
                                         : ((sure >= 0.9f && least < 0.95f) || (sure >= 0.5f && least < 0.7f)) && mineSays != plain(theirsSays);
        if (!isTheirs) {
            continue;
        }
        out.text += QStringView(said.text).mid(done, all[from].from - done);
        out.sure += said.sure.mid(done, all[from].from - done);
        append(out, theirsSays.trimmed(), sure);
        done = all[end - 1].to;
    }
    out.text += QStringView(said.text).mid(done);
    out.sure += said.sure.mid(done);
    return out;
}

QVector<InkWord> lay(const Said& model, const QVector<InkWord>& small, const QVector<Span>& strokes, const Span& whole)
{
    const Said said = withSurer(model, small);
    const QStringList tokens = split(said.text);
    if (tokens.isEmpty()) {
        return small;
    }

    // ----- The characters of both -----
    QVector<Character> mine, theirs;
    for (int i = 0; i < tokens.size(); ++i) {
        const QString characters = plain(tokens[i]);
        for (const QChar ch : characters) {
            mine.append({ch, i});
        }
    }
    for (int i = 0; i < small.size(); ++i) {
        const InkWord& word = small[i];
        const qsizetype size = word.text.size();
        for (qsizetype c = 0; c < size; ++c) {
            const bool known = word.cuts.size() == size + 1;
            const double step = (word.to - word.from) / double(size);
            const double from = known ? word.cuts[c] : word.from + step * double(c), to = known ? word.cuts[c + 1] : word.from + step * double(c + 1);
            const QString characters = plainOf(word.text[c]);
            for (const QChar ch : characters) {
                theirs.append({ch, i, from, to});
            }
        }
    }

    // ----- Which of mine is which of theirs -----
    const int a = int(mine.size());
    const QVector<int> partner = partners(mine, theirs);

    // ----- Where my words are: at the places of those characters, and what is between shares the rest -----
    for (int i = 0; i < a; ++i) {
        if (partner[i] >= 0) {
            mine[i].from = theirs[partner[i]].from;
            mine[i].to = theirs[partner[i]].to;
        }
    }
    for (int i = 0; i < a;) {
        if (partner[i] >= 0) {
            ++i;
            continue;
        }
        int end = i;
        while (end < a && partner[end] < 0) {
            ++end;
        }
        // Not over words that only the small engine has seen: those stay below
        double from = i > 0 ? mine[i - 1].to : whole.first;
        double to = end < a ? mine[end].from : whole.second;
        to = std::max(from, to);
        const double step = (to - from) / (end - i);
        for (int k = i; k < end; ++k) {
            mine[k].from = from + step * (k - i);
            mine[k].to = mine[k].from + step;
        }
        i = end;
    }

    QVector<InkWord> words;
    QVector<Span> places;
    double least = whole.first;
    qsizetype in = 0;  // said.text
    for (int i = 0, c = 0; i < tokens.size(); ++i) {
        Span place(std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest());
        QVector<Span> characters;
        for (; c < a && mine[c].word == i; ++c) {
            place = {std::min(place.first, mine[c].from), std::max(place.second, mine[c].to)};
            characters.append({mine[c].from, mine[c].to});
        }
        if (place.first > place.second) {
            place = {least, least};
        }
        place.first = std::clamp(place.first, least, whole.second);
        place.second = std::clamp(place.second, place.first, whole.second);
        least = place.first;
        InkWord word;
        word.text = tokens[i];
        // How sure: the least of its characters says more than the mean
        const QString bare = tokens[i].trimmed();
        if (const qsizetype found = said.text.indexOf(bare, in); found >= 0 && said.sure.size() == said.text.size()) {
            float sure = 1;
            for (qsizetype k = found; k < found + bare.size(); ++k) {
                sure = std::min(sure, said.sure[k]);
            }
            word.sure = std::round(double(sure) * 1000) / 1000;  // as it is saved
            in = found + bare.size();
        }
        words.append(word);
        places.append(place);
    }

    // ----- What only the small engine has seen: whole words, where I have nothing -----
    QVector<int> used(small.size(), 0), all(small.size(), 0);
    for (const Character& character : std::as_const(theirs)) {
        ++all[character.word];
    }
    for (const int other : std::as_const(partner)) {
        if (other >= 0) {
            ++used[theirs[other].word];
        }
    }
    for (int i = 0; i < small.size(); ++i) {
        const double width = small[i].to - small[i].from;
        if (used[i] > 0 || all[i] == 0 || small[i].sure < 0.5 || width <= 0) {
            continue;
        }
        double covered = 0;
        for (const Span& place : std::as_const(places)) {
            covered += std::max(0.0, std::min(place.second, small[i].to) - std::max(place.first, small[i].from));
        }
        if (covered > 0.4 * width) {
            continue;  // I have read it as something else
        }
        qsizetype before = 0;
        while (before < places.size() && places[before].first < small[i].from) {
            ++before;
        }
        words.insert(before, small[i]);
        places.insert(before, {small[i].from, small[i].to});
    }

    places = InkWords::fitted(places, strokes, InkWords::assign(strokes, places));
    double from = whole.first;
    for (qsizetype i = 0; i < words.size(); ++i) {
        InkWord& word = words[i];
        const Span old(word.from, word.to);
        word.from = std::clamp(places[i].first, from, whole.second);  // in the order it is read
        word.to = std::clamp(places[i].second, word.from, whole.second);
        from = word.from;
        if (!word.cuts.isEmpty() && old.second > old.first) {
            for (double& cut : word.cuts) {
                cut = word.from + (cut - old.first) * (word.to - word.from) / (old.second - old.first);
            }
        } else {
            word.cuts.clear();
        }
    }
    return words;
}

} // namespace ThoroughText
