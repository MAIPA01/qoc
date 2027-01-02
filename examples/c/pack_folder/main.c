/* Packs the folder of this example, reads one file of it to memory and lists the rest. */
/* Output: */
/* pack_folder/ */
/* pack_folder/main.c */
/* main.c starts with "Packs" */
#include <qoc/qoc.h>

#include <stdio.h>

static int fail(void) {
	printf("error: %s\n", qoc_get_last_error_message());
	return 1;
}

int main(void) {
	static const char* const PACKED_NAME = "qoc-c-example.qoc";
	qoc_options_t options				 = { 0 };
	options.single						 = QOC_TRUE; /* every file on its own, so that one can be read in a moment */
		if (qoc_pack(QOC_EXAMPLE_DIR, PACKED_NAME, &options, NULL) != QOC_SUCCESS) { return fail(); }

	qoc_archive_t* archive = NULL;
		if (qoc_archive_open(PACKED_NAME, NULL, 0, &archive) != QOC_SUCCESS) { return fail(); }

	size_t i = 0;
		for (i = 0; i < qoc_archive_count(archive); ++i) {
			qoc_entry_t entry;
				if (qoc_archive_get(archive, i, &entry) == QOC_SUCCESS) { puts(entry.path); }
		}

	char word[6] = "";
	size_t index = 0;
		if (qoc_archive_find(archive, "pack_folder/main.c", &index) != QOC_SUCCESS ||
			qoc_archive_read(archive, index, 3, word, 5, 1) != QOC_SUCCESS) {
			qoc_archive_close(archive);
			return fail();
		}
	printf("main.c starts with \"%s\"\n", word);
	qoc_archive_close(archive);
	remove(PACKED_NAME);
	return 0;
}
