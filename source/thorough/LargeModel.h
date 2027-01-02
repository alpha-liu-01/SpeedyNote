#pragma once

// ============================================================================
// LargeModel - a picture of handwriting in, text with formulas out
// ============================================================================
// PaddleOCR-VL, calculated by llama.cpp. It knows nothing of SpeedyNote and nothing of Qt:
// on most systems it is in a program of its own (Main.cpp), so that the app and the
// notebook are safe if it crashes or the system takes its memory away. Where an app can't
// start programs, it is a part of the app.
// ============================================================================

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class LargeModel
{
public:
    struct Files {
        std::string text, pictures;      ///< The two parts of the model
    };
    struct Device {
        std::string name, description;
        bool isProcessor = false;
        size_t freeMemory = 0;
    };
    struct Picture {
        int width = 0, height = 0;       ///< Best in steps of 28
        std::vector<uint8_t> gray;       ///< Row by row, 255: paper
    };
    struct Piece {
        std::string text;                ///< May end within a character
        float sure = 1;                  ///< 0 to 1
    };
    struct Answer {
        std::vector<Piece> pieces;
        std::string failure;
        bool isWhole = false;            ///< It came to an end by itself. Otherwise it was stopped, too long, or repeated itself
        double msPicture = 0, msText = 0;
    };

    LargeModel();
    ~LargeModel();

    /// Those that could be used, the best first. The processor is always the last.
    static std::vector<Device> devices();

    /// @p device: its name. Empty: the processor
    bool load(const Files& files, const std::string& device, int threads, std::string& failure);
    /// @p stop: from another thread. Answers as soon as it can
    Answer read(const Picture& picture, int longest, const std::atomic<bool>& stop);

private:
    struct Parts;
    std::unique_ptr<Parts> m;
};
