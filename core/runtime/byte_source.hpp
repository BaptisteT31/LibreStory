// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>

namespace librestory {

// The bytes of an open file. Safe to use from several threads.
class ByteSource {
public:
    virtual ~ByteSource() = default;
    // Negative if it is not known.
    virtual std::int64_t size() = 0;
    // Bytes read, zero at the end, or negative after an error.
    virtual int read(std::int64_t position, void* data, int size) = 0;
};

} // namespace librestory
