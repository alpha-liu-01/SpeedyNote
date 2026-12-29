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
    /// Long work: `text`, `part` from 0 to 1 or -1 if nobody knows, `canStop`. Empty: none.
    Q_PROPERTY(QVariantMap work READ work NOTIFY workChanged)

public:
    using Answered = std::function<void(int button, const QString& text)>;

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
    void askForText(const QString& title, const QString& text, const QString& value, Answered answered);

    // ===== Messages =====

    QString told() const { return m_told; }
    bool canUndo() const { return bool(m_undo); }
    Q_INVOKABLE void say(const QString& text) { say(text, nullptr); }
    void say(const QString& text, std::function<void()> undo);
    Q_INVOKABLE void undo();
    /// Somebody is about to tap it.
    Q_INVOKABLE void hold(bool on);

    // ===== Long work =====

    /// @p stop: null if it can't be stopped
    void beginWork(const QString& text, std::function<void()> stop = nullptr);
    void setWork(qreal part, const QString& text = {});
    void endWork();
    /// In a sheet, because nothing else may be done meanwhile. It closes with the work.
    void openWork(std::function<void()> stop);
    Q_INVOKABLE void stopWork();
    QVariantMap work() const { return m_work; }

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
    };
    int push(const QVariantMap& values, Answered answered);

    std::vector<Sheet> m_sheets;  ///< The last one is on top
    int m_number = 0;
    QString m_told;
    std::function<void()> m_undo;
    QTimer m_forget;
    QVariantMap m_work;
    std::function<void()> m_stop;
    int m_workSheet = 0;
};
