#include "OcrEngine.h"

#include "engines/LineOcrEngine.h"

#ifdef SPEEDYNOTE_BENCH
#include "../bench/BenchReader.h"
#endif

std::unique_ptr<OcrEngine> OcrEngine::create()
{
#ifdef SPEEDYNOTE_BENCH
    if (BenchReader::costMs() > 0) {
        return std::make_unique<BenchReader>();
    }
#endif
    if (qgetenv("SPEEDYNOTE_OCR") == "none") {  // for tests and for finding mistakes
        return nullptr;
    }
    return std::make_unique<LineOcrEngine>();
}
