// ============================================================================
// Thorough - Implementation
// ============================================================================

#include "Thorough.h"

#include "AlsoRead.h"
#include "AppState.h"
#include "Ocr.h"
#include "Settings.h"
#include "../core/DocumentViewport.h"
#include "../ocr/ReaderFiles.h"
#include "../platform/PlatformServices.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QLocale>
#include <QPainterPath>
#include <QProcess>
#include <QStorageInfo>

#include <algorithm>
#include <utility>

namespace {

constexpr int kPowerMs = 60000;          // until the battery is looked at again
constexpr int kQuietMs = 8000;           // so long after somebody has come to a notebook
constexpr int kShowMs = 6000;            // what was learned comes into the notebook at least so often
constexpr int kPatienceMs = 90000;       // for the first answer: some drivers prepare for half a minute
constexpr double kQuick = 1;             // seconds for a line
constexpr double kNoContest = 0.25;      // no processor is faster than that
constexpr qint64 kMemory = 3400000000;   // "4 GB", without what the system has kept for itself
constexpr qint64 kOnChip = 1500000000;   // what the model needs there
constexpr int kMostLater = 20;
const char* const kSample = "Reading 12 and 34";

QString megabytes(qint64 bytes) { return QLocale().formattedDataSize(bytes, 0, QLocale::DataSizeSIFormat); }

qint64 sizeOfAll()
{
    qint64 all = 0;
    for (const ReaderFiles::File& file : ReaderFiles::large()) {
        all += file.size;
    }
    return all;
}

} // namespace

Thorough::Thorough(AppState* app, Ocr* ocr, QObject* parent)
    : QObject(parent)
    , m_app(app)
    , m_ocr(ocr)
    , m_reader(new ThoroughReader)
{
    qRegisterMetaType<QVector<InkThorough>>("QVector<InkThorough>");
    qRegisterMetaType<ThoroughReader::Trouble>("ThoroughReader::Trouble");

    m_thread.setObjectName(QStringLiteral("Thorough"));
    m_reader->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_reader, &QObject::deleteLater);
    connect(m_reader, &ThoroughReader::learned, this, &Thorough::learned);
    connect(m_reader, &ThoroughReader::failed, this, &Thorough::failed);
    connect(m_ocr, &Ocr::looked, this, &Thorough::looked);
    connect(m_ocr, &Ocr::changed, this, &Thorough::changed);

    connect(&m_download, &Download::moved, this, [this](qint64 bytes) {
        m_bytes = bytes;
        emit changed();
    });
    connect(&m_download, &Download::ended, this, &Thorough::cameOne);
    m_wifi.setInterval(20000);
    connect(&m_wifi, &QTimer::timeout, this, &Thorough::fetchNext);
    Settings::instance().onChange(Option::thoroughOnlyWifi, this, [this] {
        if (Settings::get(Option::thoroughComing)) {
            fetchNext();
        }
    });
    Settings::instance().onChange(Option::thoroughOn, this, [this] {
        m_chipState = Chip::Unknown;
        m_devices.clear();
        m_patience.stop();
        inReader([reader = m_reader] { reader->stop(); });
        if (m_inUnit) {
            interrupt();
        }
        emit changed();
        goOn();
    });

    m_power.setSingleShot(true);
    m_power.setInterval(kPowerMs);
    connect(&m_power, &QTimer::timeout, this, &Thorough::goOn);
    m_later.setSingleShot(true);
    connect(&m_later, &QTimer::timeout, this, &Thorough::goOnLater);
    connect(m_app, &AppState::viewChanged, this, [this] { m_later.start(kQuietMs); });
    connect(m_ocr, &Ocr::changedIsRead, this, [this](const QString& notebook, const QString& page, const QVector<Document::TileCoord>& tiles) {
        if (!Settings::get(Option::thoroughByItself) || state() != QLatin1String("here") || !isQuick() || !hasPower() || !isPossible()) {
            return;
        }
        for (const Run& run : std::as_const(m_runs)) {
            if (run.why == Run::ByItself && run.notebook == notebook && run.next == 0 && run.units.first().page == page && run.units.first().tiles == tiles) {
                return;
            }
        }
        Run run;
        run.why = Run::ByItself;
        run.notebook = notebook;
        run.units = {{page, tiles, {}}};
        begin(run);
    });

    // The pen comes first
    m_isPenUp.setInterval(150);
    connect(&m_isPenUp, &QTimer::timeout, this, &Thorough::giveWay);
    m_app->follow(&DocumentViewport::useBegins, this, [this] {
        m_inUse = m_app->view();
        giveWay();
    });
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_HARMONY)
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        m_isHidden = state == Qt::ApplicationSuspended || state == Qt::ApplicationHidden;
        giveWay();
    });
#endif
    m_patience.setSingleShot(true);
    m_patience.setInterval(kPatienceMs);
    connect(&m_patience, &QTimer::timeout, this, [this] {
        inReader([reader = m_reader] { reader->stop(); reader->end(); });
        triedOne(false);
    });
}

Thorough::~Thorough()
{
    quit();
}

void Thorough::start()
{
    if (isPossible() && state() != QLatin1String("here") && Settings::get(Option::thoroughComing)) {
        fetch();
    }
    m_later.start(kQuietMs);
}

void Thorough::quit()
{
    if (!m_reader) {
        return;
    }
    m_runs.clear();
    m_later.stop();
    m_patience.stop();
    m_download.stop();
    m_reader->disconnect(this);
    m_reader->rest(false);
    if (m_thread.isRunning()) {
        m_thread.quit();
        m_thread.wait();  // it is deleted there, and ends its program
    } else {
        delete m_reader;
    }
    m_reader = nullptr;
}

// ============================================================================
// The model
// ============================================================================

QString Thorough::program()
{
    if (const QString other = qEnvironmentVariable("SPEEDYNOTE_THOROUGH_PROGRAM"); !other.isEmpty()) {
        return other;
    }
    const QString here = QCoreApplication::applicationDirPath();
#if defined(Q_OS_ANDROID)
    const QStringList places{here + QStringLiteral("/libspeedynote-thorough.so")};
#elif defined(Q_OS_WIN)
    const QStringList places{here + QStringLiteral("/thorough/speedynote-thorough.exe")};
#else
    const QStringList places{here + QStringLiteral("/thorough/speedynote-thorough"), here + QStringLiteral("/speedynote-thorough"), here + QStringLiteral("/../lib/speedynote/speedynote-thorough")};
#endif
    const auto found = std::find_if(places.cbegin(), places.cend(), [](const QString& place) { return QFileInfo::exists(place); });
    return found == places.cend() ? QString() : *found;
}

bool Thorough::isMobile()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS) || defined(Q_OS_HARMONY)
    return true;
#else
    return false;
#endif
}

bool Thorough::isPossible() const
{
    static const qint64 memory = PlatformServices::instance().memory();
    return sizeof(void*) >= 8 && (memory == 0 || memory >= kMemory) && m_ocr->isAvailable() && !program().isEmpty();
}

QString Thorough::state() const
{
    const auto& files = ReaderFiles::large();
    if (std::all_of(files.cbegin(), files.cend(), ReaderFiles::isThere)) {
        return QStringLiteral("here");
    }
    if (m_download.isRunning()) {
        return QStringLiteral("coming");
    }
    return std::any_of(files.cbegin(), files.cend(), [](const ReaderFiles::File& file) {
               return ReaderFiles::isThere(file) || QFile::exists(Download::partOf(ReaderFiles::path(file)));
           }) ? QStringLiteral("paused") : QStringLiteral("away");
}

double Thorough::part() const
{
    const auto& files = ReaderFiles::large();
    qint64 have = 0;
    for (qsizetype i = 0; i < files.size(); ++i) {
        have += ReaderFiles::isThere(files[i]) ? files[i].size
              : m_download.isRunning() && i == m_file ? m_bytes : QFileInfo(Download::partOf(ReaderFiles::path(files[i]))).size();
    }
    return double(have) / double(std::max<qint64>(1, sizeOfAll()));
}

QString Thorough::amount() const
{
    return tr("%1 of %2").arg(megabytes(qint64(part() * double(sizeOfAll()))), size());
}

QString Thorough::size() const { return megabytes(sizeOfAll()); }

namespace {

qint64 freeSpace()
{
    // The folder may not be there yet
    QDir folder(ReaderFiles::folder(true));
    while (!folder.exists() && folder.path() != QFileInfo(folder.path()).path()) {
        folder.setPath(QFileInfo(folder.path()).path());
    }
    const QStorageInfo disk(folder);
    return disk.isValid() ? disk.bytesAvailable() : -1;
}

} // namespace

QString Thorough::room() const
{
    const qint64 free = freeSpace();
    return free < 0 ? QString() : tr("%1 are free here.").arg(QLocale().formattedDataSize(free, free < 10000000000 ? 1 : 0, QLocale::DataSizeSIFormat));
}

bool Thorough::hasRoom() const
{
    const qint64 free = freeSpace();
    return free < 0 || free > qint64(double(sizeOfAll()) * (1 - part())) + 50000000;
}

QString Thorough::takes() const
{
    const double line = Settings::get(Option::thoroughSeconds);
    if (line <= 0) {
        return isMobile() ? tr("A page takes one to three minutes on most tablets and phones. You can go on writing.")
                          : tr("A page takes a few seconds with a good graphics chip, up to a minute on most computers, and many minutes on slow ones. You can go on writing.");
    }
    const double page = line * 25;
    return page < 50 ? tr("A page takes about %n second(s) here.", nullptr, std::max(1, int(page < 10 ? page + 0.5 : std::round(page / 5) * 5)))
                     : tr("A page takes about %n minute(s) here.", nullptr, std::max(1, int(page / 60 + 0.5)));
}

QString Thorough::chip() const
{
    const QStringList known = Settings::get(Option::thoroughChip);
    if (Settings::get(Option::thoroughOn) == QLatin1String("processor")) {
        return tr("The processor");
    }
    return known.size() < 3 ? QString() : known[1].isEmpty() ? tr("The processor") : known[2];
}

void Thorough::fetch()
{
    if (!isPossible()) {
        return;
    }
    Settings::set(Option::thoroughComing, true);
    m_trouble.clear();
    fetchNext();
}

void Thorough::fetchNext()
{
    const auto& files = ReaderFiles::large();
    const auto next = std::find_if_not(files.cbegin(), files.cend(), ReaderFiles::isThere);
    if (next == files.cend()) {
        m_wifi.stop();
        m_trouble.clear();
        Settings::set(Option::thoroughComing, false);
        emit changed();
        emit isHere();
        if (m_afterModel) {
            begin(*std::exchange(m_afterModel, std::nullopt));
        }
        return;
    }
    if (isMobile() && Settings::get(Option::thoroughOnlyWifi) && PlatformServices::instance().isNetworkMetered()) {
        m_download.stop();
        m_trouble = tr("It waits for Wi-Fi.");
        m_wifi.start();
        emit changed();
        return;
    }
    if (isMobile()) {
        m_wifi.start();  // it may be another network in a while
    }
    if (m_trouble == tr("It waits for Wi-Fi.")) {
        m_trouble.clear();
    }
    if (!m_download.isRunning()) {
        m_file = int(next - files.cbegin());
        m_bytes = QFileInfo(Download::partOf(ReaderFiles::path(*next))).size();
        m_download.start({ReaderFiles::places(next->name), ReaderFiles::path(*next), next->size, next->sha256});
    }
    emit changed();
}

void Thorough::cameOne(Download::Trouble trouble)
{
    if (trouble == Download::Trouble::None) {
        fetchNext();
        return;
    }
    m_wifi.stop();
    m_trouble = AlsoRead::textOf(trouble);
    emit changed();
}

void Thorough::pause()
{
    Settings::set(Option::thoroughComing, false);
    m_wifi.stop();
    m_download.stop();
    m_trouble.clear();
    emit changed();
}

void Thorough::remove()
{
    pause();
    stop();
    m_afterModel.reset();
    // It must have let go of the files first
    inReader([this, reader = m_reader] {
        reader->end();
        QMetaObject::invokeMethod(this, [this] {
            for (const ReaderFiles::File& file : ReaderFiles::large()) {
                QFile::remove(ReaderFiles::path(file));
                QFile::remove(Download::partOf(ReaderFiles::path(file)));
            }
            emit changed();
        }, Qt::QueuedConnection);
    });
}

// ============================================================================
// Which chip
// ============================================================================

InkReader::Wanted Thorough::sample(int number)
{
    // Its letters as somebody would draw their edges. Any font will do, it is the same everywhere for one device
    QFont font;
    font.setPixelSize(60);
    QPainterPath path;
    path.addText(QPointF(0, 60), font, QLatin1String(kSample));
    InkReader::Wanted wanted;
    wanted.ink = QStringLiteral("sample%1").arg(number);
    wanted.small = QLatin1String(kSample);
    const QList<QPolygonF> edges = path.toSubpathPolygons();
    for (const QPolygonF& edge : edges) {
        LinePicture::Stroke stroke;
        for (const QPointF& p : edge) {
            stroke.push_back({p.x(), p.y()});
        }
        wanted.strokes.push_back(std::move(stroke));
    }
    return wanted;
}

QString Thorough::chipKey() const
{
    QStringList key{QString::number(QFileInfo(program()).size())};
    for (const Device& device : m_devices) {
        key.append(device.name + QLatin1Char(' ') + device.words);
    }
    return key.join(QLatin1Char(';'));
}

void Thorough::useChip(const QString& device)
{
    m_chipState = Chip::Known;
    const auto& files = ReaderFiles::large();
    ThoroughReader::Setup setup;
    setup.program = program();
    setup.textFile = ReaderFiles::path(files[0]);
    setup.pictureFile = ReaderFiles::path(files[1]);
    setup.device = device;
    inReader([reader = m_reader, setup] { reader->setUp(setup); });
    m_seconds = 0;
    m_lines = 0;
}

void Thorough::findChip()
{
    if (m_chipState != Chip::Unknown) {
        return;
    }
    if (Settings::get(Option::thoroughOn) == QLatin1String("processor")) {
        useChip({});
        goOn();
        return;
    }
#if QT_CONFIG(process)  // not on iOS, where isPossible() says no before
    m_chipState = Chip::Asking;
    auto* const asked = new QProcess(this);
    const auto done = [this, asked] {
        asked->deleteLater();
        asked->disconnect(this);
        if (m_chipState != Chip::Asking) {
            return;
        }
        m_devices.clear();
        const QList<QByteArray> lines = asked->readAllStandardOutput().split('\n');
        for (const QByteArray& line : lines) {
            const QList<QByteArray> parts = line.trimmed().split('\t');
            if (parts.size() >= 4 && parts[1] == "0" && parts[2].toLongLong() >= kOnChip) {
                m_devices.append({QString::fromUtf8(parts[0]), QString::fromUtf8(parts[3]), -1});
            }
        }
        const QStringList known = Settings::get(Option::thoroughChip);
        if (m_devices.isEmpty()) {
            Settings::set(Option::thoroughChip, QStringList{chipKey(), {}, {}});
            useChip({});
        } else if (known.size() >= 2 && known[0] == chipKey()) {
            useChip(known[1]);
        } else {
            m_devices.append(Device());  // the processor
            m_chipState = Chip::Trying;
            m_trying = -1;
            tryNext();
            return;
        }
        goOn();
    };
    connect(asked, &QProcess::finished, this, done);
    connect(asked, &QProcess::errorOccurred, this, [done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            done();
        }
    });
    QTimer::singleShot(20000, asked, &QProcess::kill);  // a driver that never answers
    asked->start(program(), {QStringLiteral("--devices")});
#endif
}

void Thorough::tryNext()
{
    const auto best = [this] {
        const Device* found = nullptr;
        for (const Device& device : std::as_const(m_devices)) {
            if (device.seconds >= 0 && (!found || device.seconds < found->seconds)) {
                found = &device;
            }
        }
        return found;
    };
    ++m_trying;
    const bool isLast = m_trying + 1 == m_devices.size();
    if (m_trying >= m_devices.size() || (isLast && best() && best()->seconds < kNoContest)) {
        // (if nothing has answered, the processor will say why)
        const Device device = best() ? *best() : Device();
        m_devices.removeLast();
        Settings::set(Option::thoroughChip, QStringList{chipKey(), device.name, device.words});
        useChip(device.name);
        emit changed();
        goOn();
        return;
    }
    useChip(m_devices[m_trying].name);
    m_chipState = Chip::Trying;
    m_patience.start();
    inReader([reader = m_reader, one = sample(++m_sample)] { reader->read({one}); });
}

void Thorough::triedOne(bool worked)
{
    m_patience.stop();
    if (!worked && m_trying < m_devices.size()) {
        m_devices[m_trying].seconds = -1;
    }
    tryNext();
}

// ============================================================================
// What is to be read
// ============================================================================

void Thorough::readSelection()
{
    const DocumentViewport* view = m_app->view();
    const Document* notebook = m_app->notebook();
    if (!view || !notebook) {
        return;
    }
    const DocumentViewport::InkChosen chosen = view->chosenInk();
    if (chosen.strokes.isEmpty()) {
        return;
    }
    Run run;
    run.notebook = notebook->sessionId();
    run.units = {{chosen.page >= 0 ? notebook->pageUuidAt(chosen.page) : QString(), chosen.tiles, chosen.strokes}};
    begin(run);
}

void Thorough::readPage()
{
    const DocumentViewport* view = m_app->view();
    const Document* notebook = m_app->notebook();
    if (!view || !notebook) {
        return;
    }
    Run run;
    run.notebook = notebook->sessionId();
    run.units = {{notebook->isEdgeless() ? QString() : notebook->pageUuidAt(m_app->page()), notebook->isEdgeless() ? view->visibleTiles() : QVector<Document::TileCoord>(), {}}};
    begin(run);
}

void Thorough::readAll()
{
    const Document* notebook = m_app->notebook();
    if (!notebook) {
        return;
    }
    Run run;
    run.why = Run::All;
    run.notebook = notebook->sessionId();
    run.id = notebook->id;
    if (notebook->isEdgeless()) {
        const auto tiles = notebook->allKnownTileCoords();
        for (const Document::TileCoord& tile : tiles) {
            run.units.append(Unit{{}, {tile}, {}});
        }
    } else {
        run.units.reserve(notebook->pageCount());
        for (int i = 0; i < notebook->pageCount(); ++i) {
            if (notebook->isPageLoaded(i) || notebook->pageNeedsFile(i)) {  // the others are PDF pages with nothing on them
                run.units.append(Unit{notebook->pageUuidAt(i), {}, {}});
            }
        }
    }
    begin(run);
}

void Thorough::setLater(const QString& id, bool later)
{
    QStringList ids = Settings::get(Option::thoroughLater);
    if (ids.contains(id) != later) {
        later ? ids.append(id) : void(ids.removeAll(id));
        Settings::set(Option::thoroughLater, ids.mid(std::max<qsizetype>(0, ids.size() - kMostLater)));
    }
}

void Thorough::goOnLater()
{
    const Document* notebook = m_app->notebook();
    if (!notebook || notebook->isReadOnly() || !m_runs.isEmpty() || !Settings::get(Option::thoroughLater).contains(notebook->id) || !isPossible()
        || state() != QLatin1String("here")) {
        return;
    }
    if (!hasPower() || (m_app->view() && m_app->view()->isInUse())) {
        m_later.start(kPowerMs);
        return;
    }
    readAll();
}

bool Thorough::hasPower() const { return PlatformServices::instance().power().isPlenty(); }

void Thorough::begin(const Run& run)
{
    if (!m_reader || !isPossible()) {
        return;
    }
    if (run.why == Run::All) {
        setLater(run.id, true);
    }
    if (state() != QLatin1String("here")) {
        m_afterModel = run;
        emit wantsModel();
        return;
    }
    if (run.why == Run::All && std::any_of(m_runs.cbegin(), m_runs.cend(), [&](const Run& r) { return r.why == Run::All && r.notebook == run.notebook; })) {
        return;
    }
    if (!m_runs.isEmpty() && m_runs.first().why > run.why) {
        interrupt();  // the whole notebook can wait for this
    }
    auto place = m_runs.begin();
    while (place != m_runs.end() && place->why <= run.why) {
        ++place;
    }
    m_runs.insert(place, run);
    emit progressChanged();
    goOn();
}

void Thorough::interrupt()
{
    inReader([reader = m_reader] { reader->stop(); });
    if (m_inUnit && !m_runs.isEmpty()) {
        m_runs.first().next = std::max(0, m_runs.first().next - 1);
    }
    m_inUnit = false;
    m_look = 0;
    m_open.clear();
    m_asked.clear();
}

void Thorough::stop()
{
    const bool wasReading = !m_runs.isEmpty();
    m_afterModel.reset();
    for (const Run& run : std::as_const(m_runs)) {
        if (run.why == Run::All) {
            setLater(run.id, false);
        }
    }
    if (m_inUnit && !m_runs.isEmpty() && m_open.size() < m_asked.size()) {
        // What it has said so far belongs into the notebook
        const Run& run = m_runs.first();
        const Unit& unit = run.units[run.next - 1];
        m_ocr->look(run.notebook, unit.page, unit.tiles, unit.only);
    }
    m_runs.clear();
    interrupt();
    if (wasReading) {
        emit progressChanged();
    }
}

bool Thorough::isReading() const
{
    return std::any_of(m_runs.cbegin(), m_runs.cend(), [](const Run& run) { return run.why != Run::ByItself; });
}

bool Thorough::isQuick() const
{
    const double line = Settings::get(Option::thoroughSeconds);
    return line > 0 && line < kQuick;
}

double Thorough::progress() const
{
    if (!isReading()) {
        return -1;
    }
    const Run& run = m_runs.first();
    const double unit = !m_inUnit || m_asked.isEmpty() ? 0 : 1 - double(m_open.size()) / double(m_asked.size());
    return run.units.isEmpty() ? 1 : std::clamp((double(run.next - (m_inUnit ? 1 : 0)) + unit) / double(run.units.size()), 0.0, 1.0);
}

QString Thorough::doing() const
{
    if (m_chipState == Chip::Asking || m_chipState == Chip::Trying) {
        return tr("Getting ready to read");
    }
    return m_power.isActive() ? tr("Reads on when the device is charging") : tr("Reading thoroughly");
}

// ============================================================================
// One after the other
// ============================================================================

void Thorough::goOn()
{
    if (m_inUnit || m_runs.isEmpty() || !m_reader) {
        return;
    }
    if (m_chipState != Chip::Known) {
        m_thread.start(QThread::LowPriority);
        findChip();
        emit progressChanged();
        return;
    }
    Run& run = m_runs.first();
    if (run.why == Run::All && !hasPower()) {
        m_power.start();
        emit progressChanged();
        return;
    }
    m_power.stop();
    if (run.next < run.units.size()) {
        ++run.next;
        m_inUnit = true;
        m_asked.clear();
        m_open.clear();
        m_shown.start();
        look();
        emit progressChanged();
        return;
    }
    const Run done = m_runs.takeFirst();
    if (done.why == Run::All) {
        setLater(done.id, false);
    }
    emit progressChanged();
    if (done.why != Run::ByItself) {
        emit told(done.lines > 0 ? tr("%n line(s) read thoroughly.", nullptr, done.lines)
                  : done.words > 0 ? tr("This was read thoroughly already.") : tr("No handwriting was recognized."));
    }
    goOn();
}

void Thorough::look()
{
    const Run& run = m_runs.first();
    const Unit& unit = run.units[run.next - 1];
    m_isLastLook = m_open.isEmpty();
    m_look = m_ocr->look(run.notebook, unit.page, unit.tiles, unit.only);
}

void Thorough::looked(int number, const QVector<InkReader::Wanted>& wanted, int words, const QString& failure)
{
    if (number != m_look || !m_inUnit) {
        return;
    }
    m_look = 0;
    m_shown.start();
    if (!failure.isEmpty()) {
        unitIsDone();
        return;
    }
    if (!m_isLastLook) {  // only to show what there is so far
        if (m_open.isEmpty()) {
            look();
        }
        return;
    }
    // (what both couldn't read, or what was changed meanwhile, comes again)
    QVector<InkReader::Wanted> fresh;
    for (const InkReader::Wanted& line : wanted) {
        if (!m_asked.contains(line.ink)) {
            m_asked.insert(line.ink);
            m_open.insert(line.ink);
            fresh.append(line);
        }
    }
    if (fresh.isEmpty()) {
        m_runs.first().words += words;
        unitIsDone();
        return;
    }
    emit progressChanged();
    giveWay();
    inReader([reader = m_reader, fresh] { reader->read(fresh); });
}

void Thorough::unitIsDone()
{
    m_inUnit = false;
    emit progressChanged();
    goOn();
}

void Thorough::learned(const QVector<InkThorough>& said, double seconds)
{
    if (m_chipState == Chip::Trying) {
        if (said.isEmpty() || said.first().ink != QStringLiteral("sample%1").arg(m_sample)) {
            return;  // not the last answer yet, or an old one
        }
        Device& device = m_devices[m_trying];
        if (ThoroughText::apart(said.first().text, QLatin1String(kSample)) > 0.3) {
            triedOne(false);  // some drivers calculate nonsense
        } else if (device.seconds < 0) {
            device.seconds = 1e9;  // once more: the first time it had to prepare
            m_patience.start();
            inReader([reader = m_reader, one = sample(++m_sample)] { reader->read({one}); });
        } else {
            device.seconds = seconds;
            triedOne(true);
        }
        return;
    }
    if (said.isEmpty() && seconds <= 0) {
        return;
    }
    m_ocr->learn(said);
    m_seconds += seconds;
    m_lines += int(said.size());
    if (m_lines >= 6) {
        const double before = Settings::get(Option::thoroughSeconds), now = m_seconds / m_lines;
        if (before <= 0 || std::abs(before - now) > 0.1 * before) {
            Settings::set(Option::thoroughSeconds, now);
            emit changed();
        }
    }
    if (!m_inUnit) {
        return;
    }
    for (const InkThorough& piece : said) {
        if (m_open.remove(piece.ink)) {
            ++m_runs.first().lines;
        }
    }
    emit progressChanged();
    if (m_look == 0 && (m_open.isEmpty() || (!said.isEmpty() && m_shown.elapsed() > kShowMs))) {
        look();
    }
}

void Thorough::failed(ThoroughReader::Trouble trouble, const QString& why)
{
    qWarning("Reading thoroughly: %d %s", int(trouble), qPrintable(why));
    if (m_chipState == Chip::Trying) {
        triedOne(false);
        return;
    }
    if (m_runs.isEmpty()) {
        return;
    }
    const QStringList known = Settings::get(Option::thoroughChip);
    if (known.size() >= 2 && !known[1].isEmpty() && Settings::get(Option::thoroughOn) != QLatin1String("processor")) {
        // The graphics chip has let us down. The processor can do it as well
        Settings::set(Option::thoroughChip, QStringList{known[0], {}, {}});
        interrupt();
        useChip({});
        emit changed();
        goOn();
        return;
    }
    if (trouble == ThoroughReader::Trouble::CantStart && why != QLatin1String("no answer")) {
        emit told(tr("The large model couldn't be started. Delete it in the settings and download it again."));
    } else {
        emit told(tr("Reading thoroughly was ended, there wasn't enough memory for it. What was read so far is kept."));
    }
    const QStringList later = Settings::get(Option::thoroughLater);  // it may go on another time
    stop();
    Settings::set(Option::thoroughLater, later);
}

// ============================================================================
// The pen comes first
// ============================================================================

void Thorough::giveWay()
{
    const bool inUse = m_inUse && m_inUse->isInUse();
    if (m_reader) {
        m_reader->rest((inUse || m_isHidden) && m_thread.isRunning());
    }
    inUse ? m_isPenUp.start() : m_isPenUp.stop();
}
