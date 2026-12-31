#include <qoc/qoc.h>

int main(void) {
	void* packed = NULL;
	void* data	 = NULL;
	size_t size	 = 0;
		if (qoc_get_version() != QOC_VERSION_INT) { return 1; }
		if (qoc_pack_memory("hello", 5, NULL, &packed, &size) != QOC_SUCCESS) { return 2; }
		if (qoc_unpack_memory(packed, size, NULL, 0, &data, &size) != QOC_SUCCESS || size != 5) { return 3; }
	qoc_free(packed);
	qoc_free(data);
	return 0;
}
