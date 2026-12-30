add_executable(qoc_test test.cpp)
target_link_libraries(qoc_test PRIVATE qoc::qoc $<TARGET_NAME_IF_EXISTS:qoc::crypt>)
target_compile_definitions(qoc_test PRIVATE QOC_TESTS="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME qoc_test COMMAND qoc_test)

# Measures speed: see bench.py
add_executable(qoc_bench bench.cpp)
target_link_libraries(qoc_bench PRIVATE qoc::qoc)
