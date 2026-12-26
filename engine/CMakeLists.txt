# SPDX-License-Identifier: GPL-3.0-only
set(FFMPEG_ROOT "${CMAKE_SOURCE_DIR}/build/vendor/ffmpeg" CACHE PATH "FFmpeg made by scripts/build_ffmpeg.sh")
if(NOT EXISTS "${FFMPEG_ROOT}/lib/libavcodec.a")
    message(FATAL_ERROR "No FFmpeg with static libraries in ${FFMPEG_ROOT}. Run scripts/build_ffmpeg.sh first")
endif()
add_library(FFmpeg::libraries INTERFACE IMPORTED GLOBAL)
target_include_directories(FFmpeg::libraries INTERFACE "${FFMPEG_ROOT}/include")
# Programs that run in an AppContainer cannot load DLLs from the folders of the
# user. They set LIBRESTORY_STATIC and contain the libraries.
set(static "$<BOOL:$<TARGET_PROPERTY:LIBRESTORY_STATIC>>")
foreach(name avformat avcodec swscale swresample avutil)
    target_link_libraries(FFmpeg::libraries INTERFACE
        "$<IF:${static},${FFMPEG_ROOT}/lib/lib${name}.a,${FFMPEG_ROOT}/lib/lib${name}.dll.a>")
endforeach()
target_link_libraries(FFmpeg::libraries INTERFACE "$<${static}:mfuuid;ole32;strmiids;uuid;bcrypt;user32>")

# FFmpeg types stay inside the source files of this library.
add_library(librestory_media STATIC media/media.cpp media/audio.cpp media/convert.cpp media/tone.cpp media/gpu.cpp media/still.cpp media/writer.cpp audio/loudness.cpp audio/low_cut.cpp audio/denoiser.cpp audio/equalizer.cpp audio/ducker.cpp audio/leveler.cpp audio/stretcher.cpp audio/reverb.cpp audio/mixer.cpp video/compose.cpp video/rows.cpp video/grade.cpp video/cube.cpp)
target_link_libraries(librestory_media PUBLIC librestory_core PRIVATE FFmpeg::libraries d3dcompiler ole32 windowscodecs)
