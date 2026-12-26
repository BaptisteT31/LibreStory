# SPDX-License-Identifier: GPL-3.0-only
find_package(Qt6 6.8 REQUIRED COMPONENTS LinguistTools Quick QuickControls2)
set(CMAKE_AUTOMOC ON)

# A library, so that tests drive the same objects as the application.
add_library(librestory_desktop STATIC curve.cpp curve.hpp editor.cpp editor.hpp exporter.cpp exporter.hpp histogram.cpp histogram.hpp languages.cpp languages.hpp player.cpp player.hpp
    preview.cpp preview.hpp renderer.cpp renderer.hpp speech.cpp speech.hpp thumbnails.cpp thumbnails.hpp timeline.cpp timeline.hpp
    waveforms.cpp waveforms.hpp)
target_link_libraries(librestory_desktop PUBLIC librestory_platform librestory_media_client librestory_speech_client Qt6::Quick)
target_compile_definitions(librestory_desktop PUBLIC QT_NO_KEYWORDS)
# Each file in this folder is a language, see scripts/translations.py.
file(GLOB translations CONFIGURE_DEPENDS languages/librestory_*.ts)
qt_add_lrelease(TS_FILES ${translations} QM_FILES_OUTPUT_VARIABLE compiled)
qt_add_resources(librestory_desktop languages PREFIX /languages BASE ${CMAKE_CURRENT_BINARY_DIR} FILES ${compiled})

add_executable(librestory WIN32 main.cpp)
add_dependencies(librestory librestory-media)
if(TARGET librestory-speech)
    add_dependencies(librestory librestory-speech)
endif()
target_link_libraries(librestory PRIVATE librestory_desktop Qt6::QuickControls2)
qt_add_resources(librestory qml PREFIX / FILES ClipPanel.qml Icon.qml Main.qml SpeechDialog.qml Tool.qml)
