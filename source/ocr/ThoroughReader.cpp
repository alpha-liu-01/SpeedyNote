#include "ThoroughReader.h"

#include "LargePicture.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QMutexLocker>
#include <QSet>

#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_UNIX)
#include <signal.h>
#include <sys/types.h>
#endif

namespace {

constexpr int kStartMs = 180000;  // a slow disk, 900 MB

qint64 now()
{
    static const QElapsedTimer timer = [] {
        QElapsedTimer t;
        t.start();
        return t;
    }();
    return timer.elapsed();
}

} // namespace

ThoroughReader::ThoroughReader(QObject* parent) : QObject(parent)
{
    m_idle.setSingleShot(true);
    connect(&m_idle, &QTimer::timeout, this, [this] {
        if (m_program && !m_isReady) {
            died(Trouble::CantStart, QStringLiteral("no answer"));
        } else {
            end();
        }
    });
}

ThoroughReader::~ThoroughReader()
{
    end();
}

void ThoroughReader::setUp(const Setup& setup)
{
    if (!(m_setup == setup)) {
        end();
        m_setup = setup;
        m_failures = 0;
        askNext();
    }
}

void ThoroughReader::read(const QVector<InkReader::Wanted>& wanted)
{
    // What is on its way comes anyway
    QSet<QString> coming;
    if (m_asked) {
        for (const auto& line : std::as_const(m_asked->lines)) {
            coming.insert(line.ink);
        }
    }
    QSet<QString> again;
    for (const auto& line : wanted) {
        again.insert(line.ink);
    }
    m_doubtful.removeIf([&](const Question& question) { return !again.contains(question.lines.first().ink); });
    for (const Question& question : std::as_const(m_doubtful)) {
        coming.insert(question.lines.first().ink);
    }
    m_wanted.clear();
    for (const auto& line : wanted) {
        if (!coming.contains(line.ink)) {
            coming.insert(line.ink);  // the same line on two pages, pasted
            m_wanted.append(line);
        }
    }
    askNext();
}

void ThoroughReader::stop()
{
    m_wanted.clear();
    m_doubtful.clear();
    if (m_asked && m_program && m_isReady) {
        m_program->write("stop " + QByteArray::number(m_asked->number) + '\n');
    }
    m_asked.reset();
}

void ThoroughReader::end()
{
    m_idle.stop();
    if (!m_program) {
        return;
    }
    m_program->disconnect(this);
    {
        const QMutexLocker lock(&m_mutex);
        hold(false);
        m_pid = 0;
    }
#if QT_CONFIG(process)
    m_program->closeWriteChannel();
    m_program->kill();  // it has nothing to save
    m_program->waitForFinished(3000);
#endif
    m_program.release()->deleteLater();  // this may be one of its signals
    m_isReady = false;
    m_input.clear();
    if (m_asked) {  // once more with the next one
        m_asked->isAlone ? m_doubtful.prepend(*m_asked) : void(m_wanted = m_asked->lines + m_wanted);
        m_asked.reset();
    }
}

// ============================================================================
// Holding it
// ============================================================================

void ThoroughReader::rest(bool on)
{
    const QMutexLocker lock(&m_mutex);
    m_resting = on;
    hold(on);
}

void ThoroughReader::hold(bool on)
{
    if (m_pid <= 0 || on == m_isHeld) {
        return;
    }
#if defined(Q_OS_MACOS) || defined(Q_OS_IOS)
    return;  // there it is calculated by the graphics chip, and a held program would stay if the app crashed
#elif defined(Q_OS_WIN)
    using Change = LONG(NTAPI*)(HANDLE);
    static const HMODULE system = GetModuleHandleW(L"ntdll.dll");
    static const auto suspend = reinterpret_cast<Change>(reinterpret_cast<void*>(GetProcAddress(system, "NtSuspendProcess")));
    static const auto resume = reinterpret_cast<Change>(reinterpret_cast<void*>(GetProcAddress(system, "NtResumeProcess")));
    const HANDLE process = suspend && resume ? OpenProcess(PROCESS_SUSPEND_RESUME, FALSE, DWORD(m_pid)) : nullptr;
    if (!process) {
        return;
    }
    on ? suspend(process) : resume(process);
    CloseHandle(process);
#else
    ::kill(pid_t(m_pid), on ? SIGSTOP : SIGCONT);
#endif
    m_isHeld = on;
    if (on) {
        m_heldAt = now();
    } else {
        m_heldFor += now() - std::max(m_heldAt, m_askedAt);
    }
}

// ============================================================================
// The program
// ============================================================================

void ThoroughReader::start()
{
#if !QT_CONFIG(process)
    died(Trouble::CantStart, QStringLiteral("no programs here"));
#else
    if (m_setup.program.isEmpty() || !QFileInfo::exists(m_setup.program) || !QFileInfo::exists(m_setup.textFile) || !QFileInfo::exists(m_setup.pictureFile)) {
        died(Trouble::CantStart, QStringLiteral("something is missing"));
        return;
    }
    QStringList words{m_setup.textFile, m_setup.pictureFile};
    if (!m_setup.device.isEmpty()) {
        words << QStringLiteral("--device") << m_setup.device;
    }
    if (m_setup.threads > 0) {
        words << QStringLiteral("--threads") << QString::number(m_setup.threads);
    }
    m_program = std::make_unique<QProcess>();
    m_program->setProcessChannelMode(QProcess::ForwardedErrorChannel);
    connect(m_program.get(), &QProcess::readyReadStandardOutput, this, &ThoroughReader::take);
    // (queued: the process is deleted there)
    connect(m_program.get(), &QProcess::finished, this, [this] {
        take();
        died(m_isReady ? Trouble::Ended : Trouble::CantStart, QStringLiteral("it ended"));
    }, Qt::QueuedConnection);
    connect(m_program.get(), &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            died(Trouble::CantStart, m_program ? m_program->errorString() : QString());
        }
    }, Qt::QueuedConnection);
    connect(m_program.get(), &QProcess::started, this, [this] {
        const QMutexLocker lock(&m_mutex);
        m_pid = m_program ? m_program->processId() : 0;
        m_isHeld = false;
        hold(m_resting);
    });
    m_program->start(m_setup.program, words);
    m_idle.start(kStartMs);
#endif
}

void ThoroughReader::died(Trouble trouble, const QString& why)
{
    end();
    // A program that was ended for its memory may do better in a while. One that never answers won't
    if (++m_failures < 2 && trouble == Trouble::Ended) {
        QTimer::singleShot(2000, this, &ThoroughReader::askNext);
        return;
    }
    m_failures = 0;
    m_wanted.clear();
    m_doubtful.clear();
    emit failed(trouble, why);
}

void ThoroughReader::askNext()
{
    if (m_asked) {
        return;
    }
    if (m_doubtful.isEmpty() && m_wanted.isEmpty()) {
        if (m_program && m_isReady) {
            m_idle.start(kIdleMs);
        }
        return;
    }
    if (!m_program) {
        start();
        return;
    }
    if (!m_isReady) {
        return;
    }
    m_idle.stop();

    Question question;
    if (!m_doubtful.isEmpty()) {
        question = m_doubtful.takeFirst();
    } else {
        const qsizetype count = std::min<qsizetype>(LargePicture::kMostLines, m_wanted.size());
        question.lines = m_wanted.mid(0, count);
        m_wanted.remove(0, count);
    }
    question.number = ++m_number;
    std::vector<std::vector<LinePicture::Stroke>> lines;
    for (const auto& line : std::as_const(question.lines)) {
        lines.push_back(line.strokes);
    }
    const LargePicture picture = LargePicture::of(lines, question.isAlone ? LargePicture::kAlone : LargePicture::kTogether);
    m_asked = std::make_unique<Question>(question);
    if (picture.width == 0) {
        answered({}, true);
        return;
    }
    m_program->write("read " + QByteArray::number(question.number) + ' ' + QByteArray::number(picture.width) + ' ' + QByteArray::number(picture.height) + ' '
                     + QByteArray::number(60 + 120 * question.lines.size()) + '\n');
    m_program->write(reinterpret_cast<const char*>(picture.gray.data()), qint64(picture.gray.size()));
    const QMutexLocker lock(&m_mutex);
    m_askedAt = now();
    m_heldFor = 0;
}

void ThoroughReader::take()
{
    if (!m_program) {
        return;
    }
    m_input += m_program->readAll();
    while (m_program) {
        const qsizetype end = m_input.indexOf('\n');
        if (end < 0) {
            return;
        }
        const QList<QByteArray> head = m_input.left(end).split(' ');
        const qsizetype size = head.size() >= 3 ? head[2].toLongLong() : -1;
        if (size < 0 || size > 1000000) {
            died(Trouble::Failed, QStringLiteral("what it says can't be understood"));
            return;
        }
        if (m_input.size() < end + 1 + size) {
            return;
        }
        const QByteArray body = m_input.mid(end + 1, size);
        m_input.remove(0, end + 1 + size);
        const int number = head[1].toInt();
        if (head[0] == "ready") {
            m_isReady = true;
            askNext();
        } else if (head[0] == "failed" && number == 0) {
            died(Trouble::CantStart, QString::fromUtf8(body));
        } else if (!m_asked || number != m_asked->number) {
            askNext();  // it isn't wanted any more
        } else if (head[0] == "failed") {
            m_failures = 1;  // no second try
            died(Trouble::Failed, QString::fromUtf8(body));
        } else if (head[0] == "text" && head.size() >= 4) {
            QVector<ThoroughText::Piece> pieces;
            for (qsizetype at = 0; at < body.size();) {
                const qsizetype colon = body.indexOf(':', at);
                const QList<QByteArray> numbers = colon > 0 ? body.mid(at, colon - at).split(' ') : QList<QByteArray>();
                const qsizetype length = numbers.size() == 2 ? numbers[0].toLongLong() : -1;
                if (length < 0 || colon + 1 + length > body.size()) {
                    break;
                }
                pieces.append({body.mid(colon + 1, length), float(numbers[1].toInt()) / 1000});
                at = colon + 1 + length;
            }
            m_failures = 0;
            answered(pieces, head[3] == "1");
        }
    }
}

// ============================================================================
// Answers
// ============================================================================

void ThoroughReader::give(const InkReader::Wanted& line, const ThoroughText::Said* said)
{
    InkThorough piece;
    piece.ink = line.ink;
    if (said) {
        piece.text = said->text;
        for (const float sure : said->sure) {
            piece.sure.append(char('0' + int(std::clamp(sure, 0.f, 1.f) * 9 + 0.5f)));
        }
    }
    m_said.append(piece);
}

void ThoroughReader::answered(const QVector<ThoroughText::Piece>& pieces, bool isWhole)
{
    const Question question = *std::exchange(m_asked, nullptr);
    double seconds = 0;
    {
        const QMutexLocker lock(&m_mutex);
        seconds = double(now() - m_askedAt - m_heldFor) / 1000;
    }
    QVector<ThoroughText::Said> rows = ThoroughText::rows(pieces);
    if (!isWhole && !rows.isEmpty()) {
        rows.removeLast();  // it was cut there, or repeats itself
    }
    if (question.isAlone) {
        // One line may still come in several rows
        ThoroughText::Said all;
        for (const ThoroughText::Said& row : std::as_const(rows)) {
            if (!all.text.isEmpty()) {
                all.text += QLatin1Char(' ');
                all.sure.append(1);
            }
            const bool isOwn = rows.size() > 1 && row.text.startsWith(QLatin1String("$$")) && row.text.size() > 4;  // not a line of its own after all
            all.text += isOwn ? row.text.mid(1, row.text.size() - 2) : row.text;
            all.sure += isOwn ? row.sure.mid(1, row.sure.size() - 2) : row.sure;
        }
        const InkReader::Wanted& line = question.lines.first();
        const ThoroughText::Said& before = question.before;
        // The surer one of both, and if that is in doubt as well, what was read before
        const bool isBefore = !before.text.isEmpty() && (all.text.isEmpty() || before.log() > all.log());
        const ThoroughText::Said& best = isBefore ? before : all;
        give(line, ThoroughText::isWorse(best, line.small) ? nullptr : &best);
    } else {
        QStringList small;
        for (const auto& line : question.lines) {
            small.append(line.small);
        }
        const QVector<ThoroughText::Said> all = ThoroughText::divide(rows, small);
        for (qsizetype i = 0; i < question.lines.size(); ++i) {
            const ThoroughText::Said& said = all[i];
            if (ThoroughText::isDoubtful(said, small[i])) {
                Question again;
                again.lines = {question.lines[i]};
                again.isAlone = true;
                again.before = said;
                m_doubtful.append(again);
            } else {
                give(question.lines[i], &said);
            }
        }
    }
    const QVector<InkThorough> said = std::exchange(m_said, {});
    const bool isLast = m_doubtful.isEmpty() && m_wanted.isEmpty();
    emit learned(said, seconds);
    if (isLast) {
        emit finished();
    }
    askNext();
}
