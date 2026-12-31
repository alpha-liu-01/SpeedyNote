// ============================================================================
// Talk - Implementation
// ============================================================================

#include "Talk.h"

#include <QCoreApplication>

#include <algorithm>
#include <utility>

namespace {
constexpr int kToldMs = 5000;
constexpr int kUndoMs = 8000;  // time to read it, to decide, and to get there
}

Talk::Talk(QObject* parent)
    : QObject(parent)
{
    m_forget.setSingleShot(true);
    connect(&m_forget, &QTimer::timeout, this, &Talk::forget);
}

// ===== Sheets =====

int Talk::push(const QVariantMap& values, Answered answered, Check check)
{
    // Tapped twice
    if (const QString name = QStringLiteral("name");
        !m_sheets.empty() && !answered && !m_sheets.back().answered && m_sheets.back().values.value(name) == values.value(name)) {
        close();
    }
    const int number = ++m_number;
    m_sheets.push_back({number, values, std::move(answered), std::move(check)});
    emit sheetOpened(number, values);
    emit sheetChanged();
    return number;
}

void Talk::open(const QString& name, const QVariantMap& values)
{
    Q_ASSERT(!values.contains(QStringLiteral("name")));  // that is the sheet's
    QVariantMap all = values;
    all.insert(QStringLiteral("name"), name);
    push(all, nullptr);
}

void Talk::close() { answer(-1); }

void Talk::answer(int button, const QString& text)
{
    if (m_sheets.empty()) {
        return;
    }
    if (m_sheets.back().values.value(QStringLiteral("stays")).toBool()) {
        return;
    }
    const Sheet sheet = std::move(m_sheets.back());
    m_sheets.pop_back();
    emit sheetClosed(sheet.number);
    emit sheetChanged();
    if (sheet.answered) {
        sheet.answered(button, text);
    }
}

void Talk::ask(const QString& title, const QString& text, const QStringList& buttons,
               std::function<void(int)> answered, int danger)
{
    push({{QStringLiteral("name"), QStringLiteral("question")},
          {QStringLiteral("title"), title},
          {QStringLiteral("text"), text},
          {QStringLiteral("buttons"), buttons},
          {QStringLiteral("danger"), danger}},
         [answered = std::move(answered)](int button, const QString&) {
             if (answered) {
                 answered(button);
             }
         });
}

void Talk::tell(const QString& title, const QString& text)
{
    ask(title, text, {QCoreApplication::translate("QPlatformTheme", "OK")}, nullptr);
}

void Talk::askForText(const QString& title, const QString& text, const QString& value, Answered answered, Check check,
                      bool needed)
{
    push({{QStringLiteral("name"), QStringLiteral("text")},
          {QStringLiteral("title"), title},
          {QStringLiteral("text"), text},
          {QStringLiteral("value"), value},
          {QStringLiteral("needed"), needed || !value.isEmpty()}},
         std::move(answered), std::move(check));
}

QString Talk::wrongWith(const QString& text) const
{
    return !m_sheets.empty() && m_sheets.back().check ? m_sheets.back().check(text) : QString();
}

// ===== Messages =====

void Talk::say(const QString& text, std::function<void()> undo, std::function<void()> tooLate)
{
    const auto before = std::exchange(m_tooLate, std::move(tooLate));
    m_told = text;
    m_action.clear();
    m_undo = std::move(undo);
    m_forget.start(m_undo ? kUndoMs : kToldMs);
    emit toldChanged();
    if (before) {
        before();
    }
}

void Talk::offer(const QString& text, const QString& action, std::function<void()> run)
{
    say(text, std::move(run));
    m_action = action;
    emit toldChanged();
}

QString Talk::action() const { return m_action.isEmpty() ? tr("Undo") : m_action; }

void Talk::undo()
{
    const auto back = std::exchange(m_undo, nullptr);
    m_tooLate = nullptr;
    forget();
    if (back) {
        back();
    }
}

void Talk::forget()
{
    const auto tooLate = std::exchange(m_tooLate, nullptr);
    m_forget.stop();
    m_undo = nullptr;
    if (!m_told.isEmpty()) {
        m_told.clear();
        emit toldChanged();
    }
    if (tooLate) {
        tooLate();
    }
}

void Talk::hold(bool on)
{
    if (!m_told.isEmpty()) {
        on ? m_forget.stop() : m_forget.start(kToldMs);
    }
}

// ===== Long work =====

std::vector<Talk::Work>::iterator Talk::find(int work)
{
    return std::find_if(m_works.begin(), m_works.end(), [work](const Work& w) { return w.number == work; });
}

std::vector<Talk::Work>::const_iterator Talk::shownWork() const
{
    const auto inSheet = std::find_if(m_works.cbegin(), m_works.cend(), [](const Work& w) { return w.sheet != 0; });
    return inSheet != m_works.cend() || m_works.empty() ? inSheet : m_works.cend() - 1;
}

QVariantMap Talk::work() const
{
    const auto shown = shownWork();
    return shown == m_works.cend() ? QVariantMap() : shown->values;
}

int Talk::beginWork(const QString& text, std::function<void()> stop)
{
    const int number = ++m_number;
    const bool canStop = bool(stop);
    m_works.push_back({number, {{QStringLiteral("text"), text}, {QStringLiteral("part"), -1.0}, {QStringLiteral("canStop"), canStop}},
                       std::move(stop), 0});
    emit workChanged();
    return number;
}

void Talk::setWork(int number, qreal part, const QString& text)
{
    const auto work = find(number);
    if (work == m_works.end()) {
        return;
    }
    work->values.insert(QStringLiteral("part"), part);
    if (!text.isEmpty()) {
        work->values.insert(QStringLiteral("text"), text);
    }
    if (work == shownWork()) {
        emit workChanged();
    }
}

void Talk::openWork(int number, std::function<void()> stop)
{
    const auto work = find(number);
    if (work == m_works.end()) {
        return;
    }
    const bool stays = !stop;
    const int sheet = push({{QStringLiteral("name"), QStringLiteral("work")}, {QStringLiteral("stays"), stays}},
                           [this, number, stop = std::move(stop)](int, const QString&) {
        if (const auto work = find(number); work != m_works.end() && std::exchange(work->sheet, 0) != 0 && stop) {
            emit workChanged();
            stop();
        }
    });
    find(number)->sheet = sheet;
    emit workChanged();
}

void Talk::endWork(int number)
{
    const auto work = find(number);
    if (work == m_works.end()) {
        return;
    }
    const int its = work->sheet;
    m_works.erase(work);
    if (its != 0) {
        const auto sheet = std::find_if(m_sheets.begin(), m_sheets.end(), [its](const Sheet& s) { return s.number == its; });
        if (sheet != m_sheets.end()) {
            m_sheets.erase(sheet);
            emit sheetClosed(its);
            emit sheetChanged();
        }
    }
    emit workChanged();
}

void Talk::stopWork()
{
    const auto shown = shownWork();
    if (shown == m_works.cend()) {
        return;
    }
    const auto work = find(shown->number);
    if (const auto stop = std::exchange(work->stop, nullptr)) {
        work->values.insert(QStringLiteral("canStop"), false);  // it ends as soon as it can
        emit workChanged();
        stop();
    }
}
