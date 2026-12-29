cmake_minimum_required(VERSION 3.25)
project(EuroFriendLem VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Keep local build paths out of release binaries: VSTGUI/SDK assertions embed
# __FILE__ (absolute paths passed by CMake) into the binary. GCC/Clang accept
# -ffile-prefix-map, which also remaps __FILE__ (-fmacro-prefix-map) and debug
# info. Applied to this directory and inherited by all subdirectories.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    get_filename_component(_ef_source_root "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
    add_compile_options(
        "-ffile-prefix-map=${_ef_source_root}=/build/EuroFriendLem"
        "-ffile-prefix-map=${CMAKE_BINARY_DIR}=/build/EuroFriendLem-build"
    )
endif()

set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VSTGUI_SUPPORT ON CACHE BOOL "" FORCE)
set(SMTG_ENABLE_WAYLAND_SUPPORT OFF CACHE BOOL "" FORCE)
set(VSTGUI_STANDALONE OFF CACHE BOOL "" FORCE)
set(VSTGUI_STANDALONE_EXAMPLES OFF CACHE BOOL "" FORCE)
set(VSTGUI_UISCRIPTING OFF CACHE BOOL "" FORCE)
# The plug-in draws its UI directly; the XML parser (Expat) is not used.
set(VSTGUI_ENABLE_XMLPARSER OFF CACHE BOOL "" FORCE)

# VSTGUI's standalone target cannot be configured with MinGW (the SDK forces
# it ON). For Windows cross-builds add VSTGUI manually with only the library
# and support targets needed by the plug-in.
if(MINGW)
    set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
    set(VSTGUI_TOOLS OFF CACHE BOOL "" FORCE)
    set(VSTGUI_DISABLE_UNITTESTS 1 CACHE STRING "" FORCE)
endif()

# Cross-building the Windows package from Linux: do not create host links or
# try to execute the Windows validator while configuring/building.
if(CMAKE_CROSSCOMPILING)
    set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
    set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)
    set(SMTG_CREATE_MODULE_INFO OFF CACHE BOOL "" FORCE)
endif()

# VSTGUI's CMake configures its standalone (non-plug-in) target on Linux and
# asks pkg-config for gtkmm-3.0/atkmm-1.6 even though the plug-in never links
# or builds it. If their -dev packages are missing, provide stub .pc files so
# the unused target can configure; manual CMake configure needs no special env.
if(UNIX AND NOT APPLE)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(EF_GTKMM3 QUIET gtkmm-3.0)
    pkg_check_modules(EF_ATKMM QUIET atkmm-1.6)
    if(NOT EF_GTKMM3_FOUND OR NOT EF_ATKMM_FOUND)
        set(EF_FAKEPC "${CMAKE_CURRENT_BINARY_DIR}/fakepc")
        file(MAKE_DIRECTORY "${EF_FAKEPC}")
        foreach(_mod gtkmm-3.0 atkmm-1.6)
            string(REPLACE "." "_" _var "${_mod}")
            string(TOUPPER "${_var}" _var)
            if(NOT EF_${_var}_FOUND)
                file(WRITE "${EF_FAKEPC}/${_mod}.pc"
                    "prefix=/usr\nexec_prefix=\${prefix}\nlibdir=\${exec_prefix}/lib/x86_64-linux-gnu\nincludedir=\${prefix}/include\nName: ${_mod}\nDescription: stub for unused VSTGUI standalone target\nVersion: 3.24.0\nLibs:\nCflags:\n")
            endif()
        endforeach()
        set(ENV{PKG_CONFIG_PATH} "${EF_FAKEPC}:$ENV{PKG_CONFIG_PATH}")
        message(STATUS "gtkmm/atkmm development files not found: using stub pkg-config files for unused VSTGUI standalone target")
    endif()
endif()

set(public_sdk_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/vst3sdk/public.sdk)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../third_party/vst3sdk
                 ${CMAKE_CURRENT_BINARY_DIR}/vst3sdk EXCLUDE_FROM_ALL)

if(MINGW)
    set(_vstgui_root ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/vst3sdk/vstgui4)
    add_subdirectory(${_vstgui_root} ${CMAKE_CURRENT_BINARY_DIR}/VSTGUI.build EXCLUDE_FROM_ALL)
    add_library(vstgui_support STATIC
        ${_vstgui_root}/vstgui/plugin-bindings/vst3groupcontroller.cpp
        ${_vstgui_root}/vstgui/plugin-bindings/vst3groupcontroller.h
        ${_vstgui_root}/vstgui/plugin-bindings/vst3padcontroller.cpp
        ${_vstgui_root}/vstgui/plugin-bindings/vst3padcontroller.h
        ${_vstgui_root}/vstgui/plugin-bindings/vst3editor.cpp
        ${_vstgui_root}/vstgui/plugin-bindings/vst3editor.h
        ${public_sdk_SOURCE_DIR}/source/vst/vstguieditor.cpp
        ${public_sdk_SOURCE_DIR}/source/vst/vstguieditor.h)
    target_compile_features(vstgui_support PUBLIC cxx_std_17)
    target_compile_definitions(vstgui_support PUBLIC VSTGUI_ENABLE_DEPRECATED_METHODS=1)
    target_link_libraries(vstgui_support PUBLIC base vstgui vstgui_uidescription)
    target_include_directories(vstgui_support PUBLIC ${_vstgui_root})
    target_compile_options(vstgui PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/cmake/mingw_vstgui_compat.h)
endif()

set(VOXCORE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(VOXCORE_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/.. ${CMAKE_CURRENT_BINARY_DIR}/voxcore EXCLUDE_FROM_ALL)

# Lem runtime assets: use a local folder when given (EUROFRIEND_ASSETS_DIR or
# VOXCORE_ASSETS/lem), otherwise download the release archive once into the
# user cache and verify its SHA-256 (see cmake/FetchLemAssets.cmake).
set(EUROFRIEND_ASSETS_DIR "" CACHE PATH "Local Lem asset folder (units_phascogale.vxb + phascogale_wavs)")
set(EUROFRIEND_ASSETS_CACHE_DIR "" CACHE PATH "Cache folder for downloaded Lem assets (default: ~/.cache/eurofriend/lem)")
set(EUROFRIEND_ASSETS_URL "" CACHE STRING "Override URL of the Lem assets zip archive")
set(EUROFRIEND_ASSETS_SHA256 "" CACHE STRING "Override SHA-256 of the Lem assets zip archive")
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/FetchLemAssets.cmake)
eurofriend_resolve_lem_assets(EUROFRIEND_LEM_ASSETS_DIR)
option(EUROFRIEND_BUNDLE_TAKES "Copy the source WAV takes into the VST3 bundle (self-contained package)" ON)

set(plugin_sources
    source/plugin.cpp
    source/plugin.h
    source/editor.cpp
    source/editor.h
    source/presets.cpp
    source/presets.h
    source/entry.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/vst3sdk/public.sdk/source/vst/vstsinglecomponenteffect.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/vst3sdk/public.sdk/source/main/moduleinit.cpp
)

smtg_add_vst3plugin(EuroFriendLem ${plugin_sources})
# The SDK only arranges the Windows bundle output path for multi-config
# generators; MinGW/Ninja is single-config, so place the module explicitly.
if(MINGW AND NOT CMAKE_CONFIGURATION_TYPES)
    get_target_property(_ef_pkg EuroFriendLem SMTG_PLUGIN_PACKAGE_NAME)
    get_target_property(_ef_arch EuroFriendLem SMTG_WIN_ARCHITECTURE_NAME)
    string(TOUPPER "${CMAKE_BUILD_TYPE}" _ef_cfg)
    set(_ef_pkg_path "${CMAKE_BINARY_DIR}/VST3/${CMAKE_BUILD_TYPE}/${_ef_pkg}")
    set_target_properties(EuroFriendLem PROPERTIES
        "LIBRARY_OUTPUT_DIRECTORY_${_ef_cfg}" "${_ef_pkg_path}/Contents/${_ef_arch}"
        SMTG_PLUGIN_PACKAGE_PATH "${_ef_pkg_path}")
endif()
smtg_target_configure_version_file(EuroFriendLem)
smtg_target_add_library_main(EuroFriendLem)
target_compile_features(EuroFriendLem PUBLIC cxx_std_17)
target_include_directories(EuroFriendLem PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/source ${CMAKE_CURRENT_SOURCE_DIR}/../include)
target_link_libraries(EuroFriendLem PRIVATE sdk vstgui_support voxcore)
if (UNIX AND NOT APPLE)
    target_link_libraries(EuroFriendLem PRIVATE atomic dl)
endif()
if (WIN32)
    target_link_libraries(voxcore PUBLIC atomic)
    target_link_libraries(vstgui PUBLIC
        d2d1 dwrite shlwapi imm32 opengl32 d3d11 dwmapi dcomp winmm)
endif()

# Stage assets inside Contents/Resources/assets. The plug-in searches this
# folder first; dev builds without WAVs (EUROFRIEND_BUNDLE_TAKES=OFF) fall
# back to EUROFRIEND_ASSETS or VOXCORE_ASSETS.
add_custom_command(TARGET EuroFriendLem POST_BUILD
    COMMAND ${CMAKE_COMMAND}
        -DASSETS_DIR=$<TARGET_FILE_DIR:EuroFriendLem>/../Resources/assets
        -DASSET_SRC=${EUROFRIEND_LEM_ASSETS_DIR}
        -DDICT_SRC=${CMAKE_CURRENT_SOURCE_DIR}/../data/cmudict.dict
        -DPRESET_SRC=${CMAKE_CURRENT_SOURCE_DIR}/presets
        -DBUNDLE_TAKES=${EUROFRIEND_BUNDLE_TAKES}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/BundleAssets.cmake
    COMMENT "Staging EuroFriend Lem assets in the VST3 bundle"
    VERBATIM)
