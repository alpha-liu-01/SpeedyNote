#pragma once

// ============================================================================
// Thorough - "Read thoroughly": formulas, and what the quick way gets wrong
// ============================================================================
// Has the large model (ReaderFiles::large()) fetched when somebody wants it, finds out what it
// runs best on, and reads with it what was asked for: a selection, a page, a notebook.
//
// Ocr does all that has to do with notebooks. look() says which lines the model hasn't seen,
// ThoroughReader asks it, learn() tells Ocr, and the next look() puts it into the notebook.
// So there is nothing to remember: what was read is in the notebook, and who begins again
// goes on where it ended. Only the names of notebooks that were begun are kept, to go on
// by itself when there is enough power.
// ============================================================================

#include "Download.h"
#include "../core/Document.h"
#include "../ocr/ThoroughReader.h"

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QThread>
#include <QTimer>

#include <optional>

class AppState;
class DocumentViewport;
class Ocr;

class Thorough final : public QObject
{
    Q_OBJECT
    /// This device can do it, if the model is there.
    Q_PROPERTY(bool possible READ isPossible NOTIFY changed)
    /// Of the model: "away", "coming", "paused" or "here"
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(double part READ part NOTIFY changed)
    Q_PROPERTY(QString amount READ amount NOTIFY changed)      ///< "212 of 898 MB"
    Q_PROPERTY(QString size READ size CONSTANT)
    Q_PROPERTY(QString trouble READ trouble NOTIFY changed)    ///< Why it doesn't come
    Q_PROPERTY(bool mobile READ isMobile CONSTANT)             ///< There may be a network that costs money
    Q_PROPERTY(bool reading READ isReading NOTIFY progressChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString doing READ doing NOTIFY progressChanged)
    Q_PROPERTY(bool quick READ isQuick NOTIFY changed)         ///< It reads a line in less than a second

public:
    explicit Thorough(AppState* app, Ocr* ocr, QObject* parent = nullptr);
    ~Thorough() override;
    /// Goes on with what wasn't finished the last time.
    void start();
    void quit();

    // ===== The model =====

    bool isPossible() const;
    QString state() const;
    double part() const;
    QString amount() const;
    QString size() const;
    QString trouble() const { return m_trouble; }
    static bool isMobile();
    Q_INVOKABLE QString room() const;    ///< "41 GB are free here."
    Q_INVOKABLE bool hasRoom() const;
    Q_INVOKABLE QString takes() const;   ///< How long a page does
    Q_INVOKABLE QString chip() const;    ///< What it runs on, as far as that is known
    Q_INVOKABLE void fetch();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void remove();

    // ===== Reading =====

    /// What isn't here yet has to be fetched first: wantsModel(), and it is read after that
    void readSelection();
    void readPage();
    void readAll();
    /// What was read is kept.
    Q_INVOKABLE void stop();
    bool isReading() const;
    bool isQuick() const;
    /// 0 to 1, or -1: nothing that somebody waits for
    double progress() const;
    QString doing() const;

signals:
    void changed();
    void progressChanged();
    void wantsModel();
    void isHere();
    /// For the user
    void told(const QString& message);

private:
    struct Unit {
        QString page;                        ///< UUID. Empty for a canvas
        QVector<Document::TileCoord> tiles;
        QSet<QString> only;                  ///< Strokes. Empty: all
    };
    struct Run {
        enum Why { Asked, All, ByItself } why = Asked;
        QString notebook;                    ///< Its session id
        QString id;                          ///< Its own, for later
        QList<Unit> units;
        int next = 0;
        int lines = 0;                       ///< That were read
        int words = 0;
    };
    void begin(const Run& run);
    void goOn();
    void look();
    void looked(int number, const QVector<InkReader::Wanted>& wanted, int words, const QString& failure);
    void learned(const QVector<InkThorough>& said, double seconds);
    void failed(ThoroughReader::Trouble trouble, const QString& why);
    void unitIsDone();
    void interrupt();
    void giveWay();
    bool hasPower() const;
    void goOnLater();
    static void setLater(const QString& id, bool later);

    // Which chip
    enum class Chip { Unknown, Asking, Trying, Known };
    void findChip();
    void tryNext();
    void triedOne(bool worked);
    void useChip(const QString& device);
    QString chipKey() const;
    static QString program();
    static InkReader::Wanted sample(int number);

    void fetchNext();
    void cameOne(Download::Trouble trouble);

    template <typename What>
    void inReader(What what)
    {
        if (m_reader) {
            QMetaObject::invokeMethod(m_reader, std::move(what), Qt::QueuedConnection);
        }
    }

    AppState* m_app;
    Ocr* m_ocr;
    QThread m_thread;
    ThoroughReader* m_reader;                ///< Lives in m_thread and ends with it. Null after quit()

    Download m_download;
    int m_file = 0;                          ///< Which one is coming
    qint64 m_bytes = 0;                      ///< Of that
    QString m_trouble;
    QTimer m_wifi;

    QList<Run> m_runs;                       ///< The first one is being read
    std::optional<Run> m_afterModel;
    bool m_inUnit = false;
    int m_look = 0;                          ///< 0: none is on its way
    bool m_isLastLook = false;               ///< All that was asked is known to it
    QSet<QString> m_asked;                   ///< Pieces of ink, of this unit
    QSet<QString> m_open;                    ///< Of those, without an answer yet
    QElapsedTimer m_shown;                   ///< Since what was learned came into the notebook
    QTimer m_power;
    QTimer m_later;

    QPointer<DocumentViewport> m_inUse;
    QTimer m_isPenUp;
    bool m_isHidden = false;

    Chip m_chipState = Chip::Unknown;
    struct Device {
        QString name, words;
        double seconds = -1;
    };
    QList<Device> m_devices;
    int m_trying = 0, m_sample = 0;
    QTimer m_patience;
    double m_seconds = 0;                    ///< Of this session, and for how many lines
    int m_lines = 0;

    friend class ThoroughAppTests;
};
