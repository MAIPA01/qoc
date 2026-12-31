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

/* ---- Packing ---- */

enum { QOC_FAST = 0, QOC_HIGH = 1, QOC_MAX = 2, QOC_ULTRA = 3 };  /* modes, from the quickest to the smallest result */
enum { QOC_FILTER_AUTO = 0, QOC_FILTER_NONE = 1, QOC_FILTER_X86 = 2, QOC_FILTER_ARM = 3, QOC_FILTER_DELTA = 4 };

/* The same options as in the qoc program. Zero always means the default, so set only what you need:
       qoc_options options = {0};
       options.mode = QOC_HIGH;                                                                     */
typedef struct qoc_options {
    int         mode;          /* QOC_FAST ... QOC_ULTRA */
    unsigned    threads;
    int         single;        /* for folders: 1 = every file on its own, so that one file can be unpacked in a moment */
    uint64_t    package_size;  /* cut the result into packages of at most this size: a.qoc, a.001.qoc, ...; at least 1024 */
    const char* password;      /* NULL or empty = do not encrypt */
    size_t      block;         /* how much data to pack together; less needs less memory, 1 MB to 256 MB (default) */
    size_t      chunk;         /* the largest chunk, 1 KB to 64 MB */
    unsigned    unit;          /* the unit in bytes that chunks normally use, 1 (default) to 255 */
    int         force_unit;    /* 1 = every chunk uses exactly `unit` */
    int         filter;        /* QOC_FILTER_AUTO: every chunk chooses its filter; the others force one */
    int         reserved[8];   /* for the future, has to be 0 */
} qoc_options;

typedef struct qoc_result {
    uint64_t size, packed_size;
    size_t   packages;
    size_t   skipped;          /* links and special files, which are not packed */
} qoc_result;

/* Packs a file or a whole folder on the disk. `options` and `result` may be NULL. */
QOC_API int qoc_pack(const char* input, const char* output, const qoc_options* options, qoc_result* result);

/* Packs and unpacks data in memory. The size of the result goes to `result_size`. Release the result with qoc_free.
   `single` and `package_size` do not matter here. `password` is NULL if there is none. */
QOC_API void* qoc_encode(const void* data, size_t size, const qoc_options* options, size_t* result_size);
QOC_API void* qoc_decode(const void* packed, size_t size, const char* password, unsigned threads, size_t* result_size);
QOC_API void  qoc_free(void* result);  /* NULL is fine */

/* ---- A packed folder or file ---- */

typedef struct qoc_archive qoc_archive;

typedef struct qoc_entry {
    const char* path;       /* with slashes "/", folders end with one; valid until qoc_close */
    uint64_t    size;       /* in bytes, after unpacking */
    int64_t     time;       /* last change, seconds since 1970-01-01 UTC */
    int         is_folder;
    int         is_program; /* may it be run? */
} qoc_entry;

/* Is a password needed to open it? 1 = yes, 0 = no, -1 = it cannot be read, see qoc_error. */
QOC_API int qoc_is_locked(const char* path);
QOC_API int qoc_is_locked_memory(const void* packed, size_t size);

/* Opens an archive on the disk, also one split into packages. `password` is NULL if there is none.
   The contents stay on the disk. Such an archive may be used by one thread at a time. */
QOC_API qoc_archive* qoc_open(const char* path, const char* password);

/* Opens an archive in memory, without copying it, so `packed` must stay valid until qoc_close.
   Many threads may use it at once. */
QOC_API qoc_archive* qoc_open_memory(const void* packed, size_t size, const char* password);

QOC_API void qoc_close(qoc_archive* archive);  /* NULL is fine */

QOC_API int      qoc_is_folder(const qoc_archive* archive);    /* 0: it holds one file */
QOC_API uint64_t qoc_packed_size(const qoc_archive* archive);

/* The list of files and folders. A packed file that is not a folder is one entry with an empty path. */
QOC_API size_t qoc_count(const qoc_archive* archive);
QOC_API int    qoc_get(const qoc_archive* archive, size_t index, qoc_entry* entry);
QOC_API size_t qoc_find(const qoc_archive* archive, const char* path);  /* the index, or QOC_NOT_FOUND */
#define QOC_NOT_FOUND ((size_t)-1)

/* Unpacks `size` bytes of a file, starting at `offset`, to `out`. */
QOC_API int qoc_read(const qoc_archive* archive, size_t index, uint64_t offset, void* out, size_t size, unsigned threads);

/* Unpacks to the disk.
     a folder:  to the folder `target`. `paths` are `count` files or subfolders to unpack; count 0 = everything.
                Existing files are not overwritten.
     a file:    to the file `target`; count has to be 0.
   The number of unpacked files goes to `files`, which may be NULL. */
QOC_API int qoc_extract(const qoc_archive* archive, const char* target, const char* const* paths, size_t count, unsigned threads, size_t* files);

#ifdef __cplusplus
}
#endif

#endif
