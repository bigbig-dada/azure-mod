cmake_minimum_required(VERSION 3.16)
project(apmod VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(apmod_core STATIC
    src/ini_parser.cpp
    src/mod_store.cpp
    src/conflict_checker.cpp
    src/hash_catalog.cpp
    src/mod_index.cpp
)
target_include_directories(apmod_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_executable(apmod apps/apmod_cli/main.cpp)
target_link_libraries(apmod PRIVATE apmod_core)

foreach(tgt IN ITEMS apmod_core apmod)
    if(MSVC)
        target_compile_options(${tgt} PRIVATE /W4 /utf-8)
    else()
        target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

include(CTest)
if(BUILD_TESTING)
    add_executable(test_core tests/test_core.cpp)
    target_link_libraries(test_core PRIVATE apmod_core)
    if(MSVC)
        target_compile_options(test_core PRIVATE /W4 /utf-8)
    else()
        target_compile_options(test_core PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME core_unit_tests COMMAND test_core)
endif()
