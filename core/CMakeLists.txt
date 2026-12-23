# SPDX-License-Identifier: GPL-3.0-only
# Nothing in this directory may depend on Qt, FFmpeg, a GPU or the network.
find_package(Threads REQUIRED)
add_library(librestory_core STATIC time/time.cpp edit/session.cpp edit/subtitles.cpp plan/plan.cpp
    project/format.cpp project/store.cpp)
target_link_libraries(librestory_core PUBLIC librestory_options Threads::Threads)
