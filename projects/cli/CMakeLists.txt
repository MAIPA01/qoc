include(GNUInstallDirs)

# the qoc program for the command line
add_executable(qoc_cli ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)
set_target_properties(qoc_cli PROPERTIES OUTPUT_NAME qoc)
target_include_directories(qoc_cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(qoc_cli PRIVATE ${QOC_CPP_LIBRARY})
if(MINGW)
	target_link_options(qoc_cli PRIVATE -municode)
endif()
qoc_configure_program(qoc_cli COVERAGE)

if(QOC_INSTALL)
	install(TARGETS qoc_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
