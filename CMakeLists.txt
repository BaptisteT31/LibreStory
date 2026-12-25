# SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.25)
project(LibreStory VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The core relies on 128-bit integers and checked arithmetic builtins.
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    message(FATAL_ERROR "LibreStory needs GCC 13 or Clang 17, or newer")
endif()

option(LIBRESTORY_DESKTOP "Build the desktop editor. Needs Qt 6.8 and the media engine" OFF)

add_library(librestory_options INTERFACE)
target_include_directories(librestory_options INTERFACE ${CMAKE_SOURCE_DIR})
target_compile_options(librestory_options INTERFACE
    -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)

target_compile_definitions(librestory_options INTERFACE $<$<CONFIG:Debug>:_GLIBCXX_ASSERTIONS>)
if(NOT LIBRESTORY_DESKTOP)
    # Checked containers have another layout, which Qt's own types do not share.
    target_compile_definitions(librestory_options INTERFACE $<$<CONFIG:Debug>:_GLIBCXX_DEBUG>)
endif()

add_subdirectory(core)
add_subdirectory(platform)

option(LIBRESTORY_MEDIA "Build the media engine. Needs scripts/build_ffmpeg.sh first" OFF)
if(LIBRESTORY_DESKTOP)
    set(LIBRESTORY_MEDIA ON) # the window imports and shows media
endif()
if(LIBRESTORY_MEDIA)
    add_subdirectory(engine)
    add_subdirectory(workers/media)
    add_subdirectory(workers/speech)
endif()

add_subdirectory(apps/headless)

if(LIBRESTORY_DESKTOP)
    add_subdirectory(apps/desktop)
endif()

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
