# The library for C and other languages: a cover for the library for C++. A program that uses the shared library needs neither
# a C++ compiler nor its standard library to build; the static one has to be linked by a C++ compiler (CMake does it itself
# when C++ is enabled in the project).
set(QOC_C_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include)
set(QOC_C_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)
file(GLOB_RECURSE QOC_C_HEADERS CONFIGURE_DEPENDS ${QOC_C_INCLUDE_DIR}/*.h)

# region LIBRARY
if(QOC_BUILD_SHARED)
	add_library(qoc_c SHARED)
else()
	add_library(qoc_c STATIC)
endif()
add_library(qoc::qoc_c ALIAS qoc_c)
target_sources(qoc_c PRIVATE ${QOC_C_SOURCE_DIR}/qoc/qoc.cpp
	PUBLIC FILE_SET HEADERS BASE_DIRS ${QOC_C_INCLUDE_DIR} FILES ${QOC_C_HEADERS}
)
target_compile_features(qoc_c PRIVATE cxx_std_20)
target_link_libraries(qoc_c PRIVATE Threads::Threads)
# only the headers of the libraries for C++ and {fmt} without its compiled part: everything goes into this library, so its
# users need nothing else
foreach(QOC_C_USED mstd::mstd fmt::fmt)
	target_include_directories(qoc_c SYSTEM PRIVATE
		$<BUILD_INTERFACE:$<TARGET_PROPERTY:${QOC_C_USED},INTERFACE_INCLUDE_DIRECTORIES>>
	)
endforeach()
target_include_directories(qoc_c PRIVATE $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src/cpp/include>)
target_compile_definitions(qoc_c PRIVATE FMT_HEADER_ONLY)
if(QOC_ENABLE_ENCRYPTION)
	target_sources(qoc_c PRIVATE $<TARGET_OBJECTS:qoc_monocypher>)
	target_include_directories(qoc_c SYSTEM PRIVATE $<BUILD_INTERFACE:${QOC_MONOCYPHER_DIR}>)
	target_compile_definitions(qoc_c PRIVATE QOC_ENABLE_ENCRYPTION)
	target_link_libraries(qoc_c PRIVATE $<$<PLATFORM_ID:Windows>:bcrypt>)
endif()
set_target_properties(qoc_c PROPERTIES DEFINE_SYMBOL QOC_EXPORTS CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
	POSITION_INDEPENDENT_CODE ON VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR}
)
if(QOC_BUILD_SHARED)
	target_compile_definitions(qoc_c PUBLIC QOC_SHARED_LIBS)
	if(UNIX AND NOT APPLE)
		target_link_options(qoc_c PRIVATE -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports.map)
		set_property(TARGET qoc_c APPEND PROPERTY LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/exports.map)
	endif()
endif()
if(PROJECT_IS_TOP_LEVEL)
	target_link_libraries(qoc_c PRIVATE $<BUILD_INTERFACE:qoc_warnings>)
	if(QOC_ENABLE_CLANG_TIDY)
		qoc_enable_clang_tidy(qoc_c)
	endif()
endif()
# endregion

# region HEADER_CHECK
if(PROJECT_IS_TOP_LEVEL)
	qoc_add_header_check(qoc_header_check_c qoc::qoc_c ${QOC_C_INCLUDE_DIR}/.clang-tidy ${QOC_C_INCLUDE_DIR} ${QOC_C_HEADERS})
endif()
# endregion

# region INSTALL
if(QOC_INSTALL)
	install(TARGETS qoc_c EXPORT qoc_cTargets
		RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
		LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
		ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
		FILE_SET HEADERS DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
	)
	qoc_install_package(qoc_c)
endif()
# endregion
