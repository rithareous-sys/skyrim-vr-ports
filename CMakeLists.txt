cmake_minimum_required(VERSION 3.21)

project(NeckPivotVR VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

find_package(CommonLibSSE CONFIG REQUIRED)

# NeckPivotVR: when you tilt your head, VRIK keeps your body where a real neck would, so looking
# down moves your view forward over your body like in real life. Source in neckpivot/.
add_commonlibsse_plugin(NeckPivotVR
    NAME "NeckPivotVR"
    VERSION 1.0.0
    AUTHOR "rithareous-sys"
    SOURCES
        neckpivot/src/main.cpp
)
target_include_directories(NeckPivotVR PRIVATE neckpivot/src)
target_precompile_headers(NeckPivotVR PRIVATE neckpivot/src/PCH.h)
