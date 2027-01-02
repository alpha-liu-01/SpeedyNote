#pragma once

// ============================================================================
// OcrEngine - What reads the handwriting
// ============================================================================
// Gets strokes and gives text. There is one, the same on every system (engines/LineOcrEngine),
// and some for tests.
// ============================================================================

#include <QString>
#include <QStringList>
#include <QVector>
#include <QRectF>
#include <functional>
#include <memory>
#include <utility>

class VectorStroke;

class OcrEngine {
public:
    virtual ~OcrEngine() = default;

    // Optional status hook: something for the user. Called on the reader's thread.
    using StatusCallback = std::function<void(const QString&)>;
    void setStatusCallback(StatusCallback cb) { m_statusCallback = std::move(cb); }

    virtual QString engineId() const = 0;

    virtual bool isAvailable() const = 0;

    /// Further scripts to read, of ReaderFiles
    virtual void setAlso(const QStringList&) {}
    /// Those of them whose file is damaged
    virtual QStringList broken() const { return {}; }
    /// Whether Result::confidence carries a real recognition score. Default
    /// false: an engine has to opt in, because the confidence UI is worse than
    /// useless when every result reports the same number.
    virtual bool providesConfidence() const { return false; }

    virtual void addStrokes(const QVector<VectorStroke>& strokes) = 0;
    virtual void clearStrokes() = 0;
    /// All strokes are one line of writing, the engine isn't to look for lines itself
    void setOneLine(bool on) { m_oneLine = on; }

    struct Result {
        QString text;
        QRectF boundingRect;
        float confidence = 0.0f;
        QVector<QString> sourceStrokeIds;

        struct WordSegment {
            QString text;
            QRectF boundingRect;
            // Optional per-character geometry. When populated, the invariant
            // charBoundingBoxes.size() == text.length() holds (mirrors
            // PdfTextBox). Empty when the engine cannot provide char geometry;
            // consumers then fall back to boundingRect.
            QVector<QRectF> charBoundingBoxes;
            float sure = -1;     ///< 0 to 1. Less: only known for all of it (confidence)
            QStringList others;  ///< What else it may be, the likeliest first
        };
        QVector<WordSegment> wordSegments;
    };

    virtual QVector<Result> analyze() = 0;

    /// Asked every now and then while a line is read, which can take a second: it may wait for
    /// the pen there. False: the line isn't wanted any more, and analyze() gives nothing
    virtual void setPause(std::function<bool()>) {}

    /// Nothing has been read for a while: gives back what takes much memory
    virtual void rest() {}

    /// What went wrong since the last call, or empty. A page without text is no
    /// failure; with one, what analyze() gave is incomplete and must not replace
    /// what was read earlier.
    QString takeFailure() { return std::exchange(m_failure, {}); }
    bool hasFailed() const { return !m_failure.isEmpty(); }

    static std::unique_ptr<OcrEngine> create();

protected:
    /// Forward a user-facing status message if a callback is installed.
    void reportStatus(const QString& message) const {
        if (m_statusCallback)
            m_statusCallback(message);
    }

    void setFailure(const QString& message) { m_failure = message; }

    bool m_oneLine = false;

private:
    StatusCallback m_statusCallback;
    QString m_failure;
};
