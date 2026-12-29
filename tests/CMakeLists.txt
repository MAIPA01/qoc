add_executable(qoc_test test.cpp)
target_link_libraries(qoc_test PRIVATE qoc::qoc)
add_test(NAME qoc_test COMMAND qoc_test)
