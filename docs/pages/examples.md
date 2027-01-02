# Examples {#examples}

Every example is a program `qoc-example-<language>-<name>` built with `QOC_BUILD_EXAMPLES` and a test (`ctest -L examples`)
which checks its output (the comment at the top of the file).

## C++: a folder
@include cpp/pack_folder/main.cpp

## C++: single files for a game
@include cpp/one_file/main.cpp

## C++: a large file: progress, stopping, reading piece by piece
@include cpp/large_file/main.cpp

## C++: data in memory
@include cpp/memory/main.cpp

## C++: errors
@include cpp/errors/main.cpp

## C: a folder
@include c/pack_folder/main.c

## C: data in memory
@include c/memory/main.c
