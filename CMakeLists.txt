cmake_minimum_required(VERSION 3.21)

project(LeftHandedTorch VERSION 6.9.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

find_package(CommonLibSSE CONFIG REQUIRED)

# LeftHandedTorch: a torch held in the off hand with HIGGS (never equipped) beside a crossbow.
# Source in lefthandedtorch/.
add_commonlibsse_plugin(LeftHandedTorch
    NAME "LeftHandedTorch"
    VERSION 6.9.0
    AUTHOR "rithareous-sys"
    SOURCES
        lefthandedtorch/src/main.cpp
        lefthandedtorch/src/Win.cpp
        lefthandedtorch/res/version.rc
)
target_include_directories(LeftHandedTorch PRIVATE lefthandedtorch/src)
target_precompile_headers(LeftHandedTorch PRIVATE lefthandedtorch/src/PCH.h)
set_source_files_properties(lefthandedtorch/src/Win.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
