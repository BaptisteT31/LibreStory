# SPDX-License-Identifier: GPL-3.0-only
add_library(librestory_exchange STATIC exchange.cpp)
target_link_libraries(librestory_exchange PUBLIC librestory_core)
add_library(librestory_media_client STATIC client.cpp)
target_link_libraries(librestory_media_client PUBLIC librestory_media PRIVATE librestory_exchange)
add_library(librestory_media_server STATIC serve.cpp)
target_link_libraries(librestory_media_server PUBLIC librestory_media librestory_platform)
# Next to the editor, which starts it.
add_executable(librestory-media main.cpp)
target_link_libraries(librestory-media PRIVATE librestory_media_server)
target_link_options(librestory-media PRIVATE -static)
set_target_properties(librestory-media PROPERTIES LIBRESTORY_STATIC ON RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/apps/desktop")
