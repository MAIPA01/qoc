# There are three parts:
#   qoc::qoc, qoc::crypt   the library for C++, headers only: #include <qoc/qoc_files.hpp>
#   qoc::c                 the same for C and other languages, a shared library: #include <qoc/qoc.h>
#   qoc                    the program for the command line
# In a project that adds this one, the last two are built only if something there needs them.
if(NOT PROJECT_IS_TOP_LEVEL)
    set(only_if_needed EXCLUDE_FROM_ALL)
endif()

find_package(Threads REQUIRED)

# ---- The library for C++ ----
add_library(qoc_lib INTERFACE)
add_library(qoc::qoc ALIAS qoc_lib)
target_include_directories(qoc_lib INTERFACE include)
target_compile_features(qoc_lib INTERFACE cxx_std_23)
target_link_libraries(qoc_lib INTERFACE Threads::Threads)
if(MSVC)
    target_compile_options(qoc_lib INTERFACE /utf-8 /EHsc)
endif()
if(MINGW)
    target_link_libraries(qoc_lib INTERFACE stdc++exp)
endif()

# Encryption: link with qoc::crypt instead of qoc::qoc. The version of the library is given by its hash, so nobody can replace it.
if(QOC_ENCRYPTION)
    include(${PROJECT_SOURCE_DIR}/cmake/get_cpm.cmake)
    CPMAddPackage(
        NAME monocypher
        GITHUB_REPOSITORY LoupVaillant/Monocypher
        GIT_TAG ab2b16dd619ad5f6979a4fbe69cfa324a6fcc35f # 4.0.3
        DOWNLOAD_ONLY YES
    )
    add_library(monocypher STATIC ${monocypher_SOURCE_DIR}/src/monocypher.c)
    set_target_properties(monocypher PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden) # it also goes into the shared library
    target_include_directories(monocypher SYSTEM PUBLIC ${monocypher_SOURCE_DIR}/src)
    if(NOT CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT MSVC)
        target_compile_options(monocypher PRIVATE -O2) # without this, computing the key in Debug would take very long
    endif()

    add_library(qoc_crypt INTERFACE)
    add_library(qoc::crypt ALIAS qoc_crypt)
    target_link_libraries(qoc_crypt INTERFACE qoc::qoc monocypher)
    target_compile_definitions(qoc_crypt INTERFACE QOC_ENCRYPTION)
    if(WIN32)
        target_link_libraries(qoc_crypt INTERFACE bcrypt)
    endif()
endif()

# ---- The library for C ----
add_library(qoc_c SHARED ${only_if_needed} src/qoc_c.cpp)
add_library(qoc::c ALIAS qoc_c)
target_link_libraries(qoc_c PRIVATE qoc::qoc $<TARGET_NAME_IF_EXISTS:qoc::crypt>)
target_include_directories(qoc_c INTERFACE include)
target_compile_definitions(qoc_c PRIVATE QOC_BUILD)
set_target_properties(qoc_c PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

# ---- The program ----
add_executable(qoc ${only_if_needed} src/main.cpp)
target_link_libraries(qoc PRIVATE qoc::qoc $<TARGET_NAME_IF_EXISTS:qoc::crypt>)
if(MINGW)
    target_link_options(qoc PRIVATE -municode)
endif()

if(PROJECT_IS_TOP_LEVEL)
    install(TARGETS qoc qoc_c)
    install(DIRECTORY include/ DESTINATION include)
endif()
