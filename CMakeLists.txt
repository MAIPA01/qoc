cmake_minimum_required(VERSION 3.23...4.1)

# C++ sources are not scanned for modules: targets that import modules turn it on (CXX_SCAN_FOR_MODULES), module
# interface units (FILE_SET CXX_MODULES) are always scanned. Before project(), because its test of the compiler would need
# clang-scan-deps too.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# The only place where the version of qoc is set in CMake: tools/update_version.py changes it in every file
project(qoc
	VERSION 2.0.0
	DESCRIPTION "Quite OK Compression: a simple and fast format for lossless compression of any data"
	HOMEPAGE_URL "https://github.com/MAIPA01/qoc"
	LANGUAGES C CXX
)

# region OPTIONS
if(DEFINED BUILD_SHARED_LIBS)
	set(_QOC_SHARED_DEFAULT ${BUILD_SHARED_LIBS})
else()
	set(_QOC_SHARED_DEFAULT ON)
endif()
option(QOC_ENABLE_ENCRYPTION 		"Encryption with a password (qoc::crypt, downloads Monocypher)" 						ON)
option(QOC_BUILD_C 					"Build the library for C and other languages (qoc::qoc_c)" 								${PROJECT_IS_TOP_LEVEL})
option(QOC_BUILD_SHARED 			"Build the library for C as a shared library" 											${_QOC_SHARED_DEFAULT})
option(QOC_BUILD_PROJECTS 			"Build the qoc program (projects/cli)" 													${PROJECT_IS_TOP_LEVEL})
option(QOC_BUILD_TESTS 				"Build tests" 																			${PROJECT_IS_TOP_LEVEL})
option(QOC_BUILD_EXAMPLES 			"Build examples (run as tests with QOC_BUILD_TESTS)" 									${PROJECT_IS_TOP_LEVEL})
option(QOC_BUILD_MODULES 			"Build the C++20 module (import qoc;), requires CMake 3.28+ and Ninja or Visual Studio" OFF)
option(QOC_BUILD_BENCHMARKS 		"Build benchmarks of both libraries (Google Benchmark)" 								OFF)
option(QOC_BUILD_COVERAGE 			"Enable coverage reporting (clang only)" 												OFF)
option(QOC_BUILD_FUZZERS 			"Build libFuzzer targets (clang only)" 													OFF)
option(QOC_ENABLE_SANITIZERS 		"Build with AddressSanitizer and UndefinedBehaviorSanitizer (GCC/Clang)" 				OFF)
option(QOC_ENABLE_THREAD_SANITIZER 	"Build with ThreadSanitizer (GCC/Clang)" 												OFF)
option(QOC_BUILD_DOCUMENTATION 		"Add documentation target (qoc_docs)" 													OFF)

option(QOC_ENABLE_CLANG_TIDY 		"Run clang-tidy while building" 														OFF)
option(QOC_ENABLE_CLANG_FORMAT 		"Add clang-format targets (qoc_format, qoc_format_check)" 								${PROJECT_IS_TOP_LEVEL})

option(QOC_INSTALL 					"Enables installation of this project" 													${PROJECT_IS_TOP_LEVEL})
option(QOC_INSTALL_TEST 			"Builds tests against installed qoc (CMAKE_PREFIX_PATH must point to it)" 				OFF)

option(QOC_MSTD_EXTERNAL 			"Use an installed mstd instead of downloading it (tested and compatible mstd version: 3.3.1)" OFF)
option(QOC_MONOCYPHER_EXTERNAL 		"Use Monocypher from the folder QOC_MONOCYPHER_DIR (tested and compatible version: 4.0.3)" OFF)
# endregion

# without this CMake would build a slow version without optimizations
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
	set(CMAKE_BUILD_TYPE Release)
endif()

# full paths, because a file with the same name in the parent project's CMAKE_MODULE_PATH would be found first
include(${PROJECT_SOURCE_DIR}/cmake/warnings.cmake)
include(${PROJECT_SOURCE_DIR}/cmake/third_party.cmake)
if(QOC_ENABLE_CLANG_TIDY)
	include(${PROJECT_SOURCE_DIR}/cmake/clang_tidy.cmake)
endif()

if(NOT QOC_INSTALL_TEST)
	add_subdirectory(src)
else()
	# the tests and examples of the installed package (find_package here: imported targets are seen only below)
	if(QOC_ENABLE_ENCRYPTION)
		list(APPEND QOC_TEST_COMPONENTS crypt)
	endif()
	if(QOC_BUILD_MODULES)
		list(APPEND QOC_TEST_COMPONENTS modules)
	endif()
	find_package(qoc ${PROJECT_VERSION_MAJOR} REQUIRED CONFIG COMPONENTS ${QOC_TEST_COMPONENTS})
	if(QOC_BUILD_C)
		find_package(qoc_c ${PROJECT_VERSION_MAJOR} REQUIRED CONFIG)
	endif()
endif()

# what programs in this repository link: with encryption if it is enabled
if(QOC_ENABLE_ENCRYPTION)
	set(QOC_CPP_LIBRARY qoc::crypt)
else()
	set(QOC_CPP_LIBRARY qoc::qoc)
endif()

if(QOC_BUILD_PROJECTS)
	add_subdirectory(projects)
endif()

if(QOC_BUILD_TESTS)
	enable_testing()
	add_subdirectory(tests)
endif()

if(QOC_BUILD_EXAMPLES)
	add_subdirectory(examples)
endif()

if(QOC_BUILD_COVERAGE AND QOC_BUILD_TESTS)
	include(${PROJECT_SOURCE_DIR}/cmake/coverage_report.cmake)
	get_property(QOC_COVERAGE_EXE_TARGETS GLOBAL PROPERTY QOC_COVERAGE_EXE_TARGETS)
	qoc_setup_coverage_report(TEST_TARGET qoc-tests EXE_TARGETS ${QOC_COVERAGE_EXE_TARGETS} FORMAT html)
endif()

if(QOC_BUILD_BENCHMARKS)
	add_subdirectory(benchmarks)
endif()

if(QOC_ENABLE_CLANG_FORMAT)
	include(${PROJECT_SOURCE_DIR}/cmake/clang_format.cmake)
endif()

if(QOC_BUILD_DOCUMENTATION)
	include(${PROJECT_SOURCE_DIR}/cmake/doxygen.cmake)
endif()
