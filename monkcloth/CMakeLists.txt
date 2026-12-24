# Monk Cloth Armor VR - SKSE plugin for Skyrim VR
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.21)
project(MonkClothArmorVR VERSION 1.0.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")

set(MC_COMMONLIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../extern/CommonLibSSE-NG" CACHE PATH "CommonLibSSE-NG source tree (v9.3.0)")
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${MC_COMMONLIB_DIR}" commonlib EXCLUDE_FROM_ALL)
if(NOT COMMAND add_commonlibsse_plugin)
    include("${MC_COMMONLIB_DIR}/cmake/CommonLibSSE.cmake")
endif()

add_commonlibsse_plugin(${PROJECT_NAME} NAME "MonkClothArmorVR" AUTHOR "rithareous-sys" VERSION ${PROJECT_VERSION}
    SOURCES src/main.cpp res/version.rc)
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)
target_compile_options(${PROJECT_NAME} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/Zc:preprocessor /permissive- /EHsc /utf-8 /W3>)
target_compile_definitions(${PROJECT_NAME} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:WIN32_LEAN_AND_MEAN;NOMINMAX;UNICODE;_UNICODE>)
target_precompile_headers(${PROJECT_NAME} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/src/PCH.h>)
