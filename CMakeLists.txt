cmake_minimum_required(VERSION 3.21)
project(qoc LANGUAGES C CXX)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 14)
    message(FATAL_ERROR "GCC 14 or newer is needed (you have ${CMAKE_CXX_COMPILER_VERSION}).")
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19)
    message(FATAL_ERROR "Clang 19 or newer is needed (you have ${CMAKE_CXX_COMPILER_VERSION}). If you also have a newer one, "
                        "delete the build folder and give its name: cmake --preset release -DCMAKE_CXX_COMPILER=clang++-19")
endif()

# Without this CMake would build a slow version without optimizations.
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(QOC_ENCRYPTION "Encryption with a password (downloads the Monocypher library)" ON)

add_subdirectory(src)
if(PROJECT_IS_TOP_LEVEL) # a project that only uses the library does not need our tests
    enable_testing()
    add_subdirectory(tests)
endif()
