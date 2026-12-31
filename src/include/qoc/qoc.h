/* QOC for C and for languages that can call C (Python, C#, Rust...).

   This is only a thin cover: the work is done by the C++ code behind it. Link with the library qoc_c.
   A program that uses it needs neither C++ nor a new compiler, C99 is enough.

   Functions that return a pointer give NULL if something goes wrong, and those that return int give 0.
   qoc_error() then tells what happened. All texts are UTF-8, also on Windows.
   `threads`: how many threads to use, 0 = as many as the processor has. */

#ifndef QOC_H
#define QOC_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(QOC_BUILD)
#define QOC_API __declspec(dllexport)
#elif defined(_WIN32) && !defined(QOC_STATIC)
#define QOC_API __declspec(dllimport)
#elif defined(__GNUC__)
#define QOC_API __attribute__((visibility("default")))
#else
#define QOC_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* What went wrong in the last failed call in this thread. Valid until the next failed call. */
QOC_API const char* qoc_error(void);

/* ---- Data in memory ---- */

enum { QOC_FAST = 0, QOC_HIGH = 1, QOC_MAX = 2, QOC_ULTRA = 3 };  /* from the quickest to the smallest */

/* Packs or unpacks data. The size of the result goes to `result_size`. Release the result with qoc_free. */
QOC_API void* qoc_encode(const void* data, size_t size, int mode, unsigned threads, size_t* result_size);
QOC_API void* qoc_decode(const void* packed, size_t size, unsigned threads, size_t* result_size);
QOC_API void  qoc_free(void* result);  /* NULL is fine */

/* ---- A packed folder or file ---- */

typedef struct qoc_archive qoc_archive;

typedef struct qoc_entry {
    const char* path;       /* with slashes "/"; valid until qoc_close */
    uint64_t    size;       /* in bytes, after unpacking */
    int64_t     time;       /* last change, seconds since 1970-01-01 UTC */
    int         is_folder;
    int         is_program; /* may it be run? */
} qoc_entry;

/* Opens an archive on the disk, also one split into packages. `password` is NULL if there is none.
   The contents stay on the disk. Such an archive may be used by one thread at a time. */
QOC_API qoc_archive* qoc_open(const char* path, const char* password);

/* Opens an archive in memory, without copying it, so `packed` must stay valid until qoc_close.
   Many threads may use it at once. */
QOC_API qoc_archive* qoc_open_memory(const void* packed, size_t size, const char* password);

QOC_API void qoc_close(qoc_archive* archive);  /* NULL is fine */

/* The list of files and folders. A single packed file that is not a folder is one entry with an empty path. */
QOC_API size_t qoc_count(const qoc_archive* archive);
QOC_API int    qoc_get(const qoc_archive* archive, size_t index, qoc_entry* entry);
QOC_API size_t qoc_find(const qoc_archive* archive, const char* path);  /* the index, or QOC_NOT_FOUND */
#define QOC_NOT_FOUND ((size_t)-1)

/* Unpacks `size` bytes of a file, starting at `offset`, to `out`. */
QOC_API int qoc_read(const qoc_archive* archive, size_t index, uint64_t offset, void* out, size_t size, unsigned threads);

/* Unpacks a packed folder to the disk, or only the file or subfolder `path` if it is not NULL. Overwrites nothing. */
QOC_API int qoc_extract(const qoc_archive* archive, const char* target, const char* path, unsigned threads);

#ifdef __cplusplus
}
#endif

#endif
