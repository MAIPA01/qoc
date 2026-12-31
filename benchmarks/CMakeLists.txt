# benchmarks of both libraries (build in Release):
#   qoc-benchmarks       Google Benchmark, data made by the program
#   qoc-data-benchmark   your own files and folders, also used by compare.py, which compares qoc with other programs
file(GLOB QOC_BENCHMARK_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*_benchmarks.cpp)
if(NOT TARGET qoc::qoc_c)
	list(FILTER QOC_BENCHMARK_SOURCES EXCLUDE REGEX "/c_benchmarks\\.cpp$")
endif()
add_executable(qoc-benchmarks ${QOC_BENCHMARK_SOURCES})
target_link_libraries(qoc-benchmarks PRIVATE qoc::qoc $<TARGET_NAME_IF_EXISTS:qoc::qoc_c> benchmark::benchmark_main)
qoc_configure_program(qoc-benchmarks)

add_executable(qoc-data-benchmark ${CMAKE_CURRENT_SOURCE_DIR}/data/main.cpp)
target_link_libraries(qoc-data-benchmark PRIVATE qoc::qoc)
qoc_configure_program(qoc-data-benchmark)

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE STREQUAL "Release")
	message(STATUS "qoc: benchmarks make sense only with CMAKE_BUILD_TYPE=Release (now: ${CMAKE_BUILD_TYPE})")
endif()
