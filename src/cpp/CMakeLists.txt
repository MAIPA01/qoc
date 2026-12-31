# The library for C++, only headers: qoc::qoc, and qoc::crypt, which is the same with encryption.
set(QOC_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include)
set(QOC_MODULE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/module)
file(GLOB_RECURSE QOC_HEADERS CONFIGURE_DEPENDS ${QOC_INCLUDE_DIR}/*.hpp)

# region LIBRARY
add_library(qoc INTERFACE)
add_library(qoc::qoc ALIAS qoc)
target_sources(qoc INTERFACE FILE_SET HEADERS BASE_DIRS ${QOC_INCLUDE_DIR} FILES ${QOC_HEADERS})
target_compile_features(qoc INTERFACE cxx_std_20)
# the installed qoc links mstd in qocConfig.cmake (installed with qoc or separately)
target_link_libraries(qoc INTERFACE Threads::Threads $<BUILD_INTERFACE:mstd::mstd>)
# endregion

# region ENCRYPTION
if(QOC_ENABLE_ENCRYPTION)
	add_library(qoc_monocypher STATIC ${QOC_MONOCYPHER_DIR}/monocypher.c)
	add_library(qoc::monocypher ALIAS qoc_monocypher)
	target_include_directories(qoc_monocypher SYSTEM PUBLIC $<BUILD_INTERFACE:${QOC_MONOCYPHER_DIR}>
		$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/qoc/monocypher>
	)
	set_target_properties(qoc_monocypher PROPERTIES EXPORT_NAME monocypher POSITION_INDEPENDENT_CODE ON)
	# without it computing the key in Debug would take very long
	if(NOT MSVC)
		target_compile_options(qoc_monocypher PRIVATE $<$<CONFIG:Debug>:-O2>)
	endif()

	add_library(qoc_crypt INTERFACE)
	add_library(qoc::crypt ALIAS qoc_crypt)
	set_target_properties(qoc_crypt PROPERTIES EXPORT_NAME crypt)
	target_link_libraries(qoc_crypt INTERFACE qoc qoc_monocypher $<$<PLATFORM_ID:Windows>:bcrypt>)
	target_compile_definitions(qoc_crypt INTERFACE QOC_ENABLE_ENCRYPTION)
	
endif()
# endregion

# region MODULES
if(QOC_BUILD_MODULES)
	if(CMAKE_VERSION VERSION_LESS 3.28)
		message(FATAL_ERROR "QOC_BUILD_MODULES requires CMake 3.28 or newer")
	endif()
	# without optimizations {fmt} uses #pragma GCC optimize, which GCC cannot write to a module (GCC bug 108080)
	if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND (CMAKE_BUILD_TYPE STREQUAL "" OR CMAKE_BUILD_TYPE STREQUAL "Debug"))
		message(WARNING "GCC builds modules only with optimizations (e.g. CMAKE_BUILD_TYPE=Release), see GCC bug 108080")
	endif()

	set_source_files_properties(${QOC_MODULE_DIR}/qoc.mpp PROPERTIES LANGUAGE CXX)
	add_library(qoc_modules STATIC)
	add_library(qoc::modules ALIAS qoc_modules)
	target_sources(qoc_modules PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${QOC_MODULE_DIR} FILES ${QOC_MODULE_DIR}/qoc.mpp)
	target_compile_features(qoc_modules PUBLIC cxx_std_20)
	target_link_libraries(qoc_modules PUBLIC $<IF:$<BOOL:${QOC_ENABLE_ENCRYPTION}>,qoc::crypt,qoc::qoc>)
	if(PROJECT_IS_TOP_LEVEL)
		target_link_libraries(qoc_modules PRIVATE qoc_warnings)
	endif()
endif()
# endregion

# region HEADER_CHECK
if(PROJECT_IS_TOP_LEVEL)
	set(QOC_CHECKED_HEADERS ${QOC_HEADERS})
	if(QOC_ENABLE_ENCRYPTION)
		set(QOC_CHECKED_LIBRARY qoc::crypt)
	else()
		set(QOC_CHECKED_LIBRARY qoc::qoc)
		list(FILTER QOC_CHECKED_HEADERS EXCLUDE REGEX "crypt\\.hpp$")
	endif()
	qoc_add_header_check(qoc_header_check_cpp ${QOC_CHECKED_LIBRARY} ${PROJECT_SOURCE_DIR}/.clang-tidy ${QOC_INCLUDE_DIR}
		${QOC_CHECKED_HEADERS}
	)
endif()
# endregion

# region INSTALL
if(QOC_INSTALL)
	install(TARGETS qoc EXPORT qocTargets FILE_SET HEADERS DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
	qoc_install_package(qoc)
	if(QOC_ENABLE_ENCRYPTION)
		set(QOC_CONFIG_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/qoc)
		install(TARGETS qoc_crypt qoc_monocypher EXPORT qocCryptTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
		install(EXPORT qocCryptTargets NAMESPACE qoc:: DESTINATION ${QOC_CONFIG_DIR})
		install(FILES ${QOC_MONOCYPHER_DIR}/monocypher.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/qoc/monocypher)
	endif()
	# the module like a header: only its interface, compiled in the project that uses it (find_package(qoc COMPONENTS
	# modules)), so also without QOC_BUILD_MODULES
	install(FILES ${QOC_MODULE_DIR}/qoc.mpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/qoc/module)
endif()
# endregion
