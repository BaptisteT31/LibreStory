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

add_library(librestory_options INTERFACE)
target_include_directories(librestory_options INTERFACE ${CMAKE_SOURCE_DIR})
target_compile_options(librestory_options INTERFACE
    -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)

add_subdirectory(core)
add_subdirectory(platform)
add_subdirectory(apps/headless)

option(LIBRESTORY_DESKTOP "Build the desktop editor. Needs Qt 6.8" OFF)
if(LIBRESTORY_DESKTOP)
    add_subdirectory(apps/desktop)
endif()

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
