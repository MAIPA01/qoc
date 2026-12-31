include_guard(GLOBAL)

# strict warnings, sanitizers and coverage only for code of this project (the library for C when qoc is the top level
# project, the program, tests, examples, benchmarks, fuzzers), they are never forced on users of qoc
add_library(qoc_warnings INTERFACE)
if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" OR MSVC)
	target_compile_options(qoc_warnings INTERFACE /W4 /WX /utf-8
		$<$<COMPILE_LANGUAGE:CXX>:/permissive- /bigobj /Zc:__cplusplus>
		# clang-cl always has a conforming preprocessor (the option is unused there, an error with /WX)
		$<$<COMPILE_LANG_AND_ID:C,MSVC>:/Zc:preprocessor>
		$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/Zc:preprocessor>
		# Visual Studio 2022 also reports constants in the conditions of asserts and checks
		$<$<AND:$<COMPILE_LANG_AND_ID:C,MSVC>,$<VERSION_LESS:$<C_COMPILER_VERSION>,19.50>>:/wd4127>
		$<$<AND:$<COMPILE_LANG_AND_ID:CXX,MSVC>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,19.50>>:/wd4127>
	)
else()
	target_compile_options(qoc_warnings INTERFACE -Wall -Wextra -Wpedantic -Werror
		$<$<COMPILE_LANGUAGE:C>:-Wvla>
		$<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes>
		$<$<COMPILE_LANGUAGE:C>:-Wmissing-prototypes>
		# #pragma region is known since GCC 13
		$<$<AND:$<COMPILE_LANG_AND_ID:C,GNU>,$<VERSION_LESS:$<C_COMPILER_VERSION>,13>>:-Wno-unknown-pragmas>
		$<$<AND:$<COMPILE_LANG_AND_ID:CXX,GNU>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,13>>:-Wno-unknown-pragmas>
	)
endif()

if(QOC_ENABLE_SANITIZERS OR QOC_ENABLE_THREAD_SANITIZER)
	if(MSVC)
		message(FATAL_ERROR "QOC_ENABLE_SANITIZERS and QOC_ENABLE_THREAD_SANITIZER require GCC or Clang")
	endif()
	if(QOC_ENABLE_SANITIZERS AND QOC_ENABLE_THREAD_SANITIZER)
		message(FATAL_ERROR "ThreadSanitizer cannot be combined with AddressSanitizer")
	endif()
	if(QOC_ENABLE_THREAD_SANITIZER)
		set(QOC_SANITIZER_FLAGS -fsanitize=thread -fno-omit-frame-pointer)
	else()
		set(QOC_SANITIZER_FLAGS -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
	endif()
	target_compile_options(qoc_warnings INTERFACE ${QOC_SANITIZER_FLAGS})
	target_link_options(qoc_warnings INTERFACE ${QOC_SANITIZER_FLAGS})
endif()

# libFuzzer gets the coverage of the library too (the fuzzers link -fsanitize=fuzzer, tests/CMakeLists.txt)
if(QOC_BUILD_FUZZERS)
	if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang" OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "QOC_BUILD_FUZZERS requires clang (libFuzzer) for C and C++")
	endif()
	target_compile_options(qoc_warnings INTERFACE -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all)
	target_link_options(qoc_warnings INTERFACE -fsanitize=address,undefined)
endif()

# the code of the library is compiled in its own targets, so they are instrumented like the programs which run it
if(QOC_BUILD_COVERAGE)
	if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang" OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		message(FATAL_ERROR "QOC_BUILD_COVERAGE requires clang (llvm-cov) for C and C++")
	endif()
	target_compile_options(qoc_warnings INTERFACE -fprofile-instr-generate -fcoverage-mapping -fcoverage-mcdc)
	target_link_options(qoc_warnings INTERFACE -fprofile-instr-generate)
endif()

# a test, example, benchmark or fuzzer: warnings of the project, clang-tidy (QOC_ENABLE_CLANG_TIDY, CONFIG as in
# qoc_enable_clang_tidy), the DLLs of a shared qoc next to it on Windows and, with COVERAGE, in the coverage
# report (cmake/coverage_report.cmake)
function(qoc_configure_program TARGET)
	cmake_parse_arguments(PARSE_ARGV 1 PROGRAM "COVERAGE" "CONFIG" "")
	target_link_libraries(${TARGET} PRIVATE qoc_warnings)
	# Clang gives a program in C only a part of UndefinedBehaviorSanitizer, and the library for C is written in C++
	if(QOC_ENABLE_SANITIZERS OR QOC_BUILD_FUZZERS)
		set_target_properties(${TARGET} PROPERTIES LINKER_LANGUAGE CXX)
	endif()
	if(QOC_ENABLE_CLANG_TIDY)
		if(DEFINED PROGRAM_CONFIG)
			qoc_enable_clang_tidy(${TARGET} CONFIG ${PROGRAM_CONFIG})
		else()
			qoc_enable_clang_tidy(${TARGET})
		endif()
	endif()
	# only an executable has $<TARGET_RUNTIME_DLLS>
	get_target_property(PROGRAM_TYPE ${TARGET} TYPE)
	if(WIN32 AND (QOC_BUILD_SHARED OR BUILD_SHARED_LIBS) AND PROGRAM_TYPE STREQUAL "EXECUTABLE")
		set(PROGRAM_DLLS $<TARGET_RUNTIME_DLLS:${TARGET}>)
		add_custom_command(TARGET ${TARGET} POST_BUILD COMMAND ${CMAKE_COMMAND} -E
			"$<IF:$<BOOL:${PROGRAM_DLLS}>,copy_if_different;${PROGRAM_DLLS};$<TARGET_FILE_DIR:${TARGET}>,true>"
			COMMAND_EXPAND_LISTS
		)
		# a new DLL alone does not link the program again, and the old copy would stay next to it
		if(TARGET qoc_c AND QOC_BUILD_SHARED)
			get_target_property(PROGRAM_LIBRARIES ${TARGET} LINK_LIBRARIES)
			if("qoc::qoc_c" IN_LIST PROGRAM_LIBRARIES)
				set_property(TARGET ${TARGET} APPEND PROPERTY LINK_DEPENDS $<TARGET_FILE:qoc_c>)
			endif()
		endif()
	endif()
	if(PROGRAM_COVERAGE)
		set_property(GLOBAL APPEND PROPERTY QOC_COVERAGE_EXE_TARGETS ${TARGET})
	endif()
endfunction()
