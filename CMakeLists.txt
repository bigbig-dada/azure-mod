cmake_minimum_required(VERSION 3.16)
project(apmod VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(apmod_core STATIC
    src/ini_parser.cpp
    src/player_log.cpp
    src/mod_store.cpp
    src/mod_packages.cpp
    src/conflict_checker.cpp
    src/hash_catalog.cpp
    src/mod_files.cpp
    src/mod_index.cpp
    src/presets.cpp
    src/integrity.cpp
    src/snapshot_io.cpp
    src/dds.cpp
    src/resident.cpp
    src/character.cpp
    src/draw_matcher.cpp
)
target_include_directories(apmod_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_executable(apmod apps/apmod_cli/main.cpp apps/apmod_cli/bench.cpp)
target_link_libraries(apmod PRIVATE apmod_core)

if(MINGW)
    target_link_options(apmod PRIVATE -municode)
endif()

if(WIN32)
    target_sources(apmod_core PRIVATE
        src/unity_launch.cpp
        src/dx12_util.cpp
        src/dx12_probe.cpp
        src/dx12_skinner.cpp
        src/dx12_characters.cpp
        src/dx12_view.cpp
    )
    target_link_libraries(apmod_core PRIVATE d3d12 dxgi d3dcompiler dxguid bcrypt)
    target_sources(apmod PRIVATE apps/apmod_cli/preview.cpp apps/preview_window.cpp)
    target_include_directories(apmod PRIVATE src apps)
    target_link_libraries(apmod PRIVATE user32)
else()
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    target_link_libraries(apmod_core PRIVATE OpenSSL::Crypto)
endif()

include(CTest)
set(apmod_targets apmod_core apmod)
if(BUILD_TESTING)
    set(test_suites core dds resident character draw_matcher)
    if(WIN32)
        list(APPEND test_suites dx12 skinner)
        add_executable(test_launch tests/test_launch.cpp)
        if(MINGW)
            target_link_options(test_launch PRIVATE -municode)
        endif()
        add_dependencies(test_launch apmod)
        add_test(NAME cli_launch COMMAND test_launch)
        list(APPEND apmod_targets test_launch)
        find_package(Python3 QUIET COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            add_test(NAME cli_preview COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_preview.py $<TARGET_FILE:apmod>)
        endif()
    else()
        add_test(NAME cli_management COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli.sh $<TARGET_FILE:apmod>)
        add_test(NAME cli_bench COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_bench.sh $<TARGET_FILE:apmod>)
    endif()
    foreach(suite IN LISTS test_suites)
        add_executable(test_${suite} tests/test_${suite}.cpp)
        target_link_libraries(test_${suite} PRIVATE apmod_core)
        if(suite STREQUAL "dx12" OR suite STREQUAL "skinner")
            target_include_directories(test_${suite} PRIVATE src)
        endif()
        add_test(NAME ${suite}_unit_tests COMMAND test_${suite})
        list(APPEND apmod_targets test_${suite})
    endforeach()
endif()

foreach(tgt IN LISTS apmod_targets)
    if(MSVC)
        target_compile_options(${tgt} PRIVATE /W4 /utf-8)
    else()
        target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()
