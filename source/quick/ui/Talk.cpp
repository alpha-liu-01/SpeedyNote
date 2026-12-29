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
    connect(&m_forget, &QTimer::timeout, this, [this] {
        m_told.clear();
        m_undo = nullptr;
        emit toldChanged();
    });
}

// ===== Sheets =====

int Talk::push(const QVariantMap& values, Answered answered)
{
    // Tapped twice
    if (const QString name = QStringLiteral("name");
        !m_sheets.empty() && !answered && !m_sheets.back().answered && m_sheets.back().values.value(name) == values.value(name)) {
        close();
    }
    const int number = ++m_number;
    m_sheets.push_back({number, values, std::move(answered)});
    emit sheetOpened(number, values);
    emit sheetChanged();
    return number;
}

void Talk::open(const QString& name, const QVariantMap& values)
{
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

void Talk::askForText(const QString& title, const QString& text, const QString& value, Answered answered)
{
    push({{QStringLiteral("name"), QStringLiteral("text")},
          {QStringLiteral("title"), title},
          {QStringLiteral("text"), text},
          {QStringLiteral("value"), value}},
         std::move(answered));
}

// ===== Messages =====

void Talk::say(const QString& text, std::function<void()> undo)
{
    m_told = text;
    m_undo = std::move(undo);
    m_forget.start(m_undo ? kUndoMs : kToldMs);
    emit toldChanged();
}

void Talk::undo()
{
    const auto back = std::exchange(m_undo, nullptr);
    m_forget.stop();
    m_told.clear();
    emit toldChanged();
    if (back) {
        back();
    }
}

void Talk::hold(bool on)
{
    if (!m_told.isEmpty()) {
        on ? m_forget.stop() : m_forget.start(kToldMs);
    }
}

// ===== Long work =====

void Talk::beginWork(const QString& text, std::function<void()> stop)
{
    m_stop = std::move(stop);
    m_work = {{QStringLiteral("text"), text}, {QStringLiteral("part"), -1.0}, {QStringLiteral("canStop"), bool(m_stop)}};
    emit workChanged();
}

void Talk::setWork(qreal part, const QString& text)
{
    if (m_work.isEmpty()) {
        return;
    }
    m_work.insert(QStringLiteral("part"), part);
    if (!text.isEmpty()) {
        m_work.insert(QStringLiteral("text"), text);
    }
    emit workChanged();
}

void Talk::openWork(std::function<void()> stop)
{
    m_workSheet = push({{QStringLiteral("name"), QStringLiteral("work")}}, [this, stop](int, const QString&) {
        if (std::exchange(m_workSheet, 0) != 0) {
            stop();
        }
    });
}

void Talk::endWork()
{
    m_stop = nullptr;
    if (const int number = std::exchange(m_workSheet, 0)) {
        const auto sheet = std::find_if(m_sheets.begin(), m_sheets.end(), [number](const Sheet& s) { return s.number == number; });
        if (sheet != m_sheets.end()) {
            m_sheets.erase(sheet);
            emit sheetClosed(number);
            emit sheetChanged();
        }
    }
    if (!m_work.isEmpty()) {
        m_work.clear();
        emit workChanged();
    }
}

void Talk::stopWork()
{
    if (const auto stop = std::exchange(m_stop, nullptr)) {
        m_work.insert(QStringLiteral("canStop"), false);  // it ends as soon as it can
        emit workChanged();
        stop();
    }
}
