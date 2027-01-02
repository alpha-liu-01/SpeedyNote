#pragma once

// ============================================================================
// InkReader - reads handwriting, on a thread of its own
// ============================================================================
// A job is a page, or a few tiles of a canvas that were changed. The reader
//
//   1. puts strokes together that a canvas has cut, and splits the ink into blocks that
//      have nothing to do with each other (InkPieces),
//   2. finds the lines of writing of each block (InkLineFinder),
//   3. straightens each line and reads it. Words that a person has typed (Says) stand as
//      they are, and what is between them is read by itself,
//   4. says where each word is, and in which page or tile the line is kept: a line on a
//      canvas belongs to the tile of its first stroke.
//
// Everything that comes out only depends on the strokes: not on the order of changes, not
// on where tiles begin, nor on what was read before. What was read before only saves work.
//
// On a canvas, a job looks at the tiles that were changed and as far as the writing goes
// from there. It asks for those with needs(), and gets them with give(). If writing goes on
// for more than kMaxTiles, it is cut into fixed squares. So there is a limit to the work,
// however large the canvas is.
//
// What the large model has said about a piece of a line (ThoroughReader) is laid onto the
// words that were read here. A thorough job says what it still has to be asked.
//
// It gives way to the pen: between two lines it stops as long as rest() says so.
// ============================================================================

#include "InkLineFinder.h"
#include "InkPieces.h"
#include "LinePicture.h"
#include "OcrEngine.h"

#include <QCache>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <QWaitCondition>

#include <atomic>
#include <functional>
#include <map>
#include <memory>

class InkReader : public QObject
{
    Q_OBJECT
public:
    using Tile = InkPieces::Tile;
    using Container = InkPieces::Container;
    /// Gives the content of a page or tile when it is needed: what is loaded has it already,
    /// the rest is read from its file. Called on the reader's thread.
    using Source = std::function<Container()>;

    /// Writing that goes over more tiles than this is cut into squares of kSquare tiles
    static constexpr int kMaxTiles = 24, kSquare = 4;

    struct Job {
        int id = 0;
        bool isCanvas = false;
        QString page;                         ///< UUID
        std::map<Tile, Source> containers;    ///< A page: one, at 0,0
        QVector<Tile> changed;                ///< Of a canvas. Some may not be there any more
        QStringList also;                     ///< Further scripts to look for (ReaderFiles)
        bool onlyOutdated = false;            ///< Nothing is done for what was read well before
        bool thorough = false;                ///< Say what the large model is to look at
        QSet<QString> only;                   ///< Then only lines with one of these strokes. Empty: all
    };
    /// A piece of a line that the large model hasn't seen
    struct Wanted {
        QString ink;                          ///< Its name, see InkThorough
        std::vector<LinePicture::Stroke> strokes;  ///< Level
        QString small;                        ///< What was read here
    };
    struct Read {
        QString page;
        Tile tile{0, 0};
        InkText text;
        bool savePage = false;                ///< See Page::saysFromSidecar
        QVector<InkLine> added;               ///< (while it is being read)
    };
    struct Result {
        int id = 0;
        QVector<Read> read;                   ///< Only what is different now
        int words = 0;                        ///< Of all that was looked at
        int lines = 0;                        ///< That had to be read
        QString failure;                      ///< If not empty, nothing is different
        QStringList broken;                   ///< Further scripts whose file is damaged
        QVector<Wanted> wanted;               ///< Of a thorough job
    };

    explicit InkReader(QObject* parent = nullptr);

    // ---- From any thread
    /// While the pen is down. What is being read is finished, then it waits.
    void rest(bool on);
    /// Ends the job as soon as it can. It has no result.
    void cancel(int id);
    /// Nothing is read any more.
    void quit();

    // ---- On its own thread
    void initEngine();
    void setEngine(std::unique_ptr<OcrEngine> engine);
    void start(const Job& job);
    /// What needs() asked for. Tiles that aren't there are left out.
    void give(int id, const std::map<Tile, Source>& tiles);

    /// What the large model has said. Is used from now on, whatever is read
    void learn(const QVector<InkThorough>& said);

    /// For tests: without signals and thread. @p find gives the tiles asked for
    Result readNow(Job job, const std::function<std::map<Tile, Source>(const QVector<Tile>&)>& find = {});
    /// Forgets what was read before.
    void forget();

signals:
    void engineReady(bool available, const QString& name);
    void needs(int id, const QVector<InkText::Tile>& tiles);
    void done(const InkReader::Result& result);
    /// For the user, like that a model is being fetched
    void message(const QString& text);

private:
    struct Line;

    void setAlso(const QStringList& scripts);
    bool waitForPen() const;              ///< False: it was cancelled
    bool isCancelled() const { return m_quit || m_cancelled >= m_job.id; }
    void goOn();
    Result readPage();
    /// Empty while tiles are missing
    std::unique_ptr<Result> readTiles(QVector<Tile>& missing);
    /// The lines of some strokes that belong together
    QVector<InkLine> readBlock(const QVector<InkPieces::Stroke>& all, const QVector<int>& block, Result& result);
    /// Text of ink that was straightened, with places from its beginning
    QVector<InkWord> readSegment(const Line& line, const QVector<int>& strokes, const QByteArray& key, Result& result);
    /// With what the large model says about it, if that is known
    QVector<InkWord> readWell(const Line& line, const QVector<int>& strokes, Result& result);
    void remember(const InkText& text);
    const InkThorough* saidOfTidied(const Line& line, const QVector<int>& strokes) const;
    InkLineFinder& finderFor(const QVector<VectorStroke>& strokes);
    QString name() const;                 ///< Of what reads: a newer one reads everything again

    std::unique_ptr<OcrEngine> m_engine;
    QTimer m_idle{this};                  ///< When nothing was read for a while, the engine rests
    Job m_job;
    std::map<Tile, Container> m_loaded;   ///< Of this job
    QSet<Tile> m_absent;
    struct Finder {
        std::unique_ptr<InkLineFinder> finder;
        QSet<QString> strokes;
    };
    std::vector<Finder> m_finders;        ///< The last used first
    QCache<QByteArray, QVector<InkWord>> m_segments{4000};
    QCache<QString, InkThorough> m_said{8000};
    QCache<QByteArray, QString> m_saidOf{8000};  ///< The same by the strokes alone, for ink that was tidied
    QVector<InkThorough> m_ofLine;        ///< What was used of it for the line that is being read

    mutable QMutex m_mutex;
    mutable QWaitCondition m_wake;
    bool m_resting = false;
    std::atomic<bool> m_quit{false};
    std::atomic<int> m_cancelled{-1};     ///< All up to this one
};

Q_DECLARE_METATYPE(InkReader::Result)
