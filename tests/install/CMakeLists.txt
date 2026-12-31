# Programs built against an installed qoc (find_package): the library for C++ with encryption, the library for C and, with
# QOC_TEST_MODULES, the module (import qoc;, compiled here from the installed interface). mstd and fmt are installed with qoc or
# separately (QOC_MSTD_EXTERNAL). Used for the packages of releases (package.yml):
#   cmake -S tests/install -B build-install-test -DCMAKE_PREFIX_PATH="<prefix>;<mstd prefix>" [-DQOC_TEST_MODULES=ON]
cmake_minimum_required(VERSION 3.23...4.1)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
project(qoc-install-test LANGUAGES C CXX)

option(QOC_TEST_MODULES "Build also the program using import qoc;" OFF)

if(QOC_TEST_MODULES)
	find_package(qoc 2 REQUIRED CONFIG COMPONENTS crypt modules)
else()
	find_package(qoc 2 REQUIRED CONFIG COMPONENTS crypt)
endif()
find_package(qoc_c 2 REQUIRED CONFIG)

enable_testing()

add_executable(install-cpp main.cpp)
target_link_libraries(install-cpp PRIVATE qoc::crypt)
add_test(NAME install-cpp COMMAND install-cpp)

add_executable(install-c main.c)
target_link_libraries(install-c PRIVATE qoc::qoc_c)
if(WIN32)
	add_custom_command(TARGET install-c POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
		$<TARGET_FILE:qoc::qoc_c> $<TARGET_FILE_DIR:install-c>
	)
endif()
add_test(NAME install-c COMMAND install-c)

if(QOC_TEST_MODULES)
	add_executable(install-module module.cpp)
	target_link_libraries(install-module PRIVATE qoc::modules)
	set_target_properties(install-module PROPERTIES CXX_SCAN_FOR_MODULES ON)
	add_test(NAME install-module COMMAND install-module)
endif()
