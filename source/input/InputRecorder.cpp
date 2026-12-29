// ============================================================================
// InputRecorder - Implementation
// ============================================================================
// English only: it is a tool for the people who work on SpeedyNote.
// ============================================================================

#include "InputRecorder.h"

#include "../viewport/CanvasWidget.h"

#include "../core/DocumentViewport.h"
#include "../viewport/CanvasSurface.h"

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTimer>
#include <QVBoxLayout>

namespace {

using Task = InputRecorder::Task;

const QVector<Task>& screenTasks()
{
    static const QVector<Task> tasks{
        {"drag", "Move the page with one finger",
         "Slowly up, down and sideways without lifting. Then hold still for 4 seconds, move a little more, and lift."},
        {"flick", "Flick",
         "Flick up twice and down twice, and let the page come to rest each time. "
         "Then flick once more and stop the page with a finger while it still moves."},
        {"pinch", "Zoom with two fingers",
         "Put both fingers down together. Zoom in, zoom out, lift. Do that three times, once of them fast."},
        {"two-fingers", "Move with two fingers",
         "Two fingers, always the same distance apart: move the page around without zooming, then lift."},
        {"one-by-one", "Fingers one by one",
         "One finger moves the page. While it is down, add the second one and zoom. "
         "Lift the first one and move on with the other. Three times."},
        {"three-fingers", "Three fingers",
         "Tap three times with three fingers. Then put three down, move them, and lift one after the other."},
        {"edge", "Over the edge",
         "Move the page with a finger until it leaves the screen, on each side. "
         "Then with two fingers, so that only one leaves the screen."},
        {"taps", "Taps",
         "Tap a few times with one finger, double tap twice. Then drum with two fingers: "
         "left, right, left, right, quickly, but never both at once."},
        {"writing", "Write with the hand on the screen",
         "Pen only: write \"SpeedyNote 123\" three times as you always do, with your hand resting on the screen. "
         "Then cross out a word with the eraser end, if the pen has one."},
        {"after-sleep", "After sleep",
         "Turn the screen off and on again (and unlock it). Then at once: zoom with two fingers, "
         "and move the page with one."},
    };
    return tasks;
}

/// Moving and zooming with two fingers are hard to tell apart in these.
const QVector<Task>& twoFingerTasks()
{
    static const QVector<Task> tasks{
        {"two-slow", "Move slowly",
         "Two fingers beside each other: move the page very slowly up, down and sideways, without zooming. "
         "Then lift. Do that twice."},
        {"two-above", "One finger above the other",
         "Put one finger above the other, as with thumb and forefinger. Move the page up, down and "
         "sideways without zooming, then lift. Do that twice."},
        {"two-move-zoom", "First move, then zoom",
         "Move the page with two fingers. Without lifting them, stop and then zoom in. Lift. "
         "The same again, but zoom out."},
        {"two-both", "Move and zoom at once",
         "Zoom in and move the page at the same time, as if you wanted to bring a corner of it to "
         "the middle. Lift. Then zoom out in the same way. Do that twice."},
    };
    return tasks;
}

const QVector<Task>& padTasks()
{
    static const QVector<Task> tasks{
        {"pad-scroll", "Scroll with two fingers",
         "On the touchpad: slowly up and down, then sideways, then hold still for 4 seconds with the fingers down."},
        {"pad-flick", "Flick with two fingers",
         "Flick up twice and down twice, and let the page come to rest. "
         "Then once more, and stop it with the fingers while it still moves."},
        {"pad-diagonal", "Scroll at an angle",
         "Scroll down but a bit crooked, as it happens. Then really diagonally, then in a circle."},
        {"pad-pinch", "Zoom with two fingers", "Zoom in and out three times, once of them fast."},
        {"pad-keys", "Scroll with a key held",
         "Hold Ctrl and scroll (on a Mac: Cmd), let go of the key. Then the same with Shift."},
        {"mouse-wheel", "Mouse wheel",
         "With a mouse, if there is one: a few single steps, a fast turn, and once with Ctrl held."},
    };
    return tasks;
}

QLabel* label(QWidget* parent, qreal scale, bool bold)
{
    auto* l = new QLabel(parent);
    QFont font = l->font();
    font.setPointSizeF(font.pointSizeF() * scale);
    font.setBold(bold);
    l->setFont(font);
    l->setWordWrap(true);
    return l;
}

} // namespace

InputRecorder::InputRecorder(const QString& folder)
    : m_folder(folder)
{
    setWindowTitle(QStringLiteral("SpeedyNote input recorder"));
    CanvasSurface::prepareWindow(this);  // the views come when it is already shown
    m_title = label(this, 1.3, true);
    m_text = label(this, 1.0, false);
    m_count = label(this, 0.9, false);
    m_first = new QPushButton(this);
    m_second = new QPushButton(this);
    m_next = new QPushButton(this);
    m_twoFingers = new QPushButton(QStringLiteral("Two fingers"), this);
    for (QPushButton* button : {m_twoFingers, m_first, m_second, m_next}) {
        button->setMinimumSize(110, 48);
        button->setFocusPolicy(Qt::NoFocus);  // the view keeps it
    }
    connect(m_first, &QPushButton::clicked, this, [this] {
        if (m_index < 0) {
            m_tasks = screenTasks();
            begin(0);
        } else {
            finish(false);
            begin(m_index);
        }
    });
    connect(m_second, &QPushButton::clicked, this, [this] {
        if (m_index < 0) {
            m_tasks = padTasks();
            begin(0);
        } else {
            finish(false);
            begin(m_index + 1);
        }
    });
    connect(m_twoFingers, &QPushButton::clicked, this, [this] {
        m_tasks = twoFingerTasks();
        begin(0);
    });
    connect(m_next, &QPushButton::clicked, this, [this] {
        finish(true);
        begin(m_index + 1);
    });

    auto* words = new QVBoxLayout;
    words->addWidget(m_title);
    words->addWidget(m_text);
    words->addWidget(m_count);
    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(12, 8, 12, 8);
    bar->setSpacing(8);
    bar->addLayout(words, 1);
    bar->addWidget(m_twoFingers);
    bar->addWidget(m_first);
    bar->addWidget(m_second);
    bar->addWidget(m_next);
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);
    m_layout->addLayout(bar);
    m_layout->addStretch(1);

    qApp->installEventFilter(this);
    choose();
}

InputRecorder::~InputRecorder()
{
    m_tape.reset();
    m_stage.reset();
}

void InputRecorder::choose()
{
    m_index = -1;
    m_title->setText(m_saved ? QStringLiteral("Done, thank you. %1 recordings are saved.").arg(m_saved)
                             : QStringLiteral("Input recorder"));
    m_text->setText(QStringLiteral("Records positions, times and pressure of fingers and pen on an empty notebook. "
                                   "Your own notebooks are not opened.\nWhat do you want to record?"));
    m_count->setText(QStringLiteral("Folder: ") + m_folder);
    m_first->setText(QStringLiteral("Touchscreen and pen"));
    m_second->setText(QStringLiteral("Touchpad and mouse"));
    m_next->hide();
    m_twoFingers->show();
}

void InputRecorder::begin(int index)
{
    if (index >= m_tasks.size()) {
        choose();
        return;
    }
    m_index = index;
    const Task& task = m_tasks[index];
    m_title->setText(QStringLiteral("%1 of %2: %3").arg(index + 1).arg(m_tasks.size())
                         .arg(QLatin1String(task.title)));
    m_text->setText(QString::fromUtf8(task.what));
    m_count->setText(QStringLiteral("One moment..."));
    m_first->setText(QStringLiteral("Again"));
    m_second->setText(QStringLiteral("Skip"));
    m_next->setText(index + 1 < m_tasks.size() ? QStringLiteral("Next") : QStringLiteral("Finish"));
    m_next->show();
    m_twoFingers->hide();

    // A view of its own for each: whatever the last gesture left behind is gone,
    // and the player starts the same way.
    m_stage = std::make_unique<InputStage>(this);
    m_layout->addWidget(CanvasWidget::of(&m_stage->view()), 1000);
    CanvasWidget::of(m_stage->view()).show();

    // The layout has to give it its size, and the finger has to leave the button
    QTimer::singleShot(400, &m_stage->view(), [this] {
        m_stage->settle(QPointF(), 1.0);
        m_stage->settle(m_stage->middle(), 1.0);
        m_tape = std::make_unique<InputTape>(*m_stage);
        m_tape->start(InputSystem::nowNs());
        m_tape->recording().device = QSysInfo::prettyProductName() + QLatin1Char(' ')
                                     + QSysInfo::currentCpuArchitecture() + QLatin1String(", Qt ")
                                     + QLatin1String(qVersion()) + QLatin1String(", ")
                                     + QGuiApplication::platformName();
        m_tape->recording().gesture = QLatin1String(m_tasks[m_index].name);
        m_count->setText(QStringLiteral("Ready."));
        m_tape->onStep = [this] {
            if (m_countShown) return;
            m_countShown = true;
            QTimer::singleShot(250, this, [this] {
                m_countShown = false;
                if (m_tape) {
                    m_count->setText(QStringLiteral("%1 events").arg(m_tape->recording().steps.size()));
                }
            });
        };
    });
}

void InputRecorder::finish(bool keep)
{
    if (m_tape) {
        const bool any = !m_tape->recording().steps.isEmpty();
        m_tape->end();
        if (keep && any) {
            const QString name = QStringLiteral("%1-%2.input").arg(m_index + 1, 2, 10, QLatin1Char('0'))
                                     .arg(QLatin1String(m_tasks[m_index].name));
            if (QDir().mkpath(m_folder) && m_tape->recording().save(m_folder + QLatin1Char('/') + name)) {
                ++m_saved;
            } else {
                qWarning("Could not save %s in %s", qPrintable(name), qPrintable(m_folder));
            }
        }
    }
    m_tape.reset();
    m_stage.reset();
}

bool InputRecorder::eventFilter(QObject* watched, QEvent* event)
{
    if (m_tape) {
        if (event->type() == QEvent::Resize && watched == CanvasWidget::of(&m_stage->view())) {
            // After the view has dealt with it
            QTimer::singleShot(0, watched, [this] {
                if (m_tape) m_tape->resized(m_stage->view().size());
            });
        } else if (event->type() == QEvent::TabletEnterProximity && watched == qApp) {
            m_tape->noticed(QStringLiteral("pen-near"));
            m_tape->handled();
        } else if (event->type() == QEvent::TabletLeaveProximity && watched == qApp) {
            m_tape->noticed(QStringLiteral("pen-away"));
            m_tape->handled();
        }
    }
    return QWidget::eventFilter(watched, event);
}

int InputRecorder::run(const QString& folder)
{
    InputRecorder recorder(!folder.isEmpty()
                               ? folder
                               : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                                     + QStringLiteral("/input-recordings"));
    recorder.resize(1100, 800);
    recorder.showMaximized();
    return QApplication::exec();
}
