// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <mutex>
#include <new>
#include <utility>

namespace librestory {

// Keeps the last large blocks that were freed, and hands them out again for the
// same size. The system clears new memory page by page, which for a 4K picture
// takes several times longer than filling it.
class Recycler {
public:
    static constexpr std::size_t smallest = std::size_t{1} << 20;  // others are left to the heap
    static constexpr std::size_t largest = std::size_t{40} << 20;  // a little more than a 4K picture
    static constexpr std::size_t kept = 4;

    static void* take(std::size_t bytes) {
        if (bytes >= smallest && bytes <= largest) {
            Recycler& all = instance();
            const std::lock_guard lock(all.mutex_);
            for (auto& block : all.blocks_)
                if (block.bytes == bytes) return std::exchange(block, {}).memory;
        }
        return ::operator new(bytes);
    }
    static void give(void* memory, std::size_t bytes) noexcept {
        if (bytes >= smallest && bytes <= largest) {
            Recycler& all = instance();
            const std::lock_guard lock(all.mutex_);
            // An empty place, or the one of the block that was kept first.
            Block* place = std::find_if(all.blocks_.begin(), all.blocks_.end(), [](const Block& block) { return !block.memory; });
            if (place == all.blocks_.end()) place = &all.blocks_[all.next_++ % kept];
            memory = std::exchange(*place, {memory, bytes}).memory;
        }
        ::operator delete(memory);
    }

private:
    struct Block {
        void* memory = nullptr;
        std::size_t bytes = 0;
    };
    // Never destroyed, because other static objects may free memory later.
    static Recycler& instance() {
        static Recycler& all = *new Recycler;
        return all;
    }

    std::mutex mutex_;
    std::array<Block, kept> blocks_;
    std::size_t next_ = 0;
};

// For a std::vector of large and short-lived values.
template <class T>
struct Recycled {
    using value_type = T;
    Recycled() = default;
    template <class U>
    Recycled(const Recycled<U>&) noexcept {}
    T* allocate(std::size_t count) {
        if (count > static_cast<std::size_t>(-1) / sizeof(T)) throw std::bad_array_new_length();
        return static_cast<T*>(Recycler::take(count * sizeof(T)));
    }
    void deallocate(T* memory, std::size_t count) noexcept { Recycler::give(memory, count * sizeof(T)); }
    bool operator==(const Recycled&) const = default;
};

} // namespace librestory
