# RE:CVX PC port - CMake build for Linux and macOS (gcc or clang).
# Windows keeps using build.ps1 / pc/tools/build.py (MSVC).
#
#   cmake -S . -B build -G Ninja -DRECVX_BITS=32 -DRECVX_BACKEND=gl -DCMAKE_PREFIX_PATH=<i386 SDL3 prefix>
#   cmake --build build
#
# RECVX_BITS     32 (default) or 64. The 64-bit build is NOT ready yet: see coord/AUDITORIA_64BIT.md.
# RECVX_BACKEND  gl (default) or sdlgpu: one executable per graphics backend.
# SDL3_INCLUDE_DIR  folder with SDL3/SDL.h. Without a usable SDL3 package only the object files are built (target recvx_objs).
#
# The list of source files is not repeated here: pc/tools/cmake_prep.py reads it from pc/tools/common.py (the same list the MSVC build
# uses) at configure time and also builds the case-insensitive include shim, because the decompiled sources spell headers in
# whatever case Windows let them get away with.
cmake_minimum_required(VERSION 3.16)
project(recvx C)

if(WIN32)
  message(FATAL_ERROR "On Windows use build.ps1 (MSVC). This CMake file is for Linux and macOS.")
endif()

set(RECVX_BITS 32 CACHE STRING "Pointer width of the executable: 32 or 64")
set_property(CACHE RECVX_BITS PROPERTY STRINGS 32 64)
set(RECVX_BACKEND gl CACHE STRING "Graphics backend: gl or sdlgpu")
set_property(CACHE RECVX_BACKEND PROPERTY STRINGS gl sdlgpu)
set(SDL3_INCLUDE_DIR "" CACHE PATH "Folder that contains SDL3/SDL.h (optional if find_package(SDL3) works)")

if(NOT RECVX_BITS MATCHES "^(32|64)$")
  message(FATAL_ERROR "RECVX_BITS must be 32 or 64")
endif()
if(RECVX_BITS EQUAL 64)
  message(WARNING "RECVX_BITS=64 is experimental: the game still stores addresses in 32-bit fields and will not run (coord/AUDITORIA_64BIT.md).")
endif()

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
# CMake's own Release flags are -O3 -DNDEBUG; the port is built with plain -O2 like the MSVC /O2 build.
set(CMAKE_C_FLAGS_RELEASE "-O2")

find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/pc/tools/cmake_prep.py
          --cc ${CMAKE_C_COMPILER} --bits ${RECVX_BITS} --backend ${RECVX_BACKEND} --out ${CMAKE_BINARY_DIR}
  RESULT_VARIABLE prep_result OUTPUT_VARIABLE prep_out ERROR_VARIABLE prep_err)
if(NOT prep_result EQUAL 0)
  message(FATAL_ERROR "pc/tools/cmake_prep.py failed:\n${prep_out}${prep_err}")
endif()
string(STRIP "${prep_out}" prep_out)
message(STATUS "${prep_out}")
include(${CMAKE_BINARY_DIR}/recvx_sources.cmake)

set(RECVX_SOURCES ${RECVX_GAME_SOURCES} ${RECVX_PC_SOURCES})
# pc_overlay.c draws its text with Windows GDI. A portable version is the next Linux step (B4), so it is left out here for now.
list(FILTER RECVX_SOURCES EXCLUDE REGEX "/pc_overlay\\.c$")
message(STATUS "pc_overlay.c is not built on this system yet (needs the portable overlay, step B4)")

add_library(recvx_objs OBJECT ${RECVX_SOURCES})
set_target_properties(recvx_objs PROPERTIES C_STANDARD 17 C_EXTENSIONS ON)

# What MSVC gives implicitly: wrapping signed overflow, no type-based aliasing, merged tentative definitions, SSE2 maths. Warnings are
# off like the /W3 /wd list of the MSVC build. The forced includes are explained in pc/tools/build_linux.py.
target_compile_options(recvx_objs PRIVATE
  -m${RECVX_BITS} -fno-strict-aliasing -fwrapv -fcommon -w -U_FORTIFY_SOURCE
  "SHELL:-include emmintrin.h" "SHELL:-include xmmintrin.h" "SHELL:-include mmintrin.h" "SHELL:-include pc_prefix.h")
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|i[3-6]86)$")
  target_compile_options(recvx_objs PRIVATE -msse2 -mfpmath=sse)
endif()
target_compile_definitions(recvx_objs PRIVATE TARGET_PC _FILE_OFFSET_BITS=64 _FORTIFY_SOURCE=0)
target_include_directories(recvx_objs PRIVATE ${CMAKE_BINARY_DIR}/ci_inc ${RECVX_INCLUDE_DIRS})
if(SDL3_INCLUDE_DIR)
  target_include_directories(recvx_objs PRIVATE ${SDL3_INCLUDE_DIR})
endif()

# Platform files that talk to the OS or the graphics API keep the host's own `long` (game code uses the EE's 64-bit one, pc_prefix.h).
if(RECVX_NATIVE_LONG_SOURCES)
  set_source_files_properties(${RECVX_NATIVE_LONG_SOURCES} PROPERTIES COMPILE_DEFINITIONS PC_NATIVE_LONG)
endif()

find_package(SDL3 CONFIG QUIET)
if(TARGET SDL3::SDL3)
  add_executable(recvx $<TARGET_OBJECTS:recvx_objs>)
  target_link_libraries(recvx PRIVATE SDL3::SDL3 m ${CMAKE_DL_LIBS} pthread)
  target_link_options(recvx PRIVATE -m${RECVX_BITS})
  if(NOT SDL3_INCLUDE_DIR)
    get_target_property(sdl_inc SDL3::SDL3 INTERFACE_INCLUDE_DIRECTORIES)
    if(sdl_inc)
      target_include_directories(recvx_objs PRIVATE ${sdl_inc})
    endif()
  endif()
else()
  message(STATUS "SDL3 package not found: only the object files (target recvx_objs) will be built. "
                 "Point CMAKE_PREFIX_PATH at an SDL3 build for the ${RECVX_BITS}-bit target to get the executable.")
endif()
