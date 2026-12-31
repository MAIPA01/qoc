find_package(Threads REQUIRED)

# The library is headers only: #include <qoc/qoc.hpp>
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

# Encryption: #include <qoc/qoc_crypt.hpp>. The version of the library is given by its hash, so nobody can replace it.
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

# The library for C and other languages: #include <qoc/qoc.h>, link with qoc::c
add_library(qoc_c SHARED src/qoc_c.cpp)
add_library(qoc::c ALIAS qoc_c)
target_link_libraries(qoc_c PRIVATE qoc::qoc $<TARGET_NAME_IF_EXISTS:qoc::crypt>)
target_include_directories(qoc_c INTERFACE include)
target_compile_definitions(qoc_c PRIVATE QOC_BUILD)
set_target_properties(qoc_c PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

# The qoc program
add_executable(qoc src/main.cpp)
target_link_libraries(qoc PRIVATE qoc::qoc $<TARGET_NAME_IF_EXISTS:qoc::crypt>)
if(MINGW)
    target_link_options(qoc PRIVATE -municode)
endif()

install(TARGETS qoc qoc_c)
install(DIRECTORY include/ DESTINATION include)
