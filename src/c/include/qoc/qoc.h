/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

/* QOC for C and for languages that can call C (Python, C#, Rust...). */
#pragma once
#ifndef _QOC_C_H_
#define _QOC_C_H_

/**
 * @defgroup qoc_c qoc for C
 * @brief The library for C and other languages: everything the library for C++ can do (<qoc/qoc.h>).
 * @details Functions that can fail return qoc_result_t, QOC_SUCCESS is 0. qoc_get_last_error_message() tells more about the last
 * error. All texts are UTF-8, also on Windows. A parameter called `threads` is the number of threads to use, 0 = as many as the
 * processor has. Results go to parameters called `out_...`; when a function fails, they are not changed. Different threads may
 * call every function at the same time.
 * @{
 */

#include <qoc/detail/config.h>
#include <qoc/detail/export.h>
#include <qoc/detail/version.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

	/** @brief QOC_TRUE or QOC_FALSE. The same size in every language. */
	typedef uint8_t qoc_bool_t;
/** @brief No. */
#define QOC_FALSE 0
/** @brief Yes. */
#define QOC_TRUE 1

#pragma region RESULT

	/** @brief Result of a function. The numbers never change. From 3 on they are the same as qoc::error_code in C++. */
	typedef enum qoc_result_t _QOC_ENUM_TYPE(int32_t) {
		QOC_SUCCESS				   = 0,	 /**< everything went well */
		QOC_ERROR_OUT_OF_MEMORY	   = 1,	 /**< not enough memory */
		QOC_ERROR_OTHER			   = 2,	 /**< another error of the system, the message tells which */
		QOC_ERROR_INVALID_ARGUMENT = 3,	 /**< NULL where it is not allowed, or an option outside its limits */
		QOC_ERROR_NOT_QOC		   = 4,	 /**< the data does not start like a QOC file */
		QOC_ERROR_UNKNOWN_VERSION  = 5,	 /**< a kind of file this version does not know */
		QOC_ERROR_DAMAGED		   = 6,	 /**< the content makes no sense, or its checksum does not match */
		QOC_ERROR_CUT_OFF		   = 7,	 /**< the end of the file is missing */
		QOC_ERROR_MISSING_PACKAGE  = 8,	 /**< the file is cut off, or one of its packages is missing */
		QOC_ERROR_NEEDS_PASSWORD   = 9,	 /**< the file is encrypted and no password was given */
		QOC_ERROR_WRONG_PASSWORD   = 10, /**< the password is wrong, or the encrypted file was changed */
		QOC_ERROR_NO_ENCRYPTION	   = 11, /**< the library was built without encryption */
		QOC_ERROR_NO_RANDOM		   = 12, /**< the system gave no random bytes, so it is not possible to encrypt safely */
		QOC_ERROR_CANNOT_OPEN	   = 13, /**< a file or folder cannot be opened */
		QOC_ERROR_CANNOT_READ	   = 14, /**< a file or folder cannot be read */
		QOC_ERROR_CANNOT_WRITE	   = 15, /**< a file or folder cannot be written */
		QOC_ERROR_FILE_CHANGED	   = 16, /**< a file changed while it was being packed */
		QOC_ERROR_ALREADY_EXISTS   = 17, /**< a file of this name exists, or two files of the archive have one name here */
		QOC_ERROR_PATH_TOO_LONG	   = 18, /**< a path in the packed folder has more than 65000 bytes */
		QOC_ERROR_UNSAFE_PATH	   = 19, /**< a path in the archive leads outside the chosen folder */
		QOC_ERROR_NOT_FOUND		   = 20, /**< there is no such file in the archive */
		QOC_ERROR_OUT_OF_RANGE	   = 21, /**< a place outside the data */
		QOC_ERROR_CANCELLED		   = 22, /**< the function that follows the progress asked to stop */
		QOC_RESULT_MIN_NUM		   = QOC_SUCCESS,		  /**< the lowest value */
		QOC_RESULT_MAX_NUM		   = QOC_ERROR_CANCELLED, /**< the highest value */
	} qoc_result_t;

	_QOC_STATIC_ASSERT(sizeof(qoc_result_t) == 4, qoc_result_has_4_bytes);

	/** @brief Name of the result, for example "QOC_ERROR_DAMAGED"; "UNKNOWN" for a value that is not defined. */
	QOC_NODISCARD QOC_API const char* qoc_result_to_string(qoc_result_t result);
	/** @brief One sentence for people that explains the result. */
	QOC_NODISCARD QOC_API const char* qoc_get_result_message(qoc_result_t result);
	/**
	 * @brief More about the last error in this thread, for example which file cannot be opened.
	 * @return The text, valid until the next error in this thread; empty if there was none.
	 */
	QOC_NODISCARD QOC_API const char* qoc_get_last_error_message(void);
#pragma endregion

#pragma region VERSION
	/** @brief QOC_VERSION_INT of the compiled library: a program can check whether a shared library fits its header. */
	QOC_NODISCARD QOC_API int32_t qoc_get_version(void);
#pragma endregion

#pragma region PROGRESS
	/**
	 * @brief A function that follows long work and may stop it.
	 * @details Only the thread that called the library calls it. It should be quick, because it may be called thousands of times,
	 * and it must not throw C++ exceptions or jump out with longjmp.
	 * @param user_data The pointer from the options.
	 * @param done How many bytes are done.
	 * @param total All bytes. If everything goes well, the last call has done == total.
	 * @return QOC_TRUE to go on, QOC_FALSE to stop: the work ends with QOC_ERROR_CANCELLED.
	 */
	typedef qoc_bool_t (*qoc_progress_t)(void* user_data, uint64_t done, uint64_t total);
#pragma endregion

#pragma region PACKING

	/** @brief How thoroughly to pack. Unpacking always works the same way. */
	typedef enum qoc_mode_t _QOC_ENUM_TYPE(int32_t) {
		QOC_MODE_FAST	 = 0,			   /**< the fastest */
		QOC_MODE_HIGH	 = 1,			   /**< looks for repeats in many places */
		QOC_MODE_MAX	 = 2,			   /**< chooses the cheapest sequence of blocks */
		QOC_MODE_ULTRA	 = 3,			   /**< the same, but searches much more thoroughly; the slowest */
		QOC_MODE_MIN_NUM = QOC_MODE_FAST,  /**< the lowest value */
		QOC_MODE_MAX_NUM = QOC_MODE_ULTRA, /**< the highest value */
	} qoc_mode_t;

	_QOC_STATIC_ASSERT(sizeof(qoc_mode_t) == 4, qoc_mode_has_4_bytes);

	/** @brief Name of the mode, for example "QOC_MODE_FAST"; "UNKNOWN" for a value that is not defined. */
	QOC_NODISCARD QOC_API const char* qoc_mode_to_string(qoc_mode_t mode);

	/** @brief A change made to the data before packing, undone after unpacking. */
	typedef enum qoc_filter_t _QOC_ENUM_TYPE(int32_t) {
		QOC_FILTER_AUTO	   = 0,				   /**< every chunk chooses the best of all filters */
		QOC_FILTER_NONE	   = 1,				   /**< no filter */
		QOC_FILTER_X86	   = 2,				   /**< for x86 programs */
		QOC_FILTER_ARM64   = 3,				   /**< for 64-bit ARM programs */
		QOC_FILTER_DELTA   = 4,				   /**< differences, for example for tables */
		QOC_FILTER_MIN_NUM = QOC_FILTER_AUTO,  /**< the lowest value */
		QOC_FILTER_MAX_NUM = QOC_FILTER_DELTA, /**< the highest value */
	} qoc_filter_t;

	_QOC_STATIC_ASSERT(sizeof(qoc_filter_t) == 4, qoc_filter_has_4_bytes);

	/** @brief Name of the filter, for example "QOC_FILTER_X86"; "UNKNOWN" for a value that is not defined. */
	QOC_NODISCARD QOC_API const char* qoc_filter_to_string(qoc_filter_t filter);

	/**
	 * @brief Options of packing. Zero always means the default, so set only what you need:
	 * `qoc_options_t options = {0}; options.mode = QOC_MODE_HIGH;`
	 */
	typedef struct qoc_options_t {
		/** @brief How thoroughly to pack. */
		qoc_mode_t mode;
		/** @brief How many threads to use, 0 = as many as the processor has. The result does not depend on it. */
		uint32_t threads;
		/** @brief The password, NULL = do not encrypt. An empty one is an error. */
		const char* password;
		/** @brief Follows the work and may stop it, may be NULL. If it stops, no result appears. */
		qoc_progress_t progress;
		/** @brief Any pointer for `progress`. */
		void* user_data;
		/** @brief Cut the result into packages of at most this size: a.qoc, a.001.qoc, ...; at least 1024, 0 = one file. */
		uint64_t package_size;
		/** @brief How much data to pack together, 1 MB to 256 MB (default). A smaller block needs less memory. */
		uint64_t block;
		/** @brief The largest chunk, 1 KB to 64 MB, 0 = depends on the mode. */
		uint64_t chunk;
		/** @brief The unit in bytes that chunks normally use, 1 (default) to 255. */
		uint32_t unit;
		/** @brief A filter for every chunk. */
		qoc_filter_t filter;
		/** @brief Every chunk uses exactly `unit`. */
		qoc_bool_t force_unit;
		/** @brief For folders: every file on its own, so that one file can be unpacked in a moment. The result is larger. */
		qoc_bool_t single;
		/** @brief For the future, has to be 0. */
		uint8_t reserved[30];
	} qoc_options_t;

	/** @brief What qoc_pack did. */
	typedef struct qoc_pack_stats_t {
		/** @brief Size of the data. */
		uint64_t size;
		/** @brief Size of the packed file, all packages together. */
		uint64_t packed_size;
		/** @brief Number of packages, 1 for one file. */
		uint64_t packages;
		/** @brief Links and special files, which are not packed. */
		uint64_t skipped;
	} qoc_pack_stats_t;

	/**
	 * @brief Packs a file or a whole folder on the disk. The data may be larger than memory.
	 * @param input The file or folder.
	 * @param output The packed file. An existing one is replaced, but only when the new one is ready: until then the data goes to
	 * `output`.unfinished, which disappears if packing fails.
	 * @param options Options of packing, NULL = the default ones.
	 * @param out_stats Sizes and other numbers, may be NULL.
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_pack(const char* input, const char* output, const qoc_options_t* options,
	  qoc_pack_stats_t* out_stats);

	/**
	 * @brief Packs data in memory.
	 * @param data The data, may be NULL when size is 0.
	 * @param size Size of the data in bytes.
	 * @param options Options of packing, NULL = the default ones; `single` and `package_size` do not matter here.
	 * @param out_packed The packed data. Release it with qoc_free().
	 * @param out_packed_size Size of the packed data in bytes.
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_pack_memory(const void* data, size_t size, const qoc_options_t* options,
	  void** out_packed, size_t* out_packed_size);

	/**
	 * @brief Unpacks data in memory. For a packed folder use qoc_archive_open_memory().
	 * @param packed The packed data.
	 * @param packed_size Size of the packed data in bytes.
	 * @param password The password, NULL if there is none.
	 * @param threads How many threads to use, 0 = as many as the processor has.
	 * @param out_data The data. Release it with qoc_free().
	 * @param out_size Size of the data in bytes.
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_unpack_memory(const void* packed, size_t packed_size, const char* password,
	  uint32_t threads, void** out_data, size_t* out_size);

	/** @brief Releases memory given by qoc_pack_memory() or qoc_unpack_memory(). NULL is fine. */
	QOC_API void qoc_free(void* data);

	/**
	 * @brief Releases the memory that unpacking keeps for the next calls in this thread. It is allocated again when it is
	 * needed. The memory is also released when the thread ends.
	 */
	QOC_API void qoc_release_thread_memory(void);
#pragma endregion

#pragma region ARCHIVE
	/** @brief A packed file opened for reading. Many threads may use one archive at once. */
	typedef struct qoc_archive_t qoc_archive_t;

	/** @brief A file or folder in an archive. */
	typedef struct qoc_entry_t {
		/** @brief Path with slashes "/", folders end with one. Valid until qoc_archive_close(). */
		const char* path;
		/** @brief Size in bytes, after unpacking. */
		uint64_t size;
		/** @brief Time of the last change, seconds since 1970-01-01 UTC. */
		int64_t time;
		/** @brief Is it a folder? */
		qoc_bool_t is_folder;
		/** @brief May it be run? For example a program or a script. */
		qoc_bool_t is_program;
	} qoc_entry_t;

	/** @brief Is a password needed to open this file on the disk? QOC_ERROR_NOT_QOC if it is another kind of file. */
	QOC_NODISCARD QOC_API qoc_result_t qoc_is_locked(const char* path, qoc_bool_t* out_locked);
	/** @brief Is a password needed to open this data? QOC_ERROR_NOT_QOC if it is another kind of data. */
	QOC_NODISCARD QOC_API qoc_result_t qoc_is_locked_memory(const void* packed, size_t packed_size, qoc_bool_t* out_locked);

	/**
	 * @brief Opens a packed file on the disk, also one split into packages. The contents stay on the disk until they are needed.
	 * @param path The packed file.
	 * @param password The password, NULL if there is none.
	 * @param threads How many threads to use for opening, 0 = as many as the processor has.
	 * @param out_archive The archive. Close it with qoc_archive_close().
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_archive_open(const char* path, const char* password, uint32_t threads,
	  qoc_archive_t** out_archive);
	/**
	 * @brief Opens a packed file in memory.
	 * @param packed The packed data. It is not copied, so it has to stay valid until qoc_archive_close().
	 * @param packed_size Size of the packed data in bytes.
	 * @param password The password, NULL if there is none.
	 * @param threads How many threads to use for opening, 0 = as many as the processor has.
	 * @param out_archive The archive. Close it with qoc_archive_close().
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_archive_open_memory(const void* packed, size_t packed_size, const char* password,
	  uint32_t threads, qoc_archive_t** out_archive);
	/** @brief Closes an archive. NULL is fine. */
	QOC_API void qoc_archive_close(qoc_archive_t* archive);

	/** @brief Is it a packed folder? Otherwise it holds one file. QOC_FALSE for NULL. */
	QOC_NODISCARD QOC_API qoc_bool_t qoc_archive_is_folder(const qoc_archive_t* archive);
	/** @brief Size of the data after unpacking, for a folder together with the list of files. 0 for NULL. */
	QOC_NODISCARD QOC_API uint64_t qoc_archive_size(const qoc_archive_t* archive);
	/** @brief Size of the packed file, without what encryption adds. 0 for NULL. */
	QOC_NODISCARD QOC_API uint64_t qoc_archive_packed_size(const qoc_archive_t* archive);

	/** @brief Number of files and folders. A packed file that is not a folder is one entry with an empty path. 0 for NULL. */
	QOC_NODISCARD QOC_API size_t qoc_archive_count(const qoc_archive_t* archive);
	/**
	 * @brief Gives one entry of the list.
	 * @param archive The archive.
	 * @param index Number of the entry, less than qoc_archive_count().
	 * @param out_entry The entry.
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_archive_get(const qoc_archive_t* archive, size_t index, qoc_entry_t* out_entry);
	/**
	 * @brief Finds the entry with this path.
	 * @param archive The archive.
	 * @param path The path as in qoc_entry_t.
	 * @param out_index Number of the entry.
	 * @return QOC_ERROR_NOT_FOUND if there is none.
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_archive_find(const qoc_archive_t* archive, const char* path, size_t* out_index);

	/**
	 * @brief Unpacks a part of a file to memory. To read a file piece by piece use qoc_reader_open(), which is much faster.
	 * @param archive The archive.
	 * @param index Number of the entry.
	 * @param offset The first byte of the file to unpack.
	 * @param out_data Where to put the bytes.
	 * @param size How many bytes to unpack.
	 * @param threads How many threads to use, 0 = as many as the processor has.
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_archive_read(const qoc_archive_t* archive, size_t index, uint64_t offset,
	  void* out_data, size_t size, uint32_t threads);

	/** @brief What to do when a file that should be unpacked already exists. */
	typedef enum qoc_existing_t _QOC_ENUM_TYPE(int32_t) {
		QOC_EXISTING_FAIL	   = 0,						 /**< QOC_ERROR_ALREADY_EXISTS, and nothing is written */
		QOC_EXISTING_SKIP	   = 1,						 /**< the file stays as it is, and the others are unpacked */
		QOC_EXISTING_OVERWRITE = 2,						 /**< the file is replaced; a folder in its place is still an error */
		QOC_EXISTING_MIN_NUM   = QOC_EXISTING_FAIL,		 /**< the lowest value */
		QOC_EXISTING_MAX_NUM   = QOC_EXISTING_OVERWRITE, /**< the highest value */
	} qoc_existing_t;

	_QOC_STATIC_ASSERT(sizeof(qoc_existing_t) == 4, qoc_existing_has_4_bytes);

	/** @brief Name of the choice, for example "QOC_EXISTING_SKIP"; "UNKNOWN" for a value that is not defined. */
	QOC_NODISCARD QOC_API const char* qoc_existing_to_string(qoc_existing_t existing);

	/** @brief Options of unpacking to the disk. Zero always means the default: unpack everything and never overwrite. */
	typedef struct qoc_extract_options_t {
		/** @brief Only for a packed folder: paths of files or subfolders to unpack, NULL when path_count is 0. */
		const char* const* paths;
		/** @brief Number of paths, 0 = everything. */
		size_t path_count;
		/** @brief Follows the work and may stop it, may be NULL. Files unpacked so far stay, but none without its end. */
		qoc_progress_t progress;
		/** @brief Any pointer for `progress`. */
		void* user_data;
		/** @brief What to do when a file already exists. */
		qoc_existing_t existing;
		/** @brief How many threads to use, 0 = as many as the processor has. */
		uint32_t threads;
		/** @brief For the future, has to be 0. */
		uint8_t reserved[24];
	} qoc_extract_options_t;

	/** @brief What unpacking to the disk did. */
	typedef struct qoc_extract_stats_t {
		/** @brief Number of unpacked files. */
		uint64_t files;
		/** @brief Number of files left as they were, because they already existed (QOC_EXISTING_SKIP). */
		uint64_t skipped;
	} qoc_extract_stats_t;

	/**
	 * @brief Unpacks to the disk.
	 * @param archive The archive.
	 * @param target For a packed folder: the folder to unpack to. For one file: the name of the new file.
	 * @param options What to unpack, and what to do with files that already exist, NULL = the default ones.
	 * @param out_stats Numbers of files, may be NULL.
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_archive_extract(const qoc_archive_t* archive, const char* target,
	  const qoc_extract_options_t* options, qoc_extract_stats_t* out_stats);

	/**
	 * @brief Unpacks a file or folder packed by qoc_pack(): qoc_archive_open() and qoc_archive_extract() together.
	 * @param input The packed file.
	 * @param output For a packed folder: the folder to unpack to. For one file: the name of the new file.
	 * @param password The password, NULL if there is none.
	 * @param options What to unpack, and what to do with files that already exist, NULL = the default ones.
	 * @param out_stats Numbers of files, may be NULL.
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_unpack(const char* input, const char* output, const char* password,
	  const qoc_extract_options_t* options, qoc_extract_stats_t* out_stats);
#pragma endregion

#pragma region READER
	/**
	 * @brief Reads one file of an archive from its beginning to its end, piece by piece.
	 * @details A piece costs only as much as copying it, while qoc_archive_read() unpacks each time everything that this piece
	 * depends on. The reader keeps in memory the part of the data it is in: usually 16 MB, and up to the size of a block in the
	 * other modes than fast. One reader is for one thread at a time, but many readers of one archive may work at once.
	 */
	typedef struct qoc_reader_t qoc_reader_t;

	/**
	 * @brief Opens a file for reading piece by piece, for example one larger than memory or music to play.
	 * @param archive The archive. It may be closed before the reader, but data given to qoc_archive_open_memory() has to stay.
	 * @param index Number of the entry.
	 * @param threads How many threads to use, 0 = as many as the processor has.
	 * @param out_reader The reader. Close it with qoc_reader_close().
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_reader_open(const qoc_archive_t* archive, size_t index, uint32_t threads,
	  qoc_reader_t** out_reader);
	/**
	 * @brief Reads the next bytes.
	 * @param reader The reader.
	 * @param out_data Where to put the bytes. It is filled whole, unless the file ends earlier. After an error it may hold anything.
	 * @param size How many bytes to read.
	 * @param out_size The number of bytes read, 0 at the end of the file.
	 */
	QOC_NODISCARD QOC_API qoc_result_t qoc_reader_read(qoc_reader_t* reader, void* out_data, size_t size, size_t* out_size);
	/** @brief Moves to another place, at most qoc_reader_size(). Going far away unpacks another part of the data. */
	QOC_NODISCARD QOC_API qoc_result_t qoc_reader_seek(qoc_reader_t* reader, uint64_t position);
	/** @brief The place of the next byte to read. 0 for NULL. */
	QOC_NODISCARD QOC_API uint64_t qoc_reader_position(const qoc_reader_t* reader);
	/** @brief Size of the whole file. 0 for NULL. */
	QOC_NODISCARD QOC_API uint64_t qoc_reader_size(const qoc_reader_t* reader);
	/** @brief Closes a reader. NULL is fine. */
	QOC_API void qoc_reader_close(qoc_reader_t* reader);
#pragma endregion

#ifdef __cplusplus
}
#endif

/** @} */

#endif /* _QOC_C_H_ */
