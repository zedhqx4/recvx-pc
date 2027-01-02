# Cross toolchain used by the SDL3 dependency build.
# The final game executable is also built with the same i686-w64-mingw32 GCC.
if(NOT CMAKE_SYSTEM_NAME)
    set(CMAKE_SYSTEM_NAME Windows)
endif()
set(CMAKE_SYSTEM_PROCESSOR i686)

find_program(CMAKE_C_COMPILER NAMES i686-w64-mingw32-gcc REQUIRED)
find_program(CMAKE_CXX_COMPILER NAMES i686-w64-mingw32-g++ REQUIRED)
find_program(CMAKE_RC_COMPILER NAMES i686-w64-mingw32-windres windres REQUIRED)

# Keep SDL3 on the same CPU baseline as recvx. CPU-specific builds use separate directories.
if(DEFINED ENV{RECVX_MINGW_CFLAGS})
    set(CMAKE_C_FLAGS_INIT "$ENV{RECVX_MINGW_CFLAGS}")
    set(CMAKE_CXX_FLAGS_INIT "$ENV{RECVX_MINGW_CFLAGS}")
endif()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
