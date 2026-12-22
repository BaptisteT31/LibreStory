# SPDX-License-Identifier: GPL-3.0-only
add_executable(librestory-headless main.cpp)
target_link_libraries(librestory-headless PRIVATE librestory_core)
if(MINGW)
    # Runs from any folder without the compiler's libraries.
    target_link_options(librestory-headless PRIVATE -static)
endif()
