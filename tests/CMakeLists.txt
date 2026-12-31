add_executable(qoc_test test.cpp)
target_link_libraries(qoc_test PRIVATE qoc::qoc $<TARGET_NAME_IF_EXISTS:qoc::crypt>)
target_compile_definitions(qoc_test PRIVATE QOC_TESTS="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME qoc_test COMMAND qoc_test)

# Written in C, to be sure that qoc.h does not need C++
add_executable(qoc_c_test test_c.c)
target_link_libraries(qoc_c_test PRIVATE qoc::c)
target_compile_definitions(qoc_c_test PRIVATE QOC_TESTS="${CMAKE_CURRENT_SOURCE_DIR}" $<$<BOOL:${QOC_ENCRYPTION}>:QOC_ENCRYPTION>)
set_target_properties(qoc_c_test PROPERTIES C_STANDARD 99 C_EXTENSIONS OFF LINKER_LANGUAGE C)
if(WIN32) # Windows looks for a DLL next to the program
    target_compile_definitions(qoc_c_test PRIVATE _CRT_SECURE_NO_WARNINGS) # otherwise it warns about fopen and sprintf
    add_custom_command(TARGET qoc_c_test POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:qoc_c> $<TARGET_FILE_DIR:qoc_c_test>)
endif()
add_test(NAME qoc_c_test COMMAND qoc_c_test)

# Measures speed: see bench.py
add_executable(qoc_bench bench.cpp)
target_link_libraries(qoc_bench PRIVATE qoc::qoc)
