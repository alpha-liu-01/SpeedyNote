#pragma once

// ============================================================================
// BenchReader - an engine that reads nothing, but takes as long as a real one
// ============================================================================
// SPEEDYNOTE_BENCH_READ=150 (ms of work for each line): everything that is written during the
// benchmark is read at once. So it shows what that costs the pen, on every device the same.
// SPEEDYNOTE_BENCH_READ=real: the same with the engine of the app
// SPEEDYNOTE_BENCH_LARGE="program;text model;picture model[;device[;threads]]": the large model
// reads lines without an end, and is held while the pen is in use, as the app does it
// ============================================================================

#include "../ocr/OcrEngine.h"
#include "../strokes/VectorStroke.h"

#include <QElapsedTimer>

#include <atomic>
#include <cmath>

class BenchReader final : public OcrEngine {
public:
    static int costMs() { return qEnvironmentVariableIntValue("SPEEDYNOTE_BENCH_READ"); }
    static bool isOn() { return costMs() > 0 || qgetenv("SPEEDYNOTE_BENCH_READ") == "real"; }
    static inline std::atomic<int> lines{0};

    QString engineId() const override { return QStringLiteral("bench"); }
    bool isAvailable() const override { return true; }
    QStringList availableLanguages() const override { return {}; }
    void setLanguage(const QString&) override {}
    QString language() const override { return {}; }
    void addStrokes(const QVector<VectorStroke>& strokes) override
    {
        for (const VectorStroke& stroke : strokes) {
            m_box |= stroke.boundingBox;
        }
    }
    void removeStrokes(const QVector<QString>&) override {}
    void clearStrokes() override { m_box = {}; }
    QVector<Result> analyze() override
    {
        QElapsedTimer time;
        time.start();
        double sum = 0;
        while (time.elapsed() < costMs()) {
            for (int i = 1; i < 20000; ++i) {
                sum += std::sqrt(double(i));
            }
        }
        ++lines;
        Result result;
        result.text = sum > 0 ? QStringLiteral("line") : QString();
        result.boundingRect = m_box;
        return {result};
    }

private:
    QRectF m_box;
};
