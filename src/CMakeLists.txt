find_package(Threads REQUIRED)

# Biblioteka to same nagłówki: #include <qoc/qoc.hpp>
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

# Program qoc
add_executable(qoc src/main.cpp)
target_link_libraries(qoc PRIVATE qoc::qoc)
if(MINGW)
    target_link_options(qoc PRIVATE -municode)
endif()

install(TARGETS qoc)
