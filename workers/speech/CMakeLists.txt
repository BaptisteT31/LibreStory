# SPDX-License-Identifier: GPL-3.0-only
add_library(librestory_speech_client STATIC client.cpp)
target_link_libraries(librestory_speech_client PUBLIC librestory_core PRIVATE librestory_exchange)

# Optional. Without it, the editor says that it cannot hear speech.
set(SPEECH_ROOT "${CMAKE_SOURCE_DIR}/build/vendor/speech/install" CACHE PATH "whisper.cpp made by scripts/build_speech.sh")
if(NOT EXISTS "${SPEECH_ROOT}/lib/libparakeet.a")
    message(STATUS "No subtitles from speech. They need scripts/build_speech.sh")
    return()
endif()
add_executable(librestory-speech main.cpp)
target_include_directories(librestory-speech SYSTEM PRIVATE "${SPEECH_ROOT}/include")
target_link_libraries(librestory-speech PRIVATE librestory_platform)
foreach(name parakeet ggml ggml-cpu ggml-base)
    target_link_libraries(librestory-speech PRIVATE "${SPEECH_ROOT}/lib/lib${name}.a")
endforeach()
target_link_options(librestory-speech PRIVATE -static)
set_target_properties(librestory-speech PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/apps/desktop")
