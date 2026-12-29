cmake_minimum_required(VERSION 3.16)
project(voxcore VERSION 1.0.0 LANGUAGES CXX)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(VOXCORE_BUILD_TESTS "Build VoxCore tests" ON)
option(VOXCORE_BUILD_TOOLS "Build VoxCore command-line tools" ON)

# WORLD vocoder (Masahiro Morise, modified BSD licence; see third_party/world/LICENSE.txt)
add_library(world STATIC
    third_party/world/src/cheaptrick.cpp
    third_party/world/src/common.cpp
    third_party/world/src/d4c.cpp
    third_party/world/src/dio.cpp
    third_party/world/src/fft.cpp
    third_party/world/src/matlabfunctions.cpp
    third_party/world/src/stonemask.cpp
    third_party/world/src/synthesis.cpp
)
target_include_directories(world PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/world/src)

add_library(voxcore STATIC
    src/phonemes.cpp
    src/g2p.cpp
    src/compiler.cpp
    src/synthesizer.cpp
    src/engine.cpp
    src/unitbank.cpp
    src/wav_io.cpp
    src/take_cache.cpp
    src/lem_synth.cpp
    src/lem_engine.cpp
    src/lem_live.cpp
)
target_include_directories(voxcore PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_compile_features(voxcore PUBLIC cxx_std_17)
target_link_libraries(voxcore PRIVATE world)
if (UNIX AND NOT APPLE)
    target_link_libraries(voxcore PUBLIC atomic)
endif()
if (MSVC)
    target_compile_options(voxcore PRIVATE /W4 /permissive-)
else()
    target_compile_options(voxcore PRIVATE -Wall -Wextra -Wpedantic)
endif()
target_compile_definitions(voxcore PUBLIC
    VOXCORE_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
)

if (VOXCORE_BUILD_TOOLS)
    add_executable(vox_render tools/vox_render.cpp)
    target_link_libraries(vox_render PRIVATE voxcore)
    add_executable(lem_render tools/lem_render.cpp)
    target_link_libraries(lem_render PRIVATE voxcore)
endif()

if (VOXCORE_BUILD_TESTS)
    enable_testing()
    function(voxcore_add_test name)
        add_executable(${name} tests/${name}.cpp)
        target_link_libraries(${name} PRIVATE voxcore)
        if (NOT MSVC)
            target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic)
        endif()
        add_test(NAME ${name} COMMAND ${name})
    endfunction()
    voxcore_add_test(test_compiler)
    voxcore_add_test(test_synth)
    voxcore_add_test(test_longform)
    voxcore_add_test(test_lem)
    voxcore_add_test(test_engine)
    voxcore_add_test(test_transport)
endif()
