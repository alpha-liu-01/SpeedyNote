#pragma once

// ============================================================================
// InkLines - Which strokes are one line of writing?
// ============================================================================
// A small trained network looks at the strokes themselves, not at a picture: the
// place, size and shape of each one and of its neighbours. For each pair of
// neighbours it says whether they are on the same line and in the same word, and
// for each stroke whether it is writing, math, a ruling (underline, frame, table)
// or a drawing. Pairs are then joined, the likely ones first.
//
// - Nothing has to be set, and no grid or paper is needed. Columns, slopes, notes at
//   the edge and corrections made later are all the same to it.
// - The order of writing is a hint, never a condition.
// - The same strokes give the same lines, in whatever order they are added, and the
//   same bits on every processor: only + - * / and roots are used.
// - After a change only the surroundings are looked at again, and the result is the
//   same as from the beginning.
//
// Only the C++ library is used here. The network is trained with this very code
// (tools/inklines), so that both see the same.
// ============================================================================

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

class InkLines {
public:
    struct Point { double x, y; };

    enum Kind : uint8_t { Writing, Math, Ruling, Drawing };

    struct Word {
        std::vector<int> strokes;  ///< in the order of writing
    };
    struct Line {
        Kind kind = Writing;
        std::vector<int> strokes;  ///< in the order of writing
        std::vector<Word> words;   ///< along the line, from left to right. Only for writing and math
        double slope = 0;          ///< down for each step to the right
        double x = 0, y = 0;       ///< a point in the middle of the line
        double height = 0;         ///< of the ink, if the slope is taken out
    };

    /// The weights of the network. They can be shared by any number of InkLines
    class Model {
    public:
        static std::shared_ptr<const Model> read(const void* data, size_t bytes);
        struct Weights;
        ~Model();
        const Weights& weights() const { return *m_weights; }
    private:
        Model();
        std::unique_ptr<Weights> m_weights;
    };

    explicit InkLines(std::shared_ptr<const Model> model);
    ~InkLines();
    InkLines(const InkLines&) = delete;
    InkLines& operator=(const InkLines&) = delete;

    /// `order`: when it was written, in any unit that grows. Gives the number of the
    /// stroke, or -1 if it has no usable point
    int add(const Point* points, size_t count, double order);
    void remove(int stroke);
    void clear();
    size_t size() const;

    /// Up to date with all that was added and removed. Every stroke is in exactly one line
    const std::vector<Line>& lines();

    /// How many strokes the network had to look at for the last answer
    size_t lastWork() const;
    /// Of everything that the network said, to the last bit
    uint64_t fingerprint() const;

    // ---- for training and tests
    static constexpr int NodeValues = 24, EdgeValues = 12, MaxNeighbours = 20;
    /// The neighbours of a stroke and what the network is told about them
    int features(int stroke, float* node, int* neighbours, float* edges);

private:
    struct Private;
    std::unique_ptr<Private> d;
};
