#pragma once

// ============================================================================
// LargePicture - lines of handwriting, drawn for the large model
// ============================================================================
// The time depends on the size of the picture, and little else. Up to six lines below each
// other share one, each level and with small letters of the same height: that takes less
// than half as long as one by one, and the lines help each other. What can't be read for
// sure that way gets a picture of its own, with larger letters.
// ============================================================================

#include "LinePicture.h"

#include <cstdint>
#include <vector>

struct LargePicture {
    static constexpr int kMostLines = 6;
    static constexpr double kTogether = 14, kAlone = 20;  ///< How high small letters are, in pixels
    static constexpr int kPatch = 28;                     ///< The model looks at squares of this size

    int width = 0, height = 0;    ///< In steps of kPatch
    std::vector<uint8_t> gray;    ///< Row by row, 255: paper

    /// Each line has to be level. Those that are empty leave no gap
    static LargePicture of(const std::vector<std::vector<LinePicture::Stroke>>& lines, double letters);
};
