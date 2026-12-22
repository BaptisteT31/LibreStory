# SPDX-License-Identifier: GPL-3.0-only
foreach(name time edit plan runtime)
    add_executable(test_${name} core/${name}.cpp)
    target_link_libraries(test_${name} PRIVATE librestory_core)
    add_test(NAME core.${name} COMMAND test_${name})
    set_tests_properties(core.${name} PROPERTIES TIMEOUT 60)
endforeach()

find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
add_test(NAME core.oracle COMMAND ${Python3_EXECUTABLE} -B
    ${CMAKE_CURRENT_SOURCE_DIR}/core/oracle.py $<TARGET_FILE:librestory-headless>)
add_test(NAME repository.layers COMMAND ${Python3_EXECUTABLE} -B
    ${CMAKE_SOURCE_DIR}/scripts/check_layers.py $<TARGET_FILE:librestory-headless>)
add_test(NAME repository.files COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_SOURCE_DIR}/scripts/check_repository.py)
set_tests_properties(core.oracle repository.layers repository.files PROPERTIES TIMEOUT 120)
