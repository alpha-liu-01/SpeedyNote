#pragma once

// ============================================================================
// SignPairs - which Chinese sign usually follows which
// ============================================================================
// The network takes 鸡 for 鸣 now and then, but hardly anybody writes 鸣蛋. 200,000 pairs,
// from a file (tools/words/pairs.py). Usable on any thread after it was made.
// ============================================================================

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

class SignPairs
{
public:
    /// None if it isn't such a file, or a broken one. The bytes needn't stay.
    static std::unique_ptr<SignPairs> make(const unsigned char* data, size_t size);

    /// How often a sign is written, natural logarithm of its share
    double usual(char16_t sign) const;
    /// The same after another sign
    double usual(char16_t sign, char16_t after) const;

private:
    SignPairs() = default;
    int find(char16_t sign) const;

    std::vector<char16_t> m_signs, m_second;
    std::vector<uint32_t> m_begins;
    std::vector<uint8_t> m_rare, m_rareAfter;
};
