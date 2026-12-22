#pragma once

// ============================================================================
// FrameCache - GPU resources by key, evicted least recently drawn first (R3)
// ============================================================================
// Bounded by a byte budget, never by the number of pages. What the current
// frame uses is never evicted, so a view larger than the budget overshoots it
// instead of thrashing.
// ============================================================================

#include <QtGlobal>

#include <algorithm>
#include <unordered_map>
#include <utility>
#include <vector>

template <typename Key, typename Value>
class FrameCache {
public:
    void nextFrame()
    {
        ++m_frame;
        m_used = 0;
    }

    /// The entry, marked as used in this frame; null if there is none.
    Value* find(const Key& key)
    {
        const auto it = m_entries.find(key);
        if (it == m_entries.end()) {
            return nullptr;
        }
        if (it->second.frame != m_frame) {
            it->second.frame = m_frame;
            m_used += it->second.bytes;
        }
        return &it->second.value;
    }

    Value& insert(const Key& key, Value value, qint64 bytes)
    {
        remove(key);
        m_bytes += bytes;
        m_used += bytes;
        return m_entries.emplace(key, Entry{std::move(value), bytes, m_frame}).first->second.value;
    }

    /// The entry for @p key now takes @p bytes.
    void resize(const Key& key, qint64 bytes)
    {
        const auto it = m_entries.find(key);
        if (it != m_entries.end()) {
            m_bytes += bytes - it->second.bytes;
            m_used += it->second.frame == m_frame ? bytes - it->second.bytes : 0;
            it->second.bytes = bytes;
        }
    }

    void remove(const Key& key)
    {
        const auto it = m_entries.find(key);
        if (it != m_entries.end()) {
            m_bytes -= it->second.bytes;
            m_used -= it->second.frame == m_frame ? it->second.bytes : 0;
            m_entries.erase(it);
        }
    }

    /// Drops entries until @p budget bytes are left; @p dropped sees each.
    template <typename F>
    void trim(qint64 budget, F&& dropped)
    {
        if (m_bytes <= budget) {
            return;
        }
        std::vector<std::pair<quint64, Key>> unused;
        for (const auto& [key, entry] : m_entries) {
            if (entry.frame != m_frame) {
                unused.emplace_back(entry.frame, key);
            }
        }
        std::sort(unused.begin(), unused.end());
        for (const auto& [frame, key] : unused) {
            if (m_bytes <= budget) {
                break;
            }
            dropped(m_entries.find(key)->second.value);
            remove(key);
        }
    }

    /// Drops the entries that this frame did not use and @p unwanted(key) is
    /// true for.
    template <typename F>
    void removeUnused(F&& unwanted)
    {
        for (auto it = m_entries.begin(); it != m_entries.end();) {
            if (it->second.frame != m_frame && unwanted(it->first)) {
                m_bytes -= it->second.bytes;
                it = m_entries.erase(it);
            } else {
                ++it;
            }
        }
    }

    void clear()
    {
        m_entries.clear();
        m_bytes = 0;
        m_used = 0;
    }

    qint64 bytes() const { return m_bytes; }
    /// Of the entries that this frame used so far.
    qint64 usedBytes() const { return m_used; }
    bool contains(const Key& key) const { return m_entries.count(key) > 0; }
    bool isUsed(const Key& key) const
    {
        const auto it = m_entries.find(key);
        return it != m_entries.end() && it->second.frame == m_frame;
    }
    int count() const { return int(m_entries.size()); }

private:
    struct Entry {
        Value value;
        qint64 bytes = 0;
        quint64 frame = 0;
    };
    std::unordered_map<Key, Entry> m_entries;
    qint64 m_bytes = 0;
    qint64 m_used = 0;
    quint64 m_frame = 0;
};
