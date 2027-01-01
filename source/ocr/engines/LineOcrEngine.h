#pragma once

// ============================================================================
// LineOcrEngine - our own engine, the same on every system
// ============================================================================
// What LineReader says, in the form of OcrEngine. It needs no network, no language has to
// be chosen, and nothing is downloaded.
// ============================================================================

#include "../LineReader.h"
#include "../OcrEngine.h"
#include "../../strokes/VectorStroke.h"

class LineOcrEngine : public OcrEngine
{
public:
    QString engineId() const override { return QStringLiteral("speedynote"); }
    bool isAvailable() const override { return true; }
    /// None to choose from: it reads Latin letters, Chinese and Japanese in one line
    QStringList availableLanguages() const override { return {}; }
    void setLanguage(const QString&) override {}
    QString language() const override { return {}; }
    bool providesConfidence() const override { return true; }

    void addStrokes(const QVector<VectorStroke>& strokes) override { m_strokes += strokes; }
    void removeStrokes(const QVector<QString>& strokeIds) override;
    void clearStrokes() override { m_strokes.clear(); }
    QVector<Result> analyze() override;
    void setPause(std::function<bool()> pause) override { m_reader.setPause(std::move(pause)); }
    void rest() override { m_reader.unload(); }

private:
    Result read(const QVector<int>& strokes);

    QVector<VectorStroke> m_strokes;
    LineReader m_reader;
};
