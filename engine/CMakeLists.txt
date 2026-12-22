# SPDX-License-Identifier: GPL-3.0-only
set(FFMPEG_ROOT "${CMAKE_SOURCE_DIR}/build/vendor/ffmpeg" CACHE PATH "FFmpeg made by scripts/build_ffmpeg.sh")
if(NOT EXISTS "${FFMPEG_ROOT}/include/libavcodec/avcodec.h")
    message(FATAL_ERROR "No FFmpeg in ${FFMPEG_ROOT}. Run scripts/build_ffmpeg.sh first")
endif()
add_library(FFmpeg::libraries INTERFACE IMPORTED GLOBAL)
target_include_directories(FFmpeg::libraries INTERFACE "${FFMPEG_ROOT}/include")
foreach(name avformat avcodec swscale avutil)
    target_link_libraries(FFmpeg::libraries INTERFACE "${FFMPEG_ROOT}/lib/lib${name}.dll.a")
endforeach()

# FFmpeg types stay inside the source files of this library.
add_library(librestory_media STATIC media/media.cpp media/audio.cpp media/convert.cpp media/writer.cpp audio/mixer.cpp video/compose.cpp)
target_link_libraries(librestory_media PUBLIC librestory_core PRIVATE FFmpeg::libraries)
