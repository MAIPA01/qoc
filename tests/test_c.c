/* Tests of the functions for C. */
#include <qoc/qoc.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef QOC_ENCRYPTION
#define PASSWORDS 2
#else
#define PASSWORDS 1
#endif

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

static const char* const wanted[2] = {"tests/test_c.c", "tests/test.cpp"};

static void remove_extracted(const char* target) {
    char name[200];
    int i;
    for (i = 0; i < 2; ++i) {
        sprintf(name, "%s/%s", target, wanted[i]);
        remove(name);
    }
}

int main(void) {
    static unsigned char data[300000];
    size_t i, packed_size, size;
    void *packed, *back;
    qoc_archive* archive;
    qoc_entry entry;
    qoc_options options = {0};
    qoc_result result;
    char name[200];
    int mode;

    for (i = 0; i < sizeof data; ++i) data[i] = (unsigned char)(i * i / 1000 % 251);
    for (mode = QOC_FAST; mode <= QOC_ULTRA; ++mode) {
        options.mode = mode;
        options.threads = 2;
        packed = qoc_encode(data, sizeof data, &options, &packed_size);
        expect(packed && packed_size < sizeof data, "packing");
        back = qoc_decode(packed, packed_size, NULL, 0, &size);
        expect(back && size == sizeof data && !memcmp(back, data, size), "unpacking");
        qoc_free(back);

        archive = qoc_open_memory(packed, packed_size, NULL);
        expect(archive && qoc_count(archive) == 1 && qoc_get(archive, 0, &entry) && entry.size == sizeof data, "one file as an archive");
        expect(!qoc_is_folder(archive) && qoc_packed_size(archive) == packed_size && !qoc_is_locked_memory(packed, packed_size), "about one file");
        expect(!qoc_extract(archive, "nowhere", wanted, 1, 1, NULL), "paths in something that is not a folder");
        qoc_close(archive);

        expect(!qoc_decode(packed, packed_size - 1, NULL, 0, &size) && qoc_error()[0], "a file cut off");
        ((unsigned char*)packed)[packed_size / 2] ^= 1;
        expect(!qoc_decode(packed, packed_size, NULL, 0, &size), "a damaged file");
        qoc_free(packed);
    }
    packed = qoc_encode(NULL, 0, NULL, &packed_size);
    back = qoc_decode(packed, packed_size, NULL, 1, &size);
    expect(packed && back && size == 0, "empty data");
    qoc_free(packed);
    qoc_free(back);
    options.mode = 7;
    expect(!qoc_encode(data, 10, &options, &size), "a mode that does not exist");
    options.mode = QOC_FAST;
    options.chunk = 3;
    expect(!qoc_encode(data, 10, &options, &size), "a chunk that is too small");
    expect(!qoc_open("missing.qoc", NULL) && !qoc_open_memory("abc", 3, NULL), "opening something that is not an archive");
    qoc_close(NULL);
    qoc_free(NULL);

    /* A folder: once as it is, once with a password and in packages. */
    for (i = 0; i < PASSWORDS; ++i) {
        const char* password = i ? "a password" : NULL;
        const char* target = i ? "c-test-out1" : "c-test-out0";
        qoc_options folder = {0};
        folder.mode = QOC_HIGH;
        folder.single = 1;
        folder.password = password;
        folder.package_size = i ? 40000 : 0;
        remove_extracted(target);  /* left by an earlier run that failed */
        expect(qoc_pack(QOC_TESTS, "c-test.qoc", &folder, &result) && result.size > result.packed_size && (result.packages > 1) == (i == 1), "packing a folder");
        expect(qoc_is_locked("c-test.qoc") == (int)i && qoc_is_locked("missing.qoc") == -1, "is a password needed");
        expect(!i || !qoc_open("c-test.qoc", "wrong"), "wrong password accepted");
        archive = qoc_open("c-test.qoc", password);
        expect(archive && qoc_is_folder(archive), "opening an archive on the disk");
        check_folder(archive);
        expect(qoc_extract(archive, target, wanted, 2, 0, &size) && size == 2, "extracting files");
        expect(!qoc_extract(archive, target, NULL, 0, 0, &size), "overwriting files");
        qoc_close(archive);
        sprintf(name, "%s/%s", target, wanted[0]);
        back = load(name, &size);
        packed = load(QOC_TESTS "/test_c.c", &packed_size);
        expect(size == packed_size && !memcmp(back, packed, size), "content of an extracted file");
        free(back);
        free(packed);
        remove_extracted(target);

        if (i) {
            size_t part;
            remove("c-test.qoc");
            for (part = 1; part < result.packages; ++part) {
                sprintf(name, "c-test.%03d.qoc", (int)part);
                remove(name);
            }
            continue;
        }
        packed = load("c-test.qoc", &packed_size);
        archive = qoc_open_memory(packed, packed_size, NULL);
        expect(archive != NULL, "opening an archive in memory");
        check_folder(archive);
        qoc_close(archive);
        free(packed);
    }
    printf("functions for C OK\n");
    return 0;
}
