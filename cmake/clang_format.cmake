include_guard(GLOBAL)

find_program(QOC_CLANG_FORMAT_EXE NAMES clang-format)

if(NOT QOC_CLANG_FORMAT_EXE)
	message(STATUS "clang-format not found, format targets will not be available")
	return()
endif()

# C code has its own .clang-format files (src/c/, examples/c/, tests/c/) which inherit the main one
file(GLOB_RECURSE QOC_FORMAT_FILES CONFIGURE_DEPENDS
	${PROJECT_SOURCE_DIR}/src/*.h
	${PROJECT_SOURCE_DIR}/src/*.c
	${PROJECT_SOURCE_DIR}/src/*.hpp
	${PROJECT_SOURCE_DIR}/src/*.cpp
	${PROJECT_SOURCE_DIR}/src/*.mpp
	${PROJECT_SOURCE_DIR}/projects/*.hpp
	${PROJECT_SOURCE_DIR}/projects/*.cpp
	${PROJECT_SOURCE_DIR}/tests/*.hpp
	${PROJECT_SOURCE_DIR}/tests/*.cpp
	${PROJECT_SOURCE_DIR}/tests/*.c
	${PROJECT_SOURCE_DIR}/examples/*.h
	${PROJECT_SOURCE_DIR}/examples/*.c
	${PROJECT_SOURCE_DIR}/examples/*.cpp
	${PROJECT_SOURCE_DIR}/benchmarks/*.hpp
	${PROJECT_SOURCE_DIR}/benchmarks/*.cpp
)

add_custom_target(qoc_format
	COMMAND ${QOC_CLANG_FORMAT_EXE} -i --style=file ${QOC_FORMAT_FILES}
	WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
	COMMENT "Formatting qoc sources with clang-format"
	VERBATIM
)

add_custom_target(qoc_format_check
	COMMAND ${QOC_CLANG_FORMAT_EXE} --dry-run --Werror --style=file ${QOC_FORMAT_FILES}
	WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
	COMMENT "Checking formatting of qoc sources with clang-format"
	VERBATIM
)
