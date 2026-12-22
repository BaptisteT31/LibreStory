// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdio>
#include <cstdlib>

// Stays active in release builds, unlike assert.
#define CHECK(condition)                                                              \
    do {                                                                              \
        if (!(condition)) {                                                           \
            std::fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #condition); \
            std::exit(1);                                                             \
        }                                                                             \
    } while (false)

#define CHECK_THROWS(expression, type)   \
    do {                                 \
        bool thrown = false;             \
        try {                            \
            (void)(expression);          \
        } catch (const type&) {          \
            thrown = true;               \
        }                                \
        CHECK(thrown && #expression);    \
    } while (false)
