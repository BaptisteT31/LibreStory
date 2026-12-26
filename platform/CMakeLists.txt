# SPDX-License-Identifier: GPL-3.0-only
if(NOT WIN32)
    message(FATAL_ERROR "Only the Windows platform layer exists so far")
endif()
add_library(librestory_platform STATIC windows/activity.cpp windows/files.cpp windows/sound_output.cpp windows/service.cpp)
target_link_libraries(librestory_platform PUBLIC librestory_core PRIVATE winmm avrt userenv ole32)
target_compile_definitions(librestory_platform PRIVATE UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
