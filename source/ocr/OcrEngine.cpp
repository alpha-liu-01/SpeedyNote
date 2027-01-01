#include "OcrEngine.h"

#include "engines/LineOcrEngine.h"

#ifdef SPEEDYNOTE_HAS_WINDOWS_INK
#include "engines/WindowsInkOcrEngine.h"
#endif

#ifdef SPEEDYNOTE_HAS_VISION_OCR
#include "engines/VisionOcrEngine.h"
#endif

#ifdef SPEEDYNOTE_BENCH
#include "../bench/BenchReader.h"
#endif

std::unique_ptr<OcrEngine> OcrEngine::createBest()
{
#ifdef SPEEDYNOTE_BENCH
    if (BenchReader::costMs() > 0) {
        return std::make_unique<BenchReader>();
    }
#endif
    const QByteArray wanted = qgetenv("SPEEDYNOTE_OCR");
    if (wanted == "none") {
        return nullptr;
    }
    if (wanted != "system") {
        return std::make_unique<LineOcrEngine>();
    }
#ifdef SPEEDYNOTE_HAS_WINDOWS_INK
    {
        auto engine = std::make_unique<WindowsInkOcrEngine>();
        if (engine->isAvailable())
            return engine;
    }
#endif
#ifdef SPEEDYNOTE_HAS_VISION_OCR
    {
        auto engine = std::make_unique<VisionOcrEngine>();
        if (engine->isAvailable())
            return engine;
    }
#endif
    return nullptr;
}
