cmake_minimum_required(VERSION 3.21)

project(ShoutsWakeSleepers VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# CommonLibSSE NG (git submodule in extern/): SE and AE, no VR, no tests
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
# Patched for Skyrim 1.7.99+ (see cmake/CommonLibPatch.cmake)
# Compile files in parallel
add_compile_options(/MP8)
include(cmake/CommonLibPatch.cmake)
apply_commonlib_patch("${CMAKE_CURRENT_SOURCE_DIR}/extern/CommonLibSSE-NG")
add_subdirectory(extern/CommonLibSSE-NG)

add_library(ShoutsWakeSleepers SHARED src/main.cpp)
target_link_libraries(ShoutsWakeSleepers PRIVATE CommonLibSSE::CommonLibSSE)
target_compile_options(ShoutsWakeSleepers PRIVATE /utf-8 /W4 /permissive-)
