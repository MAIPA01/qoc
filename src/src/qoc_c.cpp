// The functions for C from qoc/qoc.h. Each calls the C++ code and turns exceptions into a returned error,
// because an exception must not reach a program written in C.

#include <qoc/qoc_files.hpp>
#include <qoc/qoc.h>

#include <cstdio>
#include <cstdlib>

namespace {

// A fixed place for the message, so that reporting an error needs no memory and cannot fail.
thread_local char lastError[1024] = "";

// Calls job(). If it throws, remembers the message and returns `failed`.
template <typename T>
T guarded(T failed, auto&& job) noexcept {
    const auto remember = [](const char* message) { std::snprintf(lastError, sizeof lastError, "%s", message); };
    try {
        return job();
    } catch (const std::bad_alloc&) {
        remember("not enough memory");
    } catch (const std::exception& error) {
        remember(error.what());
    } catch (...) {
        remember("unknown error");
    }
    return failed;
}

qoc::View viewOf(const void* data, size_t size) { return {static_cast<const qoc::Byte*>(data), size}; }

// The result for C lies in memory from malloc.
void* copyOut(const qoc::Bytes& data, size_t* size) {
    void* result = std::malloc(std::max<size_t>(data.size(), 1));
    if (!result) throw std::bad_alloc();
    std::ranges::copy(data, static_cast<qoc::Byte*>(result));
    if (size) *size = data.size();
    return result;
}

std::string_view textOf(const char* text) { return text ? std::string_view(text) : std::string_view(); }

qoc::PackOptions optionsOf(const qoc_options* given) {
    qoc::PackOptions options;
    if (!given) return options;
    if (given->mode < QOC_FAST || given->mode > QOC_ULTRA) qoc::fail("there is no such mode");
    for (const int value : given->reserved) if (value != 0) qoc::fail("the reserved options have to be 0");
    qoc::Settings& s = options.settings;
    s.level = static_cast<qoc::Level>(given->mode);
    s.threads = given->threads;
    if (given->block != 0) s.block = given->block;
    s.chunk = given->chunk;
    if (given->unit != 0) s.unit = given->unit;
    s.forceUnit = given->force_unit != 0;
    switch (given->filter) {
    case QOC_FILTER_AUTO: break;
    case QOC_FILTER_NONE: s.filter = qoc::Filter::None; break;
    case QOC_FILTER_X86: s.filter = qoc::Filter::X86; break;
    case QOC_FILTER_ARM: s.filter = qoc::Filter::Arm64; break;
    case QOC_FILTER_DELTA: s.filter = qoc::Filter::Delta; break;
    default: qoc::fail("there is no such filter");
    }
    options.single = given->single != 0;
    options.partSize = given->package_size;
    options.password = textOf(given->password);
    return options;
}

}  // namespace

struct qoc_archive : qoc::Archive {
    using qoc::Archive::Archive;
    const qoc::Entry& at(size_t index) const {
        if (index >= entries().size()) qoc::fail("there is no entry with this number");
        return entries()[index];
    }
};

extern "C" {

const char* qoc_error(void) { return lastError; }

int qoc_pack(const char* input, const char* output, const qoc_options* options, qoc_result* result) {
    return guarded(0, [&] {
        const qoc::PackResult done = qoc::pack(qoc::toPath(input), qoc::toPath(output), optionsOf(options));
        if (result) *result = {done.size, done.packedSize, done.packages, done.skipped};
        return 1;
    });
}

void* qoc_encode(const void* data, size_t size, const qoc_options* options, size_t* result_size) {
    return guarded<void*>(nullptr, [&] { return copyOut(qoc::pack(viewOf(data, size), optionsOf(options)), result_size); });
}

void* qoc_decode(const void* packed, size_t size, const char* password, unsigned threads, size_t* result_size) {
    return guarded<void*>(nullptr, [&] {
        const qoc::Archive archive(viewOf(packed, size), textOf(password), threads);
        if (archive.isFolder()) qoc::fail("this is a packed folder, open it with qoc_open_memory");
        return copyOut(archive.read(archive.entries()[0], threads), result_size);
    });
}

void qoc_free(void* result) { std::free(result); }

int qoc_is_locked(const char* path) {
    return guarded(-1, [&] { return qoc::Archive::isLocked(qoc::toPath(path)) ? 1 : 0; });
}
int qoc_is_locked_memory(const void* packed, size_t size) { return qoc::Archive::isLocked(viewOf(packed, size)); }

qoc_archive* qoc_open(const char* path, const char* password) {
    return guarded<qoc_archive*>(nullptr, [&] { return new qoc_archive(qoc::toPath(path), textOf(password)); });
}
qoc_archive* qoc_open_memory(const void* packed, size_t size, const char* password) {
    return guarded<qoc_archive*>(nullptr, [&] { return new qoc_archive(viewOf(packed, size), textOf(password)); });
}
void qoc_close(qoc_archive* archive) { delete archive; }

int qoc_is_folder(const qoc_archive* archive) { return archive->isFolder(); }
uint64_t qoc_packed_size(const qoc_archive* archive) { return archive->packedSize(); }
size_t qoc_count(const qoc_archive* archive) { return archive->entries().size(); }

int qoc_get(const qoc_archive* archive, size_t index, qoc_entry* entry) {
    return guarded(0, [&] {
        const qoc::Entry& found = archive->at(index);
        *entry = {found.path.c_str(), found.size, found.time, found.isFolder(), found.program};
        return 1;
    });
}

size_t qoc_find(const qoc_archive* archive, const char* path) {
    const qoc::Entry* found = archive->find(path);
    return found ? static_cast<size_t>(found - archive->entries().data()) : QOC_NOT_FOUND;
}

int qoc_read(const qoc_archive* archive, size_t index, uint64_t offset, void* out, size_t size, unsigned threads) {
    return guarded(0, [&] {
        archive->read(archive->at(index), offset, {static_cast<qoc::Byte*>(out), size}, threads);
        return 1;
    });
}

int qoc_extract(const qoc_archive* archive, const char* target, const char* const* paths, size_t count, unsigned threads, size_t* files) {
    return guarded(0, [&] {
        const size_t done = archive->extract(qoc::toPath(target), std::vector<std::string>(paths, paths + count), threads);
        if (files) *files = done;
        return 1;
    });
}

}  // extern "C"
