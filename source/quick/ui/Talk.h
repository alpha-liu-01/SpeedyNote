#pragma once

// ============================================================================
// Talk - `Talk` in QML: what the app says and asks (beta1 1.3)
// ============================================================================
// Three kinds:
//   - a sheet, which has to be closed or answered. One can open over another.
//   - a message that goes by itself after a few seconds, maybe with "Undo"
//   - long work: what is being done and how far it is, maybe with "Stop"
//
// Nothing here waits. What comes after a question is called with the answer. What it
// looks like is in Sheets.qml and Told.qml.
// ============================================================================

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

#include <functional>
#include <vector>

class Talk final : public QObject
{
    Q_OBJECT
    /// The sheet on top: a map with `name` and what it needs. Empty: none is open.
    Q_PROPERTY(QVariantMap sheet READ sheet NOTIFY sheetChanged)
    /// The message. Empty: none.
    Q_PROPERTY(QString told READ told NOTIFY toldChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY toldChanged)
    /// What its button says: "Undo", if nothing else.
    Q_PROPERTY(QString action READ action NOTIFY toldChanged)
    /// Long work: `text`, `part` from 0 to 1 or -1 if nobody knows, `canStop`. Empty: none.
    Q_PROPERTY(QVariantMap work READ work NOTIFY workChanged)

public:
    using Answered = std::function<void(int button, const QString& text)>;
    /// What is wrong with a text, for the user. Empty: nothing.
    using Check = std::function<QString(const QString& text)>;

    explicit Talk(QObject* parent = nullptr);

    // ===== Sheets =====

    QVariantMap sheet() const { return m_sheets.empty() ? QVariantMap() : m_sheets.back().values; }
    bool isOpen() const { return !m_sheets.empty(); }
    /// Sheet_<name>.qml gets @p values.
    Q_INVOKABLE void open(const QString& name, const QVariantMap& values = {});
    /// As if nothing was answered.
    Q_INVOKABLE void close();
    /// Which button, or -1. Of a sheet for a line of text: what was typed.
    Q_INVOKABLE void answer(int button, const QString& text = {});

    /// The first button is the main one. @p danger: the button that loses something, or -1.
    void ask(const QString& title, const QString& text, const QStringList& buttons,
             std::function<void(int button)> answered, int danger = -1);
    /// Something that must not be missed, unlike say()
    void tell(const QString& title, const QString& text);
    /// @p check is asked with each letter. As long as it finds something wrong, the sheet can't be answered.
    /// @p needed: OK only with something in it. Always so if there is a @p value.
    void askForText(const QString& title, const QString& text, const QString& value, Answered answered, Check check = nullptr,
                    bool needed = false);
    /// Of the sheet on top
    Q_INVOKABLE QString wrongWith(const QString& text) const;

    // ===== Messages =====

    QString told() const { return m_told; }
    bool canUndo() const { return bool(m_undo); }
    Q_INVOKABLE void say(const QString& text) { say(text, nullptr); }
    /// @p tooLate: once it can't be taken back any more, also because something else is said.
    void say(const QString& text, std::function<void()> undo, std::function<void()> tooLate = nullptr);
    /// With another button than "Undo"
    void offer(const QString& text, const QString& action, std::function<void()> run);
    Q_INVOKABLE void undo();
    /// Takes the message away. What could be undone can't be any more.
    void forget();
    QString action() const;
    /// Somebody is about to tap it.
    Q_INVOKABLE void hold(bool on);

    // ===== Long work =====

    // Several things may go on at the same time. The one in a sheet is shown, or else the last one.

    /// @p stop: null if it can't be stopped. @return its number, never 0
    int beginWork(const QString& text, std::function<void()> stop = nullptr);
    void setWork(int number, qreal part, const QString& text = {});
    void endWork(int number);
    /// In a sheet, because nothing else may be done meanwhile. It closes with the work.
    /// @p stop: null if it can't be stopped. Then the sheet stays until endWork().
    void openWork(int number, std::function<void()> stop);
    /// The one that is shown
    Q_INVOKABLE void stopWork();
    QVariantMap work() const;

signals:
    void sheetChanged();
    /// For whoever shows them. @p number: the same for both.
    void sheetOpened(int number, const QVariantMap& values);
    void sheetClosed(int number);
    void toldChanged();
    void workChanged();

private:
    struct Sheet {
        int number = 0;
        QVariantMap values;
        Answered answered;
        Check check;
    };
    struct Work {
        int number = 0;
        QVariantMap values;
        std::function<void()> stop;
        int sheet = 0;
    };
    std::vector<Work>::iterator find(int work);
    std::vector<Work>::const_iterator shownWork() const;
    int push(const QVariantMap& values, Answered answered, Check check = nullptr);

    std::vector<Sheet> m_sheets;  ///< The last one is on top
    int m_number = 0;
    QString m_told;
    QString m_action;
    std::function<void()> m_undo;
    std::function<void()> m_tooLate;
    QTimer m_forget;
    std::vector<Work> m_works;
};
