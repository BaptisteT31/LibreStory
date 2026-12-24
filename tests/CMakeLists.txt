# SPDX-License-Identifier: GPL-3.0-only
foreach(name time edit plan runtime subtitles)
    add_executable(test_${name} core/${name}.cpp)
    target_link_libraries(test_${name} PRIVATE librestory_core)
    add_test(NAME core.${name} COMMAND test_${name})
    set_tests_properties(core.${name} PROPERTIES TIMEOUT 60)
endforeach()

add_executable(test_store project/store.cpp)
target_link_libraries(test_store PRIVATE librestory_platform)
add_test(NAME project.store COMMAND test_store)
add_executable(store_worker project/worker.cpp)
target_link_libraries(store_worker PRIVATE librestory_platform)
if(MINGW)
    target_link_options(store_worker PRIVATE -static)
endif()

add_executable(test_sound platform/sound.cpp)
target_link_libraries(test_sound PRIVATE librestory_platform)
add_test(NAME platform.sound COMMAND test_sound)
set_tests_properties(platform.sound PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)

if(LIBRESTORY_MEDIA)
    add_executable(test_media media/media.cpp media/fixture.cpp)
    target_link_libraries(test_media PRIVATE librestory_media FFmpeg::libraries)
    add_test(NAME media.reader COMMAND test_media)
    add_executable(test_audio media/audio.cpp media/fixture.cpp)
    target_link_libraries(test_audio PRIVATE librestory_media FFmpeg::libraries)
    add_test(NAME media.audio COMMAND test_audio)
    add_executable(test_mixer media/mixer.cpp media/fixture.cpp)
    target_link_libraries(test_mixer PRIVATE librestory_media FFmpeg::libraries)
    add_test(NAME media.mixer COMMAND test_mixer)
    add_executable(test_loudness media/loudness.cpp)
    target_link_libraries(test_loudness PRIVATE librestory_media)
    add_test(NAME media.loudness COMMAND test_loudness)
    add_executable(test_writer media/writer.cpp)
    target_link_libraries(test_writer PRIVATE librestory_media)
    add_test(NAME media.writer COMMAND test_writer)
    add_executable(test_compose video/compose.cpp)
    target_link_libraries(test_compose PRIVATE librestory_media)
    add_test(NAME video.compose COMMAND test_compose)
    add_executable(faulty_worker workers/faulty.cpp)
    target_link_libraries(faulty_worker PRIVATE librestory_media_server ws2_32)
    target_link_options(faulty_worker PRIVATE -static)
    set_target_properties(faulty_worker PROPERTIES LIBRESTORY_STATIC ON)
    add_executable(test_worker workers/client.cpp workers/mark.cpp media/fixture.cpp)
    target_link_libraries(test_worker PRIVATE librestory_media_client librestory_platform FFmpeg::libraries)
    add_test(NAME media.worker COMMAND test_worker $<TARGET_FILE:librestory-media> $<TARGET_FILE:faulty_worker>)
    find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
    add_test(NAME media.codecs COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/media/codecs.py $<TARGET_FILE:test_media>
        $<TARGET_FILE:test_audio>)
    set_tests_properties(video.compose media.loudness media.writer media.reader media.audio media.mixer media.worker media.codecs PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${FFMPEG_ROOT}/bin")
endif()

if(LIBRESTORY_DESKTOP)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    add_executable(test_desktop desktop/desktop.cpp workers/mark.cpp media/fixture.cpp)
    target_link_libraries(test_desktop PRIVATE librestory_desktop FFmpeg::libraries Qt6::Test)
    target_compile_definitions(test_desktop PRIVATE MAIN_QML="${CMAKE_SOURCE_DIR}/apps/desktop/Main.qml"
        MEDIA_PROGRAM="$<TARGET_FILE:faulty_worker>")
    add_test(NAME desktop.editor COMMAND test_desktop)
    set_tests_properties(desktop.editor PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QPA_FONTDIR=C:/Windows/Fonts"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;PATH=path_list_prepend:${FFMPEG_ROOT}/bin")
endif()

find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
add_test(NAME core.oracle COMMAND ${Python3_EXECUTABLE} -B
    ${CMAKE_CURRENT_SOURCE_DIR}/core/oracle.py $<TARGET_FILE:librestory-headless>)
add_test(NAME project.kill COMMAND ${Python3_EXECUTABLE} -B
    ${CMAKE_CURRENT_SOURCE_DIR}/project/kill.py $<TARGET_FILE:store_worker>)
add_test(NAME repository.layers COMMAND ${Python3_EXECUTABLE} -B
    ${CMAKE_SOURCE_DIR}/scripts/check_layers.py $<TARGET_FILE:librestory-headless>)
add_test(NAME repository.files COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/scripts/check_repository.py)
set_tests_properties(core.oracle project.store project.kill repository.layers repository.files PROPERTIES TIMEOUT 300)
