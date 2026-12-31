#pragma once

// ============================================================================
// InputRecorder - asks for gestures, one after the other, and records them
// ============================================================================
// speedynote --record-input <folder>, or the whole app in a build with
// ENABLE_INPUT_RECORDER on Android and iOS, where nobody can type that. Works on
// an empty notebook that is never saved; the user's notebooks are not opened.
// ============================================================================

#include "InputStage.h"

#include <QElapsedTimer>
#include <QWidget>

class QLabel;
class QPushButton;
class QVBoxLayout;

class InputRecorder : public QWidget {
    Q_OBJECT
public:
    explicit InputRecorder(const QString& folder);
    ~InputRecorder() override;

    /// Until the window is closed. @return the exit code.
    static int run(const QString& folder);

    struct Task {
        const char* name;   ///< Part of the file name
        const char* title;
        const char* what;   ///< What to do
    };

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void choose();
    void begin(int index);
    void finish(bool keep);

    QString m_folder;
    QVector<Task> m_tasks;
    int m_index = -1;
    int m_saved = 0;
    std::unique_ptr<InputStage> m_stage;
    std::unique_ptr<InputTape> m_tape;
    bool m_countShown = false;

    QVBoxLayout* m_layout;
    QLabel* m_title;
    QLabel* m_text;
    QLabel* m_count;
    QPushButton* m_twoFingers;  ///< Only while choosing
    QPushButton* m_first;   ///< Touchscreen, later: Again
    QPushButton* m_second;  ///< Touchpad, later: Skip
    QPushButton* m_next;
};
