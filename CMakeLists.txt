// SPDX-License-Identifier: GPL-3.0-only
cmake_minimum_required(VERSION 3.21)

# LunaONE started as LunaNX (https://github.com/kazar-root/LunaNX).
# Original code is GPL-3.0; this port keeps the same licence and provenance.
project(LunaONE VERSION 0.4.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(LUNAONE_VERSION "alpha.6" CACHE STRING "Version label shown by the application")

option(LUNACORE_BUILD_LINUX_APP "Build the Linux desktop application" ON)
option(LUNACORE_BUILD_PS4 "Build the PS4 application" OFF)
option(LUNACORE_BUILD_WEBRTC "Build the embedded WebRTC stack" ON)
option(BUILD_TESTING "Build the host test suite" ON)

if(LUNACORE_BUILD_PS4)
    set(BUILD_TESTING OFF)
endif()

set(_lunaone_compiler_is_orbis FALSE)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    if(CMAKE_CXX_COMPILER_TARGET MATCHES "orbis" OR
       CMAKE_SYSTEM_NAME MATCHES "Orbis")
        set(_lunaone_compiler_is_orbis TRUE)
    endif()
endif()
if(_lunaone_compiler_is_orbis)
    set(LUNACORE_BUILD_PS4 ON)
endif()

if(LUNACORE_BUILD_PS4)
    add_compile_definitions(LUNAONE_PS4
        LUNAONE_PS4_BUILD="${LUNAONE_VERSION}")
    add_compile_options(-D__ORBIS__)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/lunaone-version.txt "${LUNAONE_VERSION}\n")

if(LUNACORE_BUILD_PS4)
    include(cmake/LunaCorePS4Dependencies.cmake)
endif()

include(cmake/LunaCoreThirdParty.cmake)

add_subdirectory(app)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
