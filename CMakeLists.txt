cmake_minimum_required(VERSION 3.21)
project(cppjavac LANGUAGES CXX)

include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(miniz
    URL https://codeload.github.com/richgel999/miniz/tar.gz/refs/tags/3.1.1
    URL_HASH SHA256=8bb29c7bd6f22356e5583e794bed4a0b3e6dfcbcadb49974fc9270ccca1e5557
)
FetchContent_MakeAvailable(miniz)

option(CPPJAVAC_STATIC_WINDOWS "Link the Windows compiler runtime statically" OFF)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG")
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")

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
add_executable(cppjavac ${cppjavac_SOURCES})
target_include_directories(cppjavac PRIVATE src)
target_link_libraries(cppjavac PRIVATE miniz)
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
