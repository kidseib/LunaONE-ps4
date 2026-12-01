# SPDX-License-Identifier: GPL-3.0-only
set(CMAKE_SYSTEM_NAME FreeBSD)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(LUNAONE_PS4 TRUE)

set(OO_PS4_TOOLCHAIN "$ENV{OO_PS4_TOOLCHAIN}" CACHE PATH "OpenOrbis SDK directory")
set(LUNAONE_PS4_DEPENDENCIES "" CACHE STRING "Staging directories for PS4 dependencies")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES
    OO_PS4_TOOLCHAIN LUNAONE_PS4_DEPENDENCIES CMAKE_C_COMPILER CMAKE_CXX_COMPILER CMAKE_LINKER)

if(NOT EXISTS "${OO_PS4_TOOLCHAIN}/link.x" OR
   NOT EXISTS "${OO_PS4_TOOLCHAIN}/lib/crt1.o")
    message(FATAL_ERROR "Set OO_PS4_TOOLCHAIN to the OpenOrbis SDK directory")
endif()

if(NOT CMAKE_C_COMPILER)
    find_program(CMAKE_C_COMPILER NAMES clang-18 clang REQUIRED)
endif()
if(NOT CMAKE_CXX_COMPILER)
    find_program(CMAKE_CXX_COMPILER NAMES clang++-18 clang++ REQUIRED)
endif()
if(NOT CMAKE_LINKER)
    find_program(CMAKE_LINKER NAMES ld.lld-18 ld.lld REQUIRED)
endif()

set(CMAKE_C_COMPILER_TARGET x86_64-unknown-freebsd12)
set(CMAKE_CXX_COMPILER_TARGET x86_64-unknown-freebsd12)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# Every translation unit of the build (app, shared core and the separately
# built HTTPS/video dependencies) is forced through the ABI correction first:
# OpenOrbis 0.5.4 declares a 32-bit mode_t, so its struct stat is eight bytes
# wider than the 120-byte structure the PS4 kernel fills in. See the header.
get_filename_component(_ps4_project_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(_ps4_abi "${_ps4_project_root}/app/ps4/ps4_abi.h")
set(_ps4_flags "-fPIC -nostdlibinc -D_GNU_SOURCE -D__ORBIS__ -include \"${_ps4_abi}\"")
set(CMAKE_C_FLAGS_INIT "${_ps4_flags} -fshort-wchar -isystem \"${OO_PS4_TOOLCHAIN}/include\"")
set(CMAKE_CXX_FLAGS_INIT "${_ps4_flags} -nostdinc++ -isystem \"${OO_PS4_TOOLCHAIN}/include/c++/v1\" -isystem \"${OO_PS4_TOOLCHAIN}/include\"")
set(_ps4_link "<CMAKE_LINKER> -m elf_x86_64 -pie --script \"${OO_PS4_TOOLCHAIN}/link.x\" -L\"${OO_PS4_TOOLCHAIN}/lib\" <LINK_FLAGS> <OBJECTS> -o <TARGET>")
set(CMAKE_C_LINK_EXECUTABLE "${_ps4_link} --start-group <LINK_LIBRARIES> -lc -lkernel -lSceNet --end-group \"${OO_PS4_TOOLCHAIN}/lib/crt1.o\"")
set(CMAKE_CXX_LINK_EXECUTABLE "${_ps4_link} --start-group <LINK_LIBRARIES> -lc++ -lc++abi -lc -lkernel -lSceNet --end-group \"${OO_PS4_TOOLCHAIN}/lib/crt1.o\"")

set(CMAKE_FIND_ROOT_PATH "${OO_PS4_TOOLCHAIN}")
if(LUNAONE_PS4_DEPENDENCIES)
    list(PREPEND CMAKE_FIND_ROOT_PATH "${LUNAONE_PS4_DEPENDENCIES}")
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
