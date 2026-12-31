include_guard(GLOBAL)

# mstd (https://github.com/MAIPA01/mstd) for the library for C++: mstd::expected and enums. mstd adds fmt itself. mstd and fmt
# downloaded with CPM are installed together with qoc, with QOC_MSTD_EXTERNAL an installed mstd is used and not installed
# with qoc (the packages of releases are built like that). An installed qoc finds mstd with find_dependency(mstd) in both cases.
set(QOC_MSTD_VERSION 3.3.1)
# Monocypher (https://monocypher.org) for encryption. The version is given by its hash, so nobody can replace it.
set(QOC_MONOCYPHER_VERSION 4.0.3)
set(QOC_MONOCYPHER_COMMIT ab2b16dd619ad5f6979a4fbe69cfa324a6fcc35f)

# with QOC_INSTALL_TEST the dependencies of the library come from the installed package (find_dependency)
if(NOT QOC_INSTALL_TEST AND NOT QOC_MSTD_EXTERNAL AND NOT TARGET mstd::mstd)
	set(_QOC_DOWNLOAD_MSTD ON)
endif()

if(NOT QOC_INSTALL_TEST AND QOC_ENABLE_ENCRYPTION AND NOT QOC_MONOCYPHER_EXTERNAL)
	set(_QOC_DOWNLOAD_MONOCYPHER ON)
endif()

if(QOC_BUILD_TESTS AND NOT TARGET GTest::gtest_main)
	set(_QOC_DOWNLOAD_GTEST ON)
endif()

if(QOC_BUILD_BENCHMARKS AND NOT TARGET benchmark::benchmark)
	set(_QOC_DOWNLOAD_BENCHMARK ON)
endif()

if(_QOC_DOWNLOAD_MSTD OR _QOC_DOWNLOAD_MONOCYPHER OR _QOC_DOWNLOAD_GTEST OR _QOC_DOWNLOAD_BENCHMARK)
	include(${CMAKE_CURRENT_LIST_DIR}/get_cpm.cmake)
endif()

find_package(Threads REQUIRED)

# MSTD
if(_QOC_DOWNLOAD_MSTD)
	CPMAddPackage(NAME mstd GITHUB_REPOSITORY MAIPA01/mstd VERSION ${QOC_MSTD_VERSION} GIT_TAG v${QOC_MSTD_VERSION}
		SYSTEM ON OPTIONS "MSTD_BUILD_TESTS OFF" "MSTD_BUILD_EXAMPLES OFF" "MSTD_ENABLE_CLANG_FORMAT OFF"
		"MSTD_INSTALL ${QOC_INSTALL}"
	)
elseif(NOT QOC_INSTALL_TEST AND NOT TARGET mstd::mstd)
	find_package(mstd ${QOC_MSTD_VERSION} CONFIG REQUIRED)
endif()

# MONOCYPHER
if(_QOC_DOWNLOAD_MONOCYPHER)
	CPMAddPackage(NAME monocypher GITHUB_REPOSITORY LoupVaillant/Monocypher GIT_TAG ${QOC_MONOCYPHER_COMMIT} DOWNLOAD_ONLY YES)
	set(QOC_MONOCYPHER_DIR ${monocypher_SOURCE_DIR}/src)
elseif(NOT QOC_INSTALL_TEST AND QOC_ENABLE_ENCRYPTION)
	if(NOT EXISTS ${QOC_MONOCYPHER_DIR}/monocypher.c OR NOT EXISTS ${QOC_MONOCYPHER_DIR}/monocypher.h)
		message(FATAL_ERROR "QOC_MONOCYPHER_EXTERNAL needs QOC_MONOCYPHER_DIR, the folder with monocypher.c and monocypher.h")
	endif()
endif()

# GOOGLE TESTS
if(_QOC_DOWNLOAD_GTEST)
	CPMAddPackage(NAME googletest GITHUB_REPOSITORY google/googletest GIT_TAG v1.17.0 SYSTEM ON
		OPTIONS "INSTALL_GTEST OFF" "gtest_force_shared_crt ON"
	)
	# googletest builds itself with -WX for MSVC and clang-cl, Clang 21+ warns in gtest-printers.h (char8_t to char32_t,
	# -Wcharacter-conversion, googletest issue 4762)
	if(MSVC)
		foreach(QOC_GTEST_TARGET gtest gtest_main gmock gmock_main)
			if(TARGET ${QOC_GTEST_TARGET})
				target_compile_options(${QOC_GTEST_TARGET} PRIVATE /WX-)
			endif()
		endforeach()
	endif()
endif()

# GOOGLE BENCHMARK
if(_QOC_DOWNLOAD_BENCHMARK)
	CPMAddPackage(NAME benchmark GITHUB_REPOSITORY google/benchmark GIT_TAG v1.9.5 SYSTEM ON
		OPTIONS "BENCHMARK_ENABLE_TESTING OFF" "BENCHMARK_ENABLE_INSTALL OFF" "BENCHMARK_INSTALL_DOCS OFF"
		"BENCHMARK_ENABLE_WERROR OFF"
	)
endif()
