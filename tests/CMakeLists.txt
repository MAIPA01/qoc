include(GoogleTest)

# definitions common to all tests
set(QOC_TEST_DEFINITIONS QOC_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}" QOC_PROJECT_VERSION="${PROJECT_VERSION}")
if(QOC_ENABLE_ENCRYPTION)
	set(QOC_C_TEST_DEFINITIONS ${QOC_TEST_DEFINITIONS} QOC_ENABLE_ENCRYPTION)
else()
	set(QOC_C_TEST_DEFINITIONS ${QOC_TEST_DEFINITIONS})
endif()

# region CPP_TESTS
# tests of the library for C++ (cpp/), with encryption (when it is enabled) and without it
file(GLOB QOC_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/cpp/*_tests.cpp)
function(qoc_add_cpp_tests TARGET LIBRARY PREFIX SOURCES)
	add_executable(${TARGET} ${SOURCES})
	target_link_libraries(${TARGET} PRIVATE ${LIBRARY} GTest::gtest_main)
	target_include_directories(${TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
	target_compile_definitions(${TARGET} PRIVATE ${QOC_TEST_DEFINITIONS})
	# clang-tidy does not read a PCH of another version of Clang, Clang has no coverage mapping of code from a PCH
	if(NOT QOC_ENABLE_CLANG_TIDY AND NOT QOC_BUILD_COVERAGE)
		target_precompile_headers(${TARGET} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test_helpers.hpp)
	endif()
	qoc_configure_program(${TARGET} ${ARGN})
	gtest_discover_tests(${TARGET} DISCOVERY_MODE PRE_TEST TEST_PREFIX "${PREFIX}:")
endfunction()

qoc_add_cpp_tests(qoc-tests ${QOC_CPP_LIBRARY} cpp "${QOC_TEST_SOURCES}")
if(QOC_ENABLE_ENCRYPTION)
	# only the tests of the code that depends on encryption
	qoc_add_cpp_tests(qoc-tests-no-encryption qoc::qoc no_encryption ${CMAKE_CURRENT_SOURCE_DIR}/cpp/archive_tests.cpp COVERAGE)
endif()
# endregion

# region NO_EXCEPTIONS_TEST
# the library compiles and works without exceptions
if(NOT MSVC)
	add_executable(qoc-no-exceptions-test ${CMAKE_CURRENT_SOURCE_DIR}/no_exceptions/no_exceptions.cpp)
	target_link_libraries(qoc-no-exceptions-test PRIVATE ${QOC_CPP_LIBRARY})
	target_compile_options(qoc-no-exceptions-test PRIVATE -fno-exceptions)
	target_compile_definitions(qoc-no-exceptions-test PRIVATE ${QOC_TEST_DEFINITIONS})
	qoc_configure_program(qoc-no-exceptions-test COVERAGE)
	add_test(NAME qoc-no-exceptions-test COMMAND qoc-no-exceptions-test)
endif()
# endregion

find_package(Python3 COMPONENTS Interpreter)

# region C_TESTS
# a program in pure C (c/) in every standard of C from C99 on that the compiler knows
if(TARGET qoc::qoc_c)
	if(WIN32) # Microsoft's library warns, also in Clang, about fopen and sprintf
		list(APPEND QOC_C_TEST_DEFINITIONS _CRT_SECURE_NO_WARNINGS)
	endif()
	set(QOC_C_STANDARDS 99 11 17)
	if(CMAKE_C_COMPILER_ID STREQUAL "MSVC" OR CMAKE_C23_STANDARD_COMPILE_OPTION)
		list(APPEND QOC_C_STANDARDS 23)
	endif()
	foreach(QOC_C_STANDARD ${QOC_C_STANDARDS})
		set(QOC_C_TEST qoc-c-api-tests-c${QOC_C_STANDARD})
		add_executable(${QOC_C_TEST} ${CMAKE_CURRENT_SOURCE_DIR}/c/c_api_tests.c)
		target_link_libraries(${QOC_C_TEST} PRIVATE qoc::qoc_c)
		if(QOC_C_STANDARD EQUAL 23 AND CMAKE_C_COMPILER_ID STREQUAL "MSVC")
			target_compile_options(${QOC_C_TEST} PRIVATE /std:clatest) # CMake knows no option of cl for C23
		else()
			set_target_properties(${QOC_C_TEST} PROPERTIES C_STANDARD ${QOC_C_STANDARD} C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
		endif()
		target_compile_definitions(${QOC_C_TEST} PRIVATE ${QOC_C_TEST_DEFINITIONS})
		qoc_configure_program(${QOC_C_TEST} COVERAGE)
		# every program writes its files in a folder of its own
		file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${QOC_C_TEST}-run)
		add_test(NAME ${QOC_C_TEST} COMMAND ${QOC_C_TEST} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/${QOC_C_TEST}-run)
	endforeach()

	# the shared library from another language
	get_target_property(QOC_C_TYPE qoc::qoc_c TYPE)
	if(Python3_FOUND AND QOC_C_TYPE STREQUAL "SHARED_LIBRARY" AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_CROSSCOMPILING
	   AND NOT QOC_ENABLE_SANITIZERS
	   AND NOT QOC_ENABLE_THREAD_SANITIZER)
		add_test(NAME qoc-c-abi-tests
			COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/c/abi_tests.py $<TARGET_FILE:qoc::qoc_c> ${PROJECT_VERSION}
		)
	endif()
endif()
# endregion

# region PROJECT_TESTS
# the qoc program (projects/cli/)
if(TARGET qoc_cli AND Python3_FOUND)
	add_test(NAME qoc-cli-tests COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/projects/cli/cli_tests.py
		$<TARGET_FILE:qoc_cli> ${PROJECT_VERSION} $<$<NOT:$<BOOL:${QOC_ENABLE_ENCRYPTION}>>:--no-encryption>
	)
	set_tests_properties(qoc-cli-tests PROPERTIES ENVIRONMENT "PYTHONUTF8=1;QOC_CLI_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}")
endif()
# endregion

# region FUZZERS
# libFuzzer targets, every one is also a short ctest (run them longer with: <target> -max_total_time=120)
if(QOC_BUILD_FUZZERS)
	foreach(QOC_FUZZ_NAME fuzz_decode fuzz_encode)
		add_executable(${QOC_FUZZ_NAME} ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/${QOC_FUZZ_NAME}.cpp)
		target_link_libraries(${QOC_FUZZ_NAME} PRIVATE qoc::qoc)
		target_compile_options(${QOC_FUZZ_NAME} PRIVATE -fsanitize=fuzzer)
		target_link_options(${QOC_FUZZ_NAME} PRIVATE -fsanitize=fuzzer)
		qoc_configure_program(${QOC_FUZZ_NAME})
		add_test(NAME ${QOC_FUZZ_NAME} COMMAND ${QOC_FUZZ_NAME} -runs=20000 -max_len=5000)
	endforeach()
endif()
# endregion

# region MODULE_TESTS
# the library through import qoc; (QOC_BUILD_MODULES)
if(TARGET qoc::modules)
	add_executable(qoc-module-tests ${CMAKE_CURRENT_SOURCE_DIR}/modules/module_tests.cpp)
	target_link_libraries(qoc-module-tests PRIVATE qoc::modules GTest::gtest_main)
	set_target_properties(qoc-module-tests PROPERTIES CXX_SCAN_FOR_MODULES ON)
	qoc_configure_program(qoc-module-tests COVERAGE)
	gtest_discover_tests(qoc-module-tests DISCOVERY_MODE PRE_TEST TEST_PREFIX "module:")
endif()
# endregion
