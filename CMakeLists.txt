cmake_minimum_required(VERSION 3.21)

project(PoseMod VERSION 1.10.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

find_package(CommonLibSSE CONFIG REQUIRED)

# PoseMod (formerly GripAnimControlVR): both grips = the game's animations drive your VRIK body;
# both triggers = a copy of your body in front of you. Source in posemod/.
add_commonlibsse_plugin(PoseMod
    NAME "PoseMod"
    VERSION 1.10.0
    AUTHOR "rithareous-sys"
    SOURCES
        posemod/src/main.cpp
)
target_include_directories(PoseMod PRIVATE posemod/src)
target_precompile_headers(PoseMod PRIVATE posemod/src/PCH.h)
