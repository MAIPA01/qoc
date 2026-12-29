cmake_minimum_required(VERSION 3.21)
project(qoc LANGUAGES C CXX)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 14)
    message(FATAL_ERROR "Potrzebny jest GCC 14 lub nowszy (masz ${CMAKE_CXX_COMPILER_VERSION}).")
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19)
    message(FATAL_ERROR "Potrzebny jest Clang 19 lub nowszy (masz ${CMAKE_CXX_COMPILER_VERSION}). Jeśli masz też nowszy, "
                        "usuń folder build i podaj jego nazwę: cmake --preset release -DCMAKE_CXX_COMPILER=clang++-19")
endif()

# Bez tego CMake zbudowałby wolną wersję bez optymalizacji.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(QOC_ENCRYPTION "Szyfrowanie hasłem (pobiera bibliotekę Monocypher)" ON)

enable_testing()
add_subdirectory(src)
add_subdirectory(tests)
