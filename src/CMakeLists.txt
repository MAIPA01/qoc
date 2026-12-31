include(GNUInstallDirs)

# the packages qoc (library for C++) and qoc_c (library for C), every one with its own <package>Config.cmake
function(qoc_install_package PACKAGE)
	include(CMakePackageConfigHelpers)
	set(QOC_CONFIG_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/${PACKAGE})
	install(EXPORT ${PACKAGE}Targets NAMESPACE qoc:: DESTINATION ${QOC_CONFIG_DIR})
	configure_package_config_file(${PROJECT_SOURCE_DIR}/cmake/${PACKAGE}Config.cmake.in
		${CMAKE_CURRENT_BINARY_DIR}/${PACKAGE}Config.cmake INSTALL_DESTINATION ${QOC_CONFIG_DIR}
		PATH_VARS CMAKE_INSTALL_INCLUDEDIR
	)
	write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/${PACKAGE}ConfigVersion.cmake
		VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion ${ARGN}
	)
	install(FILES ${CMAKE_CURRENT_BINARY_DIR}/${PACKAGE}Config.cmake ${CMAKE_CURRENT_BINARY_DIR}/${PACKAGE}ConfigVersion.cmake
		DESTINATION ${QOC_CONFIG_DIR}
	)
endfunction()

# every public header compiles on its own (cmake --build <build> --target qoc_header_check), clang-tidy checks the
# headers through this target. Headers for C are compiled as C and as C++.
#   qoc_add_header_check(TARGET LIBRARY CONFIG BASE_DIR HEADERS...)
function(qoc_add_header_check TARGET LIBRARY CONFIG BASE_DIR)
	set(QOC_CHECK_SOURCES)
	foreach(QOC_HEADER ${ARGN})
		file(RELATIVE_PATH QOC_HEADER_PATH ${BASE_DIR} ${QOC_HEADER})
		string(MAKE_C_IDENTIFIER ${QOC_HEADER_PATH} QOC_HEADER_ID)
		set(QOC_CHECK_EXTENSIONS cpp)
		if(QOC_HEADER MATCHES "\\.h$")
			list(APPEND QOC_CHECK_EXTENSIONS c)
		endif()
		foreach(QOC_CHECK_EXTENSION ${QOC_CHECK_EXTENSIONS})
			set(QOC_CHECK_SOURCE ${CMAKE_CURRENT_BINARY_DIR}/${TARGET}/${QOC_HEADER_ID}.${QOC_CHECK_EXTENSION})
			set(QOC_CHECK_CONTENT "#include <${QOC_HEADER_PATH}>\n")
			# ISO C forbids an empty translation unit (a header with only macros)
			if(QOC_CHECK_EXTENSION STREQUAL "c")
				string(APPEND QOC_CHECK_CONTENT "typedef int qoc_header_check_t;\n")
			endif()
			file(CONFIGURE OUTPUT ${QOC_CHECK_SOURCE} CONTENT "${QOC_CHECK_CONTENT}")
			list(APPEND QOC_CHECK_SOURCES ${QOC_CHECK_SOURCE})
		endforeach()
	endforeach()
	add_library(${TARGET} OBJECT EXCLUDE_FROM_ALL ${QOC_CHECK_SOURCES})
	target_link_libraries(${TARGET} PRIVATE ${LIBRARY} qoc_warnings)
	# the generated sources are in the build directory, where there is no .clang-tidy
	if(QOC_ENABLE_CLANG_TIDY)
		qoc_enable_clang_tidy(${TARGET} CONFIG ${CONFIG})
	endif()
	if(NOT TARGET qoc_header_check)
		add_custom_target(qoc_header_check)
	endif()
	add_dependencies(qoc_header_check ${TARGET})
endfunction()

add_subdirectory(cpp)
if(QOC_BUILD_C)
	add_subdirectory(c)
endif()

if(QOC_INSTALL)
	install(FILES ${PROJECT_SOURCE_DIR}/LICENSE ${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md
		DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/qoc
	)
	install(DIRECTORY ${PROJECT_SOURCE_DIR}/licenses DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/qoc)
endif()
