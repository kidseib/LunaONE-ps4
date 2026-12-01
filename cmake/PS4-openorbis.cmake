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

# OpenOrbis 0.5.4 declares the pthread attribute types with a 32-bit
# `unsigned __attr`, while libkernel hands them pointer-sized opaque state.
# A four-byte mutex or condition attribute therefore overlaps whatever follows
# it in the caller's frame. The same class of bug as the 32-bit mode_t in
# struct stat (see app/ps4/ps4_abi.h), and the same correction PSBox applies in
# its toolchain file (RafaelNGP/psbox-cloud-gaming, GPL-3.0-or-later). The edit
# is idempotent and only touches declarations that still have the old shape.
if(EXISTS "${OO_PS4_TOOLCHAIN}/include/bits/alltypes.h")
    file(READ "${OO_PS4_TOOLCHAIN}/include/bits/alltypes.h" _ps4_alltypes)
    set(_ps4_abi_types "pthread_mutexattr_t;pthread_condattr_t;pthread_barrierattr_t")
    set(_ps4_abi_changed FALSE)
    foreach(_ps4_type IN LISTS _ps4_abi_types)
        if(_ps4_alltypes MATCHES "unsigned __attr; } ${_ps4_type};")
            string(REPLACE "typedef struct { unsigned __attr; } ${_ps4_type};"
                           "typedef struct { void *__attr; } ${_ps4_type};"
                           _ps4_alltypes "${_ps4_alltypes}")
            set(_ps4_abi_changed TRUE)
        endif()
    endforeach()
    if(_ps4_alltypes MATCHES "unsigned __attr\\[2\\]; } pthread_rwlockattr_t;")
        string(REPLACE "typedef struct { unsigned __attr[2]; } pthread_rwlockattr_t;"
                       "typedef struct { void *__attr; } pthread_rwlockattr_t;"
                       _ps4_alltypes "${_ps4_alltypes}")
        set(_ps4_abi_changed TRUE)
    endif()
    if(_ps4_abi_changed)
        file(WRITE "${OO_PS4_TOOLCHAIN}/include/bits/alltypes.h" "${_ps4_alltypes}")
        message(STATUS "PS4 ABI: corrected pthread attribute types in alltypes.h")
    endif()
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
# --wrap=pthread_create routes every default-attribute thread through the 1 MB
# stack wrapper in app/ps4/dns.c (PSBox's PS4 finding). CMake runs ld.lld
# directly, so the option is spelled for the linker, not for a compiler driver.
set(_ps4_link "<CMAKE_LINKER> -m elf_x86_64 -pie --script \"${OO_PS4_TOOLCHAIN}/link.x\" -L\"${OO_PS4_TOOLCHAIN}/lib\" --wrap=pthread_create <LINK_FLAGS> <OBJECTS> -o <TARGET>")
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

# The PS4 executable is created later in CMakeLists.txt. Deferred until the
# top-level directory has finished, this adds the media sources and, when the
# SDK ships it, links libSceVideodec2 so the hardware H.264 decoder is compiled
# in. Without the library the same source builds the software-only path.
function(_lunaone_ps4_media_sources)
    if(NOT TARGET lunaone_ps4)
        return()
    endif()
    set(_ps4_app "${CMAKE_CURRENT_LIST_DIR}/../app/src/stream")
    target_sources(lunaone_ps4 PRIVATE "${_ps4_app}/VideoDecoder.cpp" "${_ps4_app}/Ps4VideoDecoder.cpp")
    find_library(LUNAONE_PS4_VIDEODEC2 NAMES SceVideodec2)
    if(LUNAONE_PS4_VIDEODEC2)
        target_compile_definitions(lunaone_ps4 PRIVATE LUNAONE_PS4_VIDEODEC2=1)
        target_link_libraries(lunaone_ps4 PRIVATE "${LUNAONE_PS4_VIDEODEC2}")
    else()
        message(STATUS "PS4: libSceVideodec2 not found; hardware H.264 decoder disabled")
    endif()
endfunction()
cmake_language(DEFER CALL _lunaone_ps4_media_sources)
