// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstddef>
#include <list>
#include <map>
#include <memory>
#include <mutex>

namespace librestory {

// Byte-bounded cache of immutable values. A lease keeps its value alive, and its
// bytes stay counted until the last lease ends. A value that would exceed the
// bound is refused, never silently kept.
template <class Key, class Value>
class LeaseCache {
public:
    using Lease = std::shared_ptr<const Value>;

    explicit LeaseCache(std::size_t limit) : limit_(limit) {}

    Lease find(const Key& key) {
        std::lock_guard lock(mutex_);
        const auto found = index_.find(key);
        if (found == index_.end()) return {};
        entries_.splice(entries_.begin(), entries_, found->second);
        return found->second->value;
    }

    // Returns the cached value, which is the earlier one if the key exists.
    Lease insert(const Key& key, Value value, std::size_t bytes) {
        std::lock_guard lock(mutex_);
        if (const auto found = index_.find(key); found != index_.end()) return found->second->value;
        if (bytes > limit_) return {};
        for (auto entry = entries_.end(); used_ > limit_ - bytes && entry != entries_.begin();) {
            --entry;
            if (entry->value.use_count() > 1) continue; // leased
            used_ -= entry->bytes;
            index_.erase(entry->key);
            entry = entries_.erase(entry);
        }
        if (used_ > limit_ - bytes) return {};
        entries_.push_front({key, std::make_shared<const Value>(std::move(value)), bytes});
        index_.emplace(key, entries_.begin());
        used_ += bytes;
        return entries_.front().value;
    }

    std::size_t bytes() const {
        std::lock_guard lock(mutex_);
        return used_;
    }

private:
    struct Entry {
        Key key;
        Lease value;
        std::size_t bytes;
    };
    mutable std::mutex mutex_;
    const std::size_t limit_;
    std::size_t used_ = 0;
    std::list<Entry> entries_; // most recent first
    std::map<Key, typename std::list<Entry>::iterator> index_;
};

} // namespace librestory
