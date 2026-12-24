cmake_minimum_required(VERSION 3.21)

project(HolsterThrowables VERSION 2.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

find_package(CommonLibSSE CONFIG REQUIRED)

# Holster Throwables: molotovs, caltrops and a single-use sentry drawn from VRIK holsters into the off hand
# and thrown with HIGGS. Source in holsterthrowables/.
add_commonlibsse_plugin(HolsterThrowables
    NAME "HolsterThrowables"
    VERSION 2.2.0
    AUTHOR "rithareous-sys"
    SOURCES
        holsterthrowables/src/main.cpp
        holsterthrowables/src/Win.cpp
)
target_include_directories(HolsterThrowables PRIVATE holsterthrowables/src)
target_precompile_headers(HolsterThrowables PRIVATE holsterthrowables/src/PCH.h)
set_source_files_properties(holsterthrowables/src/Win.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
