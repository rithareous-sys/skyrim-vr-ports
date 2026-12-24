# Kagura Style Armor Break (KSAB) - SKSE plugin
# Copyright (C) 2026 miyata0105
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.21)
project(KSAB VERSION 1.4.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")

# CommonLibSSE-NG v9.3.0 (https://github.com/alandtse/CommonLibVR, tag v9.3.0, commit f82241e5daabfaadace7706bea14a202a7916e9c)
# as a git submodule in extern/CommonLibSSE-NG, or pointed to with -DKSAB_COMMONLIB_DIR=<path>.
set(KSAB_COMMONLIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/extern/CommonLibSSE-NG" CACHE PATH "CommonLibSSE-NG source tree (v9.3.0)")
if(NOT EXISTS "${KSAB_COMMONLIB_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "CommonLibSSE-NG not found at ${KSAB_COMMONLIB_DIR}. Run: git submodule update --init --recursive (see BUILDING.md)")
endif()

# Keep the builder's folders out of the DLL: __FILE__ / std::source_location (used by CommonLib's logging and asserts)
# would otherwise embed absolute source paths, and the debug directory the absolute PDB path.
if(MSVC)
    foreach(_dir IN ITEMS "${KSAB_COMMONLIB_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_BINARY_DIR}" "${FETCHCONTENT_SOURCE_DIR_HDE64}" "${FETCHCONTENT_BASE_DIR}")
        if(_dir)
            get_filename_component(_abs "${_dir}" ABSOLUTE)
            file(TO_NATIVE_PATH "${_abs}/" _native)
            add_compile_options("/d1trimfile:${_native}" "/d1trimfile:${_abs}/")
        endif()
    endforeach()
    add_link_options("/PDBALTPATH:%_PDB%")
endif()

set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${KSAB_COMMONLIB_DIR}" commonlib EXCLUDE_FROM_ALL)
if(NOT COMMAND add_commonlibsse_plugin)
    include("${KSAB_COMMONLIB_DIR}/cmake/CommonLibSSE.cmake")
endif()

add_commonlibsse_plugin(${PROJECT_NAME} NAME "KSAB" AUTHOR "miyata0105" VERSION ${PROJECT_VERSION} SOURCES src/main.cpp)
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)
target_compile_options(${PROJECT_NAME} PRIVATE /Zc:preprocessor /permissive- /EHsc /utf-8 /W3)
target_compile_definitions(${PROJECT_NAME} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE KSAB_VERSION_STRING="${PROJECT_VERSION}")
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)
