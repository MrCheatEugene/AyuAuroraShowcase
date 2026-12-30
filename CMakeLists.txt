cmake_minimum_required(VERSION 3.24)
project(AyuAuroraShowcase LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/bin")
set(QT_ROOT "M:/ayu/Libraries/win64/Qt-6.11.1" CACHE PATH "Matching host Qt headers")

add_library(AyuAuroraShowcase SHARED
    src/Plugin.cpp
    src/Effects.cpp
    src/Effects.h
    src/HostAbi.h)
target_include_directories(AyuAuroraShowcase PRIVATE
    "${QT_ROOT}/include"
    "${QT_ROOT}/include/QtCore"
    "${QT_ROOT}/include/QtGui"
    "${QT_ROOT}/include/QtWidgets"
    "${QT_ROOT}/include/QtCore/6.11.1"
    "${QT_ROOT}/include/QtCore/6.11.1/QtCore"
    "${QT_ROOT}/include/QtGui/6.11.1"
    "${QT_ROOT}/include/QtGui/6.11.1/QtGui"
    "${QT_ROOT}/include/QtWidgets/6.11.1"
    "${QT_ROOT}/include/QtWidgets/6.11.1/QtWidgets")
target_compile_definitions(AyuAuroraShowcase PRIVATE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    QT_NO_DEBUG QT_NO_KEYWORDS QT_NO_VERSION_TAGGING
    _ITERATOR_DEBUG_LEVEL=0)
target_compile_options(AyuAuroraShowcase PRIVATE
    /W3 /utf-8 /permissive- /Zc:__cplusplus /Zc:inline /EHsc)
target_link_libraries(AyuAuroraShowcase PRIVATE gdiplus user32 gdi32 dwmapi)
set_property(TARGET AyuAuroraShowcase PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
target_link_options(AyuAuroraShowcase PRIVATE /OPT:REF)
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT AyuAuroraShowcase)
