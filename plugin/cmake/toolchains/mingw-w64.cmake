# Cross-compile the Windows x64 VST3 from Linux with MinGW-w64.
# Usage:
#   cmake -S plugin -B build_win -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=plugin/cmake/toolchains/mingw-w64.cmake \
#     -DCMAKE_BUILD_TYPE=Release
# Override the compiler names with -DMINGW_CXX=... if your distro names them
# without the -posix suffix.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if(NOT DEFINED MINGW_PREFIX)
    set(MINGW_PREFIX "x86_64-w64-mingw32-")
endif()
if(NOT DEFINED MINGW_CXX)
    set(MINGW_CXX "${MINGW_PREFIX}g++-posix")
endif()
if(NOT DEFINED MINGW_C)
    set(MINGW_C "${MINGW_PREFIX}gcc-posix")
endif()
set(CMAKE_C_COMPILER "${MINGW_C}")
set(CMAKE_CXX_COMPILER "${MINGW_CXX}")
set(CMAKE_RC_COMPILER "${MINGW_PREFIX}windres")
set(CMAKE_AR "${MINGW_PREFIX}ar")
set(CMAKE_RANLIB "${MINGW_PREFIX}ranlib")

# Use the cross toolchain and the MinGW sysroot, not host Linux libraries.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
# Use VSTGUI's embedded Expat sources instead of host Linux libexpat.
set(CMAKE_DISABLE_FIND_PACKAGE_EXPAT TRUE)

# Keep the plug-in self-contained for the installer.
set(_mingw_compat "${CMAKE_CURRENT_LIST_DIR}/../mingw_compat.h")
set(_mingw_shims "${CMAKE_CURRENT_LIST_DIR}/../mingw_shims")
set(CMAKE_CXX_FLAGS_INIT "-static-libgcc -static-libstdc++ -static -DUNICODE -D_UNICODE -DVSTGUI_WIN32_CUSTOMFONT_SUPPORT=0 -I${_mingw_shims} -include ${_mingw_compat}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-static")
