#pragma once

// ============================================================================
// LineOcrEngine - our own engine, the same on every system
// ============================================================================
// What LineReader says, in the form of OcrEngine. It needs no network, and no language has
// to be chosen. Further scripts can be added (setAlso).
// ============================================================================

#include "../LineReader.h"
#include "../OcrEngine.h"
#include "../../strokes/VectorStroke.h"

class LineOcrEngine : public OcrEngine
{
public:
    /// With the further scripts behind it, see InkText::isOutdated()
    QString engineId() const override { return (QStringList(QStringLiteral("speedynote")) + m_also).join(QLatin1Char(' ')); }
    bool isAvailable() const override { return true; }
    /// None to choose from: it reads Latin letters, Chinese and Japanese in one line
    QStringList availableLanguages() const override { return {}; }
    void setLanguage(const QString&) override {}
    QString language() const override { return {}; }
    void setAlso(const QStringList& scripts) override;
    QStringList broken() const override;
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
    QStringList m_also;  ///< Those whose file is there
    LineReader m_reader;
};
