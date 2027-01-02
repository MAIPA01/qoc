/* The library for C, used from a program in pure C. It is built in every standard of C the library supports, so it also checks
 * that the headers do not need C++. */
#include <qoc/qoc.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition)                                                                                                  \
		do {                                                                                                              \
				if (!(condition)) {                                                                                       \
					printf("%s:%d: %s (last error: %s)\n", __FILE__, __LINE__, #condition, qoc_get_last_error_message()); \
					++failures;                                                                                           \
				}                                                                                                         \
	} while (0)

/* The function has to fail with this result. */
#define CHECK_ERROR(expression, expected) CHECK((expression) == (expected))

static unsigned char DATA[300000];

/* Reads a whole file. Release the result with free. */
static unsigned char* load(const char* const name, size_t* const out_size) {
	unsigned char* content = NULL;
	long size			   = 0;
	FILE* const file	   = fopen(name, "rb");
		if (file == NULL) {
			printf("cannot open %s\n", name);
			exit(1);
		}
	fseek(file, 0, SEEK_END);
	size = ftell(file);
		if (size < 0) { exit(1); }
	fseek(file, 0, SEEK_SET);
	content = (unsigned char*)malloc((size_t)size + 1);
		if (content == NULL || fread(content, 1, (size_t)size, file) != (size_t)size) { exit(1); }
	fclose(file);
	*out_size = (size_t)size;
	return content;
}

static void test_version_and_names(void) {
	int i = 0;
	CHECK(strcmp(QOC_VERSION_STRING, QOC_PROJECT_VERSION) == 0);
	CHECK(qoc_get_version() == QOC_VERSION_INT);
		/* every value has a name and a message, and no other value has them */
		for (i = QOC_RESULT_MIN_NUM - 3; i <= QOC_RESULT_MAX_NUM + 3; ++i) {
			const int defined = i >= QOC_RESULT_MIN_NUM && i <= QOC_RESULT_MAX_NUM;
			CHECK((strcmp(qoc_result_to_string((qoc_result_t)i), "UNKNOWN") != 0) == defined);
			CHECK(qoc_get_result_message((qoc_result_t)i)[0] != '\0');
		}
		for (i = QOC_MODE_MIN_NUM - 3; i <= QOC_MODE_MAX_NUM + 3; ++i) {
			CHECK((strcmp(qoc_mode_to_string((qoc_mode_t)i), "UNKNOWN") != 0) ==
				  (i >= QOC_MODE_MIN_NUM && i <= QOC_MODE_MAX_NUM));
		}
		for (i = QOC_EXISTING_MIN_NUM - 3; i <= QOC_EXISTING_MAX_NUM + 3; ++i) {
			CHECK((strcmp(qoc_existing_to_string((qoc_existing_t)i), "UNKNOWN") != 0) ==
				  (i >= QOC_EXISTING_MIN_NUM && i <= QOC_EXISTING_MAX_NUM));
		}
		for (i = QOC_FILTER_MIN_NUM - 3; i <= QOC_FILTER_MAX_NUM + 3; ++i) {
			CHECK((strcmp(qoc_filter_to_string((qoc_filter_t)i), "UNKNOWN") != 0) ==
				  (i >= QOC_FILTER_MIN_NUM && i <= QOC_FILTER_MAX_NUM));
		}
}

/* The layout of structures must be the same in every standard and in C++, tests/c/abi_tests.py checks it too. */
static void test_layout(void) {
	CHECK(sizeof(qoc_pack_stats_t) == 32);
	CHECK(sizeof(qoc_extract_stats_t) == 16);
		if (sizeof(void*) == 8) {
			CHECK(sizeof(qoc_options_t) == 96);
			CHECK(offsetof(qoc_options_t, package_size) == 32);
			CHECK(offsetof(qoc_options_t, reserved) == 66);
			CHECK(sizeof(qoc_extract_options_t) == 64);
			CHECK(offsetof(qoc_extract_options_t, reserved) == 40);
		}
}

/* A file in pieces gives the same bytes, also from a place in the middle. */
static void test_reader(const qoc_archive_t* const archive) {
	static unsigned char PIECE[70001];
	qoc_reader_t* reader = NULL;
	size_t all			 = 0;
	size_t count		 = 0;
	CHECK(qoc_reader_open(archive, 0, 1, &reader) == QOC_SUCCESS && qoc_reader_size(reader) == sizeof(DATA));
		while (qoc_reader_read(reader, PIECE, sizeof(PIECE), &count) == QOC_SUCCESS && count > 0) {
			CHECK(memcmp(PIECE, DATA + all, count) == 0);
			all += count;
			CHECK(qoc_reader_position(reader) == all);
		}
	CHECK(all == sizeof(DATA) && count == 0);
	CHECK(qoc_reader_seek(reader, 12345) == QOC_SUCCESS);
	CHECK(qoc_reader_read(reader, PIECE, 10, &count) == QOC_SUCCESS && count == 10 && memcmp(PIECE, DATA + 12345, 10) == 0);
	CHECK_ERROR(qoc_reader_seek(reader, sizeof(DATA) + 1), QOC_ERROR_OUT_OF_RANGE);
	CHECK_ERROR(qoc_reader_read(reader, NULL, 1, &count), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_reader_read(reader, PIECE, 1, NULL), QOC_ERROR_INVALID_ARGUMENT);
	qoc_reader_close(reader);
	CHECK_ERROR(qoc_reader_open(archive, 1, 1, &reader), QOC_ERROR_OUT_OF_RANGE);
	CHECK_ERROR(qoc_reader_open(archive, 0, 1, NULL), QOC_ERROR_INVALID_ARGUMENT);
}

/* Counts the calls and stops at the one with number `stop`. */
typedef struct progress_t {
	int calls;
	int stop;
	uint64_t done;
	uint64_t total;
} progress_t;

static qoc_bool_t follow(void* const user_data, const uint64_t done, const uint64_t total) {
	progress_t* const progress = (progress_t*)user_data;
	CHECK(done >= progress->done && done <= total);
	progress->done	= done;
	progress->total = total;
	++progress->calls;
	return progress->calls == progress->stop ? QOC_FALSE : QOC_TRUE;
}

static void test_memory(void) {
	static const char* const WANTED_FILES[] = { "a" };
	qoc_extract_options_t extract			= { 0 };
	qoc_options_t options					= { 0 };
	int mode								= 0;
	void* packed							= NULL;
	void* back								= NULL;
	size_t packed_size						= 0;
	size_t size								= 0;

	extract.paths							= WANTED_FILES;
	extract.path_count						= 1;
	options.threads							= 2;
		for (mode = QOC_MODE_MIN_NUM; mode <= QOC_MODE_MAX_NUM; ++mode) {
			qoc_archive_t* archive = NULL;
			qoc_entry_t entry;
			qoc_bool_t locked = 9;
			options.mode	  = (qoc_mode_t)mode;
			CHECK(qoc_pack_memory(DATA, sizeof(DATA), &options, &packed, &packed_size) == QOC_SUCCESS &&
				  packed_size < sizeof(DATA));
			CHECK(qoc_unpack_memory(packed, packed_size, NULL, 0, &back, &size) == QOC_SUCCESS);
			CHECK(size == sizeof(DATA) && memcmp(back, DATA, size) == 0);
			qoc_free(back);

			CHECK(qoc_archive_open_memory(packed, packed_size, NULL, 0, &archive) == QOC_SUCCESS && archive != NULL);
			CHECK(qoc_archive_count(archive) == 1 && !qoc_archive_is_folder(archive) &&
				  qoc_archive_size(archive) == sizeof(DATA));
			CHECK(qoc_archive_get(archive, 0, &entry) == QOC_SUCCESS && entry.size == sizeof(DATA) && entry.path[0] == '\0');
			CHECK(qoc_archive_packed_size(archive) == packed_size);
			CHECK(qoc_is_locked_memory(packed, packed_size, &locked) == QOC_SUCCESS && locked == QOC_FALSE);
			CHECK_ERROR(qoc_archive_extract(archive, "nowhere", &extract, NULL), QOC_ERROR_INVALID_ARGUMENT);
			test_reader(archive);
			qoc_archive_close(archive);

			/* results stay unchanged when a function fails */
			back = &size;
			CHECK_ERROR(qoc_unpack_memory(packed, packed_size - 1, NULL, 0, &back, &size), QOC_ERROR_CUT_OFF);
			CHECK(back == &size && size == sizeof(DATA) && qoc_get_last_error_message()[0] != '\0');
			((unsigned char*)packed)[packed_size / 2] ^= 1u;
			CHECK_ERROR(qoc_unpack_memory(packed, packed_size, NULL, 0, &back, &size), QOC_ERROR_DAMAGED);
			qoc_free(packed);
		}
	qoc_release_thread_memory();

	CHECK(qoc_pack_memory(NULL, 0, NULL, &packed, &packed_size) == QOC_SUCCESS);
	CHECK(qoc_unpack_memory(packed, packed_size, NULL, 1, &back, &size) == QOC_SUCCESS && size == 0);
	qoc_free(packed);
	qoc_free(back);
	qoc_free(NULL);
}

static qoc_result_t pack_with(const qoc_options_t* const options) {
	void* packed			  = NULL;
	size_t size				  = 0;
	const qoc_result_t result = qoc_pack_memory(DATA, 1000, options, &packed, &size);
	qoc_free(packed);
	return result;
}

static void test_options(void) {
	static const qoc_options_t DEFAULTS = { 0 };
	qoc_options_t options				= DEFAULTS;
	int filter							= 0;
		for (filter = QOC_FILTER_MIN_NUM; filter <= QOC_FILTER_MAX_NUM; ++filter) {
			options.filter = (qoc_filter_t)filter;
			CHECK(pack_with(&options) == QOC_SUCCESS);
		}
	options.filter = (qoc_filter_t)(QOC_FILTER_MAX_NUM + 1);
	CHECK_ERROR(pack_with(&options), QOC_ERROR_INVALID_ARGUMENT);
	options		 = DEFAULTS;
	options.mode = (qoc_mode_t)7;
	CHECK_ERROR(pack_with(&options), QOC_ERROR_INVALID_ARGUMENT);
	options		  = DEFAULTS;
	options.chunk = 3;
	CHECK_ERROR(pack_with(&options), QOC_ERROR_INVALID_ARGUMENT);
	options.chunk = (uint64_t)1 << 40u;
	CHECK_ERROR(pack_with(&options), QOC_ERROR_INVALID_ARGUMENT);
	options		  = DEFAULTS;
	options.block = (uint64_t)1 << 40u;
	CHECK_ERROR(pack_with(&options), QOC_ERROR_INVALID_ARGUMENT);
	options			 = DEFAULTS;
	options.password = "";
	CHECK_ERROR(pack_with(&options), QOC_ERROR_INVALID_ARGUMENT);
	options				= DEFAULTS;
	options.reserved[5] = 1;
	CHECK_ERROR(pack_with(&options), QOC_ERROR_INVALID_ARGUMENT);
	options			   = DEFAULTS;
	options.block	   = 1u << 20u;
	options.chunk	   = 4096;
	options.unit	   = 4;
	options.force_unit = QOC_TRUE;
	CHECK(pack_with(&options) == QOC_SUCCESS);
}

/* NULL where it is not allowed is an error and never a crash. */
static void test_null(void) {
	void* packed = NULL;
	size_t size	 = 0;
	qoc_bool_t locked;
	qoc_entry_t entry;
	qoc_archive_t* archive		  = NULL;
	const char* no_path			  = NULL;
	qoc_reader_t* reader		  = NULL;
	qoc_extract_options_t extract = { 0 };

	CHECK_ERROR(qoc_pack(NULL, "a", NULL, NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_pack("a", NULL, NULL, NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_pack_memory(NULL, 1, NULL, &packed, &size), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_pack_memory(DATA, 1, NULL, NULL, &size), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_pack_memory(DATA, 1, NULL, &packed, NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_unpack_memory(NULL, 1, NULL, 0, &packed, &size), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_unpack_memory(DATA, 1, NULL, 0, NULL, &size), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_unpack_memory(DATA, 1, NULL, 0, &packed, NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_is_locked(NULL, &locked), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_is_locked("a", NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_is_locked_memory(NULL, 1, &locked), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_is_locked_memory(DATA, 1, NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_archive_open(NULL, NULL, 0, &archive), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_archive_open("a", NULL, 0, NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_archive_open_memory(NULL, 1, NULL, 0, &archive), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_archive_open_memory(DATA, 1, NULL, 0, NULL), QOC_ERROR_INVALID_ARGUMENT);
	qoc_archive_close(NULL);
	CHECK(!qoc_archive_is_folder(NULL) && qoc_archive_size(NULL) == 0 && qoc_archive_packed_size(NULL) == 0 &&
		  qoc_archive_count(NULL) == 0);
	CHECK_ERROR(qoc_archive_get(NULL, 0, &entry), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_archive_find(NULL, "a", &size), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_archive_read(NULL, 0, 0, DATA, 1, 0), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_archive_extract(NULL, "a", NULL, NULL), QOC_ERROR_INVALID_ARGUMENT);

	CHECK(qoc_pack_memory(DATA, 1000, NULL, &packed, &size) == QOC_SUCCESS);
	CHECK(qoc_archive_open_memory(packed, size, NULL, 0, &archive) == QOC_SUCCESS);
	CHECK_ERROR(qoc_archive_get(archive, 0, NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_archive_get(archive, 1, &entry), QOC_ERROR_OUT_OF_RANGE);
	CHECK_ERROR(qoc_archive_find(archive, NULL, &size), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_archive_find(archive, "a", NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_archive_read(archive, 0, 0, NULL, 1, 0), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_archive_read(archive, 1, 0, DATA, 1, 0), QOC_ERROR_OUT_OF_RANGE);
	CHECK_ERROR(qoc_archive_extract(archive, NULL, NULL, NULL), QOC_ERROR_INVALID_ARGUMENT);
	extract.path_count = 1;
	CHECK_ERROR(qoc_archive_extract(archive, "a", &extract, NULL), QOC_ERROR_INVALID_ARGUMENT);
	extract.paths = &no_path;
	CHECK_ERROR(qoc_archive_extract(archive, "a", &extract, NULL), QOC_ERROR_INVALID_ARGUMENT);
	extract.path_count = 0;
	extract.existing   = (qoc_existing_t)3;
	CHECK_ERROR(qoc_archive_extract(archive, "a", &extract, NULL), QOC_ERROR_INVALID_ARGUMENT);
	extract.existing	 = QOC_EXISTING_FAIL;
	extract.reserved[23] = 1;
	CHECK_ERROR(qoc_archive_extract(archive, "a", &extract, NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_unpack(NULL, "a", NULL, NULL, NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_unpack("a", NULL, NULL, NULL, NULL), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_reader_open(NULL, 0, 0, &reader), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_reader_read(NULL, DATA, 1, &size), QOC_ERROR_INVALID_ARGUMENT);
	CHECK_ERROR(qoc_reader_seek(NULL, 0), QOC_ERROR_INVALID_ARGUMENT);
	CHECK(qoc_reader_position(NULL) == 0 && qoc_reader_size(NULL) == 0);
	qoc_reader_close(NULL);
	qoc_archive_close(archive);
	qoc_free(packed);
}

static const char* const WANTED[] = { "data/format-1.qoc" };

/* Compares the file format-1.qoc in the packed folder with the original. */
static void check_folder(const qoc_archive_t* const archive) {
	size_t size				 = 0;
	size_t index			 = 0;
	size_t i				 = 0;
	unsigned char* original	 = load(QOC_TESTS_DIR "/data/format-1.qoc", &size);
	unsigned char* const out = (unsigned char*)malloc(size);
	qoc_entry_t entry;

	CHECK(qoc_archive_find(archive, WANTED[0], &index) == QOC_SUCCESS);
	CHECK(qoc_archive_get(archive, index, &entry) == QOC_SUCCESS && strcmp(entry.path, WANTED[0]) == 0);
	CHECK(entry.size == size && !entry.is_folder && entry.time > 0);
	CHECK_ERROR(qoc_archive_find(archive, "data/missing", &index), QOC_ERROR_NOT_FOUND);
	CHECK(qoc_archive_read(archive, index, 0, out, size, 0) == QOC_SUCCESS && memcmp(out, original, size) == 0);
		for (i = 0; i + 10 <= size; i += 9973) {
			CHECK(qoc_archive_read(archive, index, i, out, 10, 1) == QOC_SUCCESS && memcmp(out, original + i, 10) == 0);
		}
	CHECK_ERROR(qoc_archive_read(archive, index, size - 5, out, 6, 1), QOC_ERROR_OUT_OF_RANGE);
	CHECK(qoc_archive_find(archive, "data/", &index) == QOC_SUCCESS && qoc_archive_get(archive, index, &entry) == QOC_SUCCESS &&
		  entry.is_folder);
	free(original);
	free(out);
}

/* A folder on the disk: with a password it is also cut into packages. */
static void test_folder(const char* const password) {
	const char* const packed_name = password != NULL ? "c-api-tests-locked.qoc" : "c-api-tests.qoc";
	const char* const target	  = password != NULL ? "c-api-tests-out-locked" : "c-api-tests-out";
	qoc_options_t options		  = { 0 };
	qoc_pack_stats_t stats;
	qoc_archive_t* archive		  = NULL;
	qoc_bool_t locked			  = QOC_FALSE;
	qoc_extract_options_t extract = { 0 };
	qoc_extract_stats_t extracted;
	progress_t progress = { 0, 0, 0, 0 };
	size_t size			= 0;
	size_t part			= 0;
	char name[200];

	options.mode		 = QOC_MODE_HIGH;
	options.single		 = QOC_TRUE;
	options.password	 = password;
	options.package_size = password != NULL ? 4000 : 0;
	options.progress	 = follow;
	options.user_data	 = &progress;
	extract.paths		 = WANTED;
	extract.path_count	 = 1;
	sprintf(name, "%s/%s", target, WANTED[0]);
	remove(name); /* left by an earlier run that failed */

	CHECK(qoc_pack(QOC_TESTS_DIR "/data", packed_name, &options, &stats) == QOC_SUCCESS);
	CHECK(progress.calls > 0 && progress.done == progress.total && progress.total == stats.size);
	progress.calls = 0;
	progress.done  = 0;
	progress.stop  = 1;
	CHECK_ERROR(qoc_pack(QOC_TESTS_DIR "/data", packed_name, &options, NULL), QOC_ERROR_CANCELLED);
	CHECK((stats.packages > 1) == (password != NULL) && stats.skipped == 0);
	CHECK(qoc_is_locked(packed_name, &locked) == QOC_SUCCESS && locked == (password != NULL));
		if (password != NULL) {
			CHECK_ERROR(qoc_archive_open(packed_name, NULL, 0, &archive), QOC_ERROR_NEEDS_PASSWORD);
			CHECK_ERROR(qoc_archive_open(packed_name, "wrong", 0, &archive), QOC_ERROR_WRONG_PASSWORD);
		}
	CHECK(qoc_archive_open(packed_name, password, 2, &archive) == QOC_SUCCESS && qoc_archive_is_folder(archive));
	check_folder(archive);
	CHECK(qoc_archive_extract(archive, target, &extract, &extracted) == QOC_SUCCESS);
	CHECK(extracted.files == 1 && extracted.skipped == 0);
	CHECK_ERROR(qoc_archive_extract(archive, target, NULL, NULL), QOC_ERROR_ALREADY_EXISTS);
	CHECK(strstr(qoc_get_last_error_message(), WANTED[0]) != NULL);
	extract.existing = QOC_EXISTING_SKIP;
	CHECK(qoc_archive_extract(archive, target, &extract, &extracted) == QOC_SUCCESS);
	CHECK(extracted.files == 0 && extracted.skipped == 1);
	qoc_archive_close(archive);
	extract.existing  = QOC_EXISTING_OVERWRITE;
	extract.progress  = follow;
	extract.user_data = &progress;
	progress.calls	  = 0;
	progress.done	  = 0;
	CHECK_ERROR(qoc_unpack(packed_name, target, password, &extract, NULL), QOC_ERROR_CANCELLED);
	progress.stop = 0;
	CHECK(qoc_unpack(packed_name, target, password, &extract, &extracted) == QOC_SUCCESS && extracted.files == 1);
	free(load(name, &size));
	remove(name);

		if (password == NULL) {
			unsigned char* const packed = load(packed_name, &size);
			CHECK(qoc_archive_open_memory(packed, size, NULL, 0, &archive) == QOC_SUCCESS);
			check_folder(archive);
			qoc_archive_close(archive);
			free(packed);
		}
	remove(packed_name);
		for (part = 1; part < stats.packages; ++part) {
			sprintf(name, "c-api-tests-locked.%03d.qoc", (int)part);
			remove(name);
		}
}

static void test_missing_files(void) {
	qoc_archive_t* archive = NULL;
	qoc_bool_t locked;
	char long_name[3000];
	CHECK_ERROR(qoc_archive_open("missing.qoc", NULL, 0, &archive), QOC_ERROR_CANNOT_OPEN);
	CHECK(strstr(qoc_get_last_error_message(), "missing.qoc") != NULL);
	CHECK_ERROR(qoc_is_locked("missing.qoc", &locked), QOC_ERROR_CANNOT_OPEN);
	CHECK_ERROR(qoc_is_locked_memory(DATA, sizeof(DATA), &locked), QOC_ERROR_NOT_QOC);
	CHECK_ERROR(qoc_pack("missing", "a.qoc", NULL, NULL), QOC_ERROR_CANNOT_OPEN);
	CHECK_ERROR(qoc_archive_open_memory("abc", 3, NULL, 0, &archive), QOC_ERROR_NOT_QOC);
	/* a message longer than the place for it is cut, but never in the middle of a letter */
	memset(long_name, 'a', sizeof(long_name));
	memcpy(long_name + 1003, "\xC5\xBC\xC5\xBC\xC5\xBC\xC5\xBC\xC5\xBC\xC5\xBC\xC5\xBC\xC5\xBC\xC5\xBC\xC5\xBC\xC5\xBC\xC5\xBC",
	  24);
	long_name[sizeof(long_name) - 1] = '\0';
	CHECK(qoc_archive_open(long_name, NULL, 0, &archive) != QOC_SUCCESS);
	CHECK(strlen(qoc_get_last_error_message()) <= 1023);
}

int main(void) {
	size_t i = 0;
		for (i = 0; i < sizeof(DATA); ++i) { DATA[i] = (unsigned char)(i * i / 1000 % 251); }
	test_version_and_names();
	test_layout();
	test_memory();
	test_options();
	test_null();
	test_folder(NULL);
#ifdef QOC_ENABLE_ENCRYPTION
	test_folder("a password");
#endif
	test_missing_files();
	printf("%d failures\n", failures);
	return failures == 0 ? 0 : 1;
}
