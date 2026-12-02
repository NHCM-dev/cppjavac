cmake_minimum_required(VERSION 3.21)
project(cppjavac LANGUAGES CXX)

option(CPPJAVAC_STATIC_WINDOWS "Link the Windows compiler runtime statically" OFF)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

file(GLOB_RECURSE cppjavac_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cc"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cxx"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hh"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hxx"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.ui"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.qrc"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.inc")
add_executable(cppjavac ${cppjavac_SOURCES}
        src/main/semantic/bytecode/ClassFileAnalyzer.cpp
        src/main/semantic/bytecode/ClassFileAnalyzer.h
        src/main/tool/HexReader.cpp
        src/main/tool/HexReader.h)
target_include_directories(cppjavac PRIVATE src)
set_target_properties(cppjavac PROPERTIES OUTPUT_NAME javac)

if(NOT WIN32)
    find_package(Iconv REQUIRED)
    target_link_libraries(cppjavac PRIVATE Iconv::Iconv)
endif()

if(WIN32)
    target_compile_definitions(cppjavac PRIVATE NOMINMAX)
endif()

if(MSVC)
    target_compile_options(cppjavac PRIVATE /utf-8)
endif()

if(MINGW)
    target_link_options(cppjavac PRIVATE -municode)
endif()

if(CPPJAVAC_STATIC_WINDOWS AND WIN32)
    if(MSVC)
        set_property(TARGET cppjavac PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    elseif(MINGW)
        target_link_options(cppjavac PRIVATE -static)
    endif()
endif()
