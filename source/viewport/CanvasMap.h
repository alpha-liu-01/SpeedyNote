#pragma once

// ============================================================================
// CanvasMap - a canvas from far away (beta1 8.2)
// ============================================================================
// Zoomed out further than the tiles in view may be loaded, the canvas is drawn from
// small pictures. Each covers a square of 1, 4, 16, 64... tiles, whichever is about as
// large on the screen as the picture is. So the number of pictures in view has a limit,
// however large the canvas is.
//
// They are made in threads of their own. A tile that isn't loaded is read there and
// doesn't get into the document's memory. A picture of four smaller ones that are there
// already is made from those. While one is missing, larger or smaller ones stand in.
// ============================================================================

#include "../core/Document.h"
#include "../library/PagePicture.h"
#include "CanvasScene.h"

#include <QColor>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QRectF>
#include <QThreadPool>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>

class CanvasMap final : public QObject {
public:
    using TileCoord = Document::TileCoord;

    /// What all pictures have in common. With another one they are made again.
    struct Look {
        QColor paper;          ///< Where there is nothing, as it is shown
        DarkMode mode;
        struct Layer {
            QString id;
            qreal opacity = 1.0;
            bool shown = true;
            bool operator==(const Layer& o) const { return id == o.id && opacity == o.opacity && shown == o.shown; }
        };
        QVector<Layer> layers;  ///< From the lowest; those behind the end are shown
        bool operator==(const Look& o) const { return paper == o.paper && mode == o.mode && layers == o.layers; }
    };

    /// @p changed: there is something new to show
    explicit CanvasMap(std::function<void()> changed);
    ~CanvasMap() override;

    /// Null: none, and no file of the one before is being read when this returns.
    void setDocument(Document* document);
    /// Something on it is another one now.
    void tileChanged(TileCoord coord);

    /// What @p view (document units) shows at @p scale device pixels for each unit.
    /// False while a picture of it is missing, not up to date or not yet MapScene::Piece::settled.
    bool show(CanvasScene& scene, const QRectF& view, qreal scale, const Look& look);
    /// Near again: what the pictures from before have of a tile, until it has been read.
    void showTile(CanvasScene& scene, TileCoord tile) const;

    // ----- For tests -----
    int kept() const { return int(m_pieces.size()); }
    int tilesDrawn() const { return m_tilesDrawn; }
    static constexpr int kSide = 512;      ///< Pixels of a picture
    static constexpr int kMostKept = 64;   ///< Unless more are in view
    /// While the view moves, the GPU canvas takes three frames for each new picture. So one
    /// is settled after a few, and all that came at once have been uploaded after some more.
    static constexpr int kSettledFrames = 4, kUploadFrames = 60;

private:
    struct Key {
        int level = 0, x = 0, y = 0;
        bool operator==(const Key& o) const { return level == o.level && x == o.x && y == o.y; }
        friend size_t qHash(const Key& k, size_t seed = 0) { return qHashMulti(seed, k.level, k.x, k.y); }
        Key above() const { return {level + 1, x >> 1, y >> 1}; }
        QRectF rect() const;
    };
    struct Piece {
        QPixmap picture;             ///< May lack something, or be of before a change
        QImage work;                 ///< Being made: without the tiles that are left
        QVector<TileCoord> left;
        bool whole = false;          ///< The picture has all, as it is now
        bool making = false;
        quint64 version = 0;         ///< Counts the changes
        quint64 seen = 0;            ///< The frame that showed it last
        quint64 made = 0;            ///< In which frame
    };
    struct Job;

    void listTiles(int level);
    void makeNext();
    void begin(const Key& key, Piece& piece);
    void made(const Key& key, quint64 version, quint64 round, const QImage& work, int tiles);
    void trim(qsizetype inView);
    /// Its picture, which is in use then
    Piece* picture(const Key& key) const;
    /// The part of @p key's picture that shows @p of, which lies in it
    MapScene::Piece partOf(const Key& key, const Key& of) const;
    /// Finer ones that show what is on @p key. False if some of it is on none.
    bool finer(const Key& key, const QVector<TileCoord>& tiles, int levels, QVector<Key>& out) const;

    std::function<void()> m_changed;
    Document* m_document = nullptr;
    Look m_look;
    PagePicture::Make m_make;        ///< Tiles from their files, with m_look's layers
    QHash<Key, std::shared_ptr<Piece>> m_pieces;
    QVector<Key> m_wanted;           ///< In view and not whole, best first
    quint64 m_frame = 0;
    quint64 m_round = 0;             ///< Answers from before setDocument() don't count
    int m_running = 0;
    int m_tilesDrawn = 0;

    /// Which tiles are seen in a square of that level, also those that only reach into it
    int m_listedLevel = -1;
    quint64 m_listedVersion = 0;
    QHash<TileCoord, QVector<TileCoord>> m_listed;
    /// How far those reached that reach into others. Now it may be less.
    QHash<TileCoord, TileReach::Span> m_reached;

    QThreadPool m_threads;
    std::shared_ptr<std::atomic_bool> m_stop;

    friend class NotebookPageTests;
    friend class ToolControllerTests;
    friend class GpuHostTests;
};
