/* Packs and unpacks data in memory. */
/* Output: */
/* packed: smaller */
/* unpacked: the same */
/* a damaged file: QOC_ERROR_DAMAGED */
#include <qoc/qoc.h>

#include <stdio.h>
#include <string.h>

int main(void) {
	static unsigned char DATA[100000];
	size_t i = 0;
		for (i = 0; i < sizeof(DATA); ++i) { DATA[i] = (unsigned char)(i / 100); }

	void* packed		  = NULL;
	size_t packed_size	  = 0;
	qoc_options_t options = { 0 }; /* zero always means the default */
	options.mode		  = QOC_MODE_HIGH;
		if (qoc_pack_memory(DATA, sizeof(DATA), &options, &packed, &packed_size) != QOC_SUCCESS) {
			puts(qoc_get_last_error_message());
			return 1;
		}
	printf("packed: %s\n", packed_size < sizeof(DATA) ? "smaller" : "larger");

	void* back	= NULL;
	size_t size = 0;
		if (qoc_unpack_memory(packed, packed_size, NULL, 0, &back, &size) != QOC_SUCCESS) {
			puts(qoc_get_last_error_message());
			qoc_free(packed);
			return 1;
		}
	printf("unpacked: %s\n", size == sizeof(DATA) && memcmp(back, DATA, size) == 0 ? "the same" : "changed!");
	qoc_free(back);

	((unsigned char*)packed)[packed_size - 1] ^= 1u;
	printf("a damaged file: %s\n", qoc_result_to_string(qoc_unpack_memory(packed, packed_size, NULL, 0, &back, &size)));
	qoc_free(packed);
	return 0;
}
