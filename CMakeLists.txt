cmake_minimum_required(VERSION 3.21)

project(CrossbowLeverStamina VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

find_package(CommonLibSSE CONFIG REQUIRED)

# Crossbow Lever Stamina: pulling the Immersive Crossbow Reload lever costs stamina (more for quick pulls);
# firing and drawing cost none. Source in leverstamina/.
add_commonlibsse_plugin(CrossbowLeverStamina
    NAME "CrossbowLeverStamina"
    VERSION 1.0.0
    AUTHOR "rithareous-sys"
    SOURCES
        leverstamina/src/main.cpp
        leverstamina/src/Win.cpp
)
target_include_directories(CrossbowLeverStamina PRIVATE leverstamina/src)
target_precompile_headers(CrossbowLeverStamina PRIVATE leverstamina/src/PCH.h)
set_source_files_properties(leverstamina/src/Win.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
