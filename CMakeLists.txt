cmake_minimum_required(VERSION 3.20)
project(changeresol VERSION 1.0.0 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_compile_definitions(
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    STRICT
    PSAPI_VERSION=2
)

if(MSVC)
    string(REPLACE "/O2" "/O1" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    add_compile_options(/W4 /permissive- /utf-8)
    add_compile_options($<$<CONFIG:Release>:/GL> $<$<CONFIG:Release>:/Gy> $<$<CONFIG:Release>:/Gw>)
endif()

add_library(changeresol_core STATIC
    src/display.cpp
    src/cli.cpp
    src/shortcut.cpp
    src/runner.cpp
)
target_include_directories(changeresol_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(changeresol_core PUBLIC
    user32
    gdi32
    kernel32
    shell32
    ole32
    advapi32
)

add_executable(changeresol WIN32
    src/main.cpp
    src/gui.cpp
    res/app.rc
)
target_link_libraries(changeresol PRIVATE
    changeresol_core
    comctl32
    comdlg32
    delayimp
)
if(MSVC)
    target_link_options(changeresol PRIVATE
        /MANIFEST:NO
        $<$<CONFIG:Release>:/LTCG>
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
        $<$<CONFIG:Release>:/INCREMENTAL:NO>
        /DELAYLOAD:ole32.dll
        /DELAYLOAD:shell32.dll
        /DELAYLOAD:comctl32.dll
        /DELAYLOAD:comdlg32.dll
    )
endif()

enable_testing()
add_executable(test_core
    tests/test_core.cpp
)
target_link_libraries(test_core PRIVATE changeresol_core)
if(MSVC)
    target_link_options(test_core PRIVATE
        $<$<CONFIG:Release>:/LTCG>
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
    )
endif()
add_test(NAME core_tests COMMAND test_core)
