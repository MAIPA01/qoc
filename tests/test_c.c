/* Tests of the functions for C. Usage: qoc_c_test PATH_OF_THE_QOC_PROGRAM */
#include <qoc/qoc.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void expect(int ok, const char* what) {
    if (ok) return;
    printf("ERROR: %s (last error: %s)\n", what, qoc_error());
    exit(1);
}

static void* load(const char* name, size_t* size) {
    FILE* file = fopen(name, "rb");
    void* data;
    expect(file != NULL, name);
    fseek(file, 0, SEEK_END);
    *size = (size_t)ftell(file);
    fseek(file, 0, SEEK_SET);
    data = malloc(*size + 1);
    expect(data && fread(data, 1, *size, file) == *size, "reading a file");
    fclose(file);
    return data;
}

/* Reads the packed folder with this test's own source and compares it with the original. */
static void check_folder(const qoc_archive* archive) {
    size_t i, size, index = qoc_find(archive, "tests/test_c.c");
    char *original = load(QOC_TESTS "/test_c.c", &size), *unpacked = malloc(size);
    qoc_entry entry;

    expect(qoc_count(archive) > 3 && index != QOC_NOT_FOUND, "finding a file");
    expect(qoc_find(archive, "tests/missing") == QOC_NOT_FOUND, "finding a missing file");
    expect(qoc_get(archive, index, &entry) && !strcmp(entry.path, "tests/test_c.c") && entry.size == size && !entry.is_folder && entry.time > 0, "description of a file");
    expect(!qoc_get(archive, qoc_count(archive), &entry), "an entry that does not exist");
    expect(qoc_get(archive, qoc_find(archive, "tests/"), &entry) && entry.is_folder, "description of a folder");

    expect(qoc_read(archive, index, 0, unpacked, size, 0) && !memcmp(unpacked, original, size), "content of a file");
    for (i = 0; i + 10 <= size; i += 997)
        expect(qoc_read(archive, index, i, unpacked, 10, 1) && !memcmp(unpacked, original + i, 10), "a part of a file");
    expect(!qoc_read(archive, index, size - 5, unpacked, 6, 1), "reading past the end");
    free(original);
    free(unpacked);
}

int main(int argc, char** argv) {
    static unsigned char data[300000];
    char command[4096];
    size_t i, packed_size, size;
    void *packed, *back;
    qoc_archive* archive;
    qoc_entry entry;
    int mode;

    for (i = 0; i < sizeof data; ++i) data[i] = (unsigned char)(i * i / 1000 % 251);
    for (mode = QOC_FAST; mode <= QOC_ULTRA; ++mode) {
        packed = qoc_encode(data, sizeof data, mode, 2, &packed_size);
        expect(packed && packed_size < sizeof data, "packing");
        back = qoc_decode(packed, packed_size, 0, &size);
        expect(back && size == sizeof data && !memcmp(back, data, size), "unpacking");
        qoc_free(back);

        archive = qoc_open_memory(packed, packed_size, NULL);
        expect(archive && qoc_count(archive) == 1 && qoc_get(archive, 0, &entry) && entry.size == sizeof data, "one file as an archive");
        expect(!qoc_extract(archive, "nowhere", NULL, 1), "extracting something that is not a folder");
        qoc_close(archive);

        expect(!qoc_decode(packed, packed_size - 1, 0, &size) && qoc_error()[0], "a file cut off");
        ((unsigned char*)packed)[packed_size / 2] ^= 1;
        expect(!qoc_decode(packed, packed_size, 0, &size), "a damaged file");
        qoc_free(packed);
    }
    packed = qoc_encode(NULL, 0, QOC_HIGH, 1, &packed_size);
    back = qoc_decode(packed, packed_size, 1, &size);
    expect(packed && back && size == 0, "empty data");
    qoc_free(packed);
    qoc_free(back);
    expect(!qoc_encode(data, 10, 7, 1, &size), "a mode that does not exist");
    expect(!qoc_open("missing.qoc", NULL) && !qoc_open_memory("abc", 3, NULL), "opening something that is not an archive");
    qoc_close(NULL);
    qoc_free(NULL);

    if (argc > 1) {
        remove("c-test.qoc");
        /* The outer quotes are for cmd.exe on Windows, which takes one pair away. */
#ifdef _WIN32
        sprintf(command, "\"\"%s\" c \"%s\" c-test.qoc -m high --single\"", argv[1], QOC_TESTS);
#else
        sprintf(command, "\"%s\" c \"%s\" c-test.qoc -m high --single", argv[1], QOC_TESTS);
#endif
        expect(system(command) == 0, "running the qoc program");
        archive = qoc_open("c-test.qoc", NULL);
        expect(archive != NULL, "opening an archive on the disk");
        check_folder(archive);
        qoc_close(archive);

        packed = load("c-test.qoc", &packed_size);
        archive = qoc_open_memory(packed, packed_size, NULL);
        expect(archive != NULL, "opening an archive in memory");
        check_folder(archive);
        qoc_close(archive);
        free(packed);
        remove("c-test.qoc");
    }
    printf("functions for C OK\n");
    return 0;
}
