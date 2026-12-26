# SPDX-License-Identifier: GPL-3.0-only
find_package(Qt6 6.8 REQUIRED COMPONENTS Quick QuickControls2)
set(CMAKE_AUTOMOC ON)

# A library, so that tests drive the same objects as the application.
add_library(librestory_desktop STATIC editor.cpp editor.hpp exporter.cpp exporter.hpp histogram.cpp histogram.hpp player.cpp player.hpp
    preview.cpp preview.hpp renderer.cpp renderer.hpp speech.cpp speech.hpp thumbnails.cpp thumbnails.hpp timeline.cpp timeline.hpp
    waveforms.cpp waveforms.hpp)
target_link_libraries(librestory_desktop PUBLIC librestory_platform librestory_media_client librestory_speech_client Qt6::Quick)
target_compile_definitions(librestory_desktop PUBLIC QT_NO_KEYWORDS)

add_executable(librestory WIN32 main.cpp)
add_dependencies(librestory librestory-media)
if(TARGET librestory-speech)
    add_dependencies(librestory librestory-speech)
endif()
target_link_libraries(librestory PRIVATE librestory_desktop Qt6::QuickControls2)
qt_add_resources(librestory qml PREFIX / FILES ClipPanel.qml Icon.qml Main.qml SpeechDialog.qml Tool.qml)
