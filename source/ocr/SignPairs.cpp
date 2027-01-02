#include "SignPairs.h"

#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>

std::unique_ptr<SignPairs> SignPairs::make(const unsigned char* data, size_t size)
{
    constexpr size_t kHead = 12;
    if (!data || size < kHead || std::memcmp(data, "SNP1", 4) != 0) {
        return nullptr;
    }
    const size_t signs = qFromLittleEndian<quint32>(data + 4), pairs = qFromLittleEndian<quint32>(data + 8);
    if (signs == 0 || signs > 0xffff || pairs > (1u << 24) || size != kHead + signs * 7 + pairs * 3) {
        return nullptr;
    }
    std::unique_ptr<SignPairs> all(new SignPairs);
    const unsigned char* at = data + kHead;
    for (size_t i = 0; i < signs; ++i, at += 2) {
        all->m_signs.push_back(qFromLittleEndian<quint16>(at));
    }
    for (size_t i = 0; i < signs; ++i, at += 4) {
        all->m_begins.push_back(qFromLittleEndian<quint32>(at));
    }
    all->m_begins.push_back(uint32_t(pairs));
    all->m_rare.assign(at, at + signs);
    at += signs;
    for (size_t i = 0; i < pairs; ++i, at += 2) {
        all->m_second.push_back(qFromLittleEndian<quint16>(at));
    }
    all->m_rareAfter.assign(at, at + pairs);
    const bool isGood = std::is_sorted(all->m_signs.begin(), all->m_signs.end()) && std::is_sorted(all->m_begins.begin(), all->m_begins.end());
    return isGood ? std::move(all) : nullptr;
}

int SignPairs::find(char16_t sign) const
{
    const auto it = std::lower_bound(m_signs.begin(), m_signs.end(), sign);
    return it != m_signs.end() && *it == sign ? int(it - m_signs.begin()) : -1;
}

double SignPairs::usual(char16_t sign) const
{
    constexpr double kNever = -18;
    const int at = find(sign);
    return at < 0 ? kNever : -0.25 * m_rare[size_t(at)];
}

double SignPairs::usual(char16_t sign, char16_t after) const
{
    constexpr double kPair = 0.98;
    double share = (1 - kPair) * std::exp(usual(sign));
    if (const int row = find(after); row >= 0) {
        const auto begin = m_second.begin() + m_begins[size_t(row)], end = m_second.begin() + m_begins[size_t(row) + 1];
        if (const auto it = std::lower_bound(begin, end, sign); it != end && *it == sign) {
            share += kPair * std::exp(-0.25 * m_rareAfter[size_t(it - m_second.begin())]);
        }
    }
    return std::log(share);
}
