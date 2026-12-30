cmake_minimum_required(VERSION 3.16)
project(EldenRingBossCounter CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(EldenRingBossCounter WIN32 src/main.cpp res/app.rc)
target_compile_definitions(EldenRingBossCounter PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00)
target_link_libraries(EldenRingBossCounter PRIVATE gdiplus gdi32 ole32 uuid shell32 comctl32 advapi32 version)

if(MSVC)
    target_compile_definitions(EldenRingBossCounter PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_compile_options(EldenRingBossCounter PRIVATE /utf-8)
    target_link_options(EldenRingBossCounter PRIVATE /MANIFEST:NO)
    set_property(TARGET EldenRingBossCounter PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
else()
    target_link_options(EldenRingBossCounter PRIVATE -static -municode)
endif()

add_executable(tests tests/tracker_test.cpp)
target_include_directories(tests PRIVATE src)

add_executable(steam_test tests/steam_library_test.cpp)
target_include_directories(steam_test PRIVATE src)
