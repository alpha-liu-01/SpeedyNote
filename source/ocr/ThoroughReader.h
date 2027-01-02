#pragma once

// ============================================================================
// ThoroughReader - asks the large model what lines of handwriting say
// ============================================================================
// The model is in a program of its own (source/thorough), which is started when there is
// something to read and ended when nothing was asked for a while. If it dies, only that is
// lost on which it was working.
//
// Lines are asked for in groups, in one picture. What came back in doubt is asked for once
// more, by itself. Each answer is given as soon as it is there (learned).
//
// While the pen is down the program is held, wherever it is in its work.
//
// Lives on a thread of its own, but rest() may be called from any.
// ============================================================================

#include "InkReader.h"
#include "ThoroughText.h"

#include <QByteArray>
#include <QHash>
#include <QIODevice>
#include <QMutex>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QVector>

#include <memory>

class ThoroughReader : public QObject
{
    Q_OBJECT
public:
    /// With what it is done
    struct Setup {
        QString program;
        QString textFile, pictureFile;
        QString device;       ///< Empty: the processor
        int threads = 0;      ///< 0: the program decides

        bool operator==(const Setup& o) const
        {
            return program == o.program && textFile == o.textFile && pictureFile == o.pictureFile && device == o.device && threads == o.threads;
        }
    };
    enum class Trouble {
        None,
        CantStart,   ///< The program or the model is missing or broken
        Ended,       ///< It died: most likely the memory was needed elsewhere
        Failed       ///< It says that it can't
    };
    Q_ENUM(Trouble)

    explicit ThoroughReader(QObject* parent = nullptr);
    ~ThoroughReader() override;

    void setUp(const Setup& setup);
    /// What is to be read now, instead of what was before. What is being read already goes on
    void read(const QVector<InkReader::Wanted>& wanted);
    /// What was asked for isn't wanted any more.
    void stop();
    /// Ends the program. It is started again when there is something to read.
    void end();

    /// From any thread: the pen is down, or the app isn't seen
    void rest(bool on);

    static constexpr int kIdleMs = 45000;

signals:
    /// Some lines. @p seconds: how long it took, without the time it was held
    void learned(const QVector<InkThorough>& said, double seconds);
    /// All that was wanted is done. Comes after the last learned()
    void finished();
    void failed(ThoroughReader::Trouble trouble, const QString& why);

private:
    struct Question {
        int number = 0;
        QVector<InkReader::Wanted> lines;
        bool isAlone = false;     ///< One line for the second time, large
        ThoroughText::Said before;  ///< What it was said to be the first time
    };
    void start();
    void askNext();
    void take();                  ///< What the program has said
    void answered(const QVector<ThoroughText::Piece>& pieces, bool isWhole);
    void give(const InkReader::Wanted& line, const ThoroughText::Said* said);
    void died(Trouble trouble, const QString& why);
    void hold(bool on);           ///< With m_mutex

    Setup m_setup;
#if QT_CONFIG(process)
    using Program = QProcess;
#else
    using Program = QIODevice;    // iOS has no other programs: there never is one
#endif
    std::unique_ptr<Program> m_program;
    bool m_isReady = false;
    int m_failures = 0;           ///< In a row
    QByteArray m_input;
    QVector<InkReader::Wanted> m_wanted;
    QVector<Question> m_doubtful;
    std::unique_ptr<Question> m_asked;
    QVector<InkThorough> m_said;  ///< From the answer that is being looked at
    int m_number = 0;
    QTimer m_idle{this};

    QMutex m_mutex;
    qint64 m_pid = 0;
    bool m_resting = false, m_isHeld = false;
    qint64 m_askedAt = 0, m_heldAt = 0, m_heldFor = 0;  ///< ms
};
