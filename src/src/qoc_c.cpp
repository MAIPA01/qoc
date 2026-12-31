// The functions for C from qoc/qoc.h. Each calls the C++ code and turns exceptions into a returned error,
// because an exception must not reach a program written in C.

#include <qoc/qoc_disk.hpp>
#ifdef QOC_ENCRYPTION
#include <qoc/qoc_crypt.hpp>
#endif
#include <qoc/qoc.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>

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

class MemorySource : public qoc::Source {
public:
    explicit MemorySource(qoc::View data) : data_(data) {}
    void read(std::uint64_t place, std::span<qoc::Byte> out) override {
        if (place > data_.size() || out.size() > data_.size() - place) qoc::fail("the file is cut off");
        std::ranges::copy(data_.subspan(static_cast<size_t>(place), out.size()), out.begin());
    }
    bool endsAt(std::uint64_t place) override { return place == data_.size(); }

private:
    qoc::View data_;
};

}  // namespace

struct qoc_archive {
    std::unique_ptr<qoc::Source> packed, unlocked;
    std::optional<qoc::DiskFile> file;
    std::vector<qoc::Entry> entries;
    std::map<std::string_view, size_t> places;  // the index of every path

    qoc_archive(std::unique_ptr<qoc::Source> source, const char* password) : packed(std::move(source)) {
        qoc::Source* used = packed.get();
        const qoc::Bytes start = used->Source::read(0, qoc::headerSize);
        if (start[qoc::magic.size()] == qoc::Encrypted && std::equal(qoc::magic.begin(), qoc::magic.end(), start.begin())) {
            if (!password) qoc::fail("the archive needs a password");
#ifdef QOC_ENCRYPTION
            unlocked = std::make_unique<qoc::DecryptedSource>(*packed, qoc::Secret(password));
            used = unlocked.get();
#else
            qoc::fail("the archive is encrypted, but this library was built without encryption (QOC_ENCRYPTION)");
#endif
        }
        file.emplace(*used);
        if (file->file().archive) entries = qoc::readList(*file);
        else entries.push_back({"", file->file().size, 0, false, 0});
        for (size_t i = 0; i < entries.size(); ++i) places.emplace(entries[i].path, i);
    }
    const qoc::Entry& at(size_t index) const {
        if (index >= entries.size()) qoc::fail("there is no entry with this number");
        return entries[index];
    }
};

extern "C" {

const char* qoc_error(void) { return lastError; }

void* qoc_encode(const void* data, size_t size, int mode, unsigned threads, size_t* result_size) {
    return guarded<void*>(nullptr, [&] {
        if (mode < QOC_FAST || mode > QOC_ULTRA) qoc::fail("there is no such mode");
        qoc::Settings settings;
        settings.level = static_cast<qoc::Level>(mode);
        settings.threads = threads;
        return copyOut(qoc::encode(viewOf(data, size), settings), result_size);
    });
}

void* qoc_decode(const void* packed, size_t size, unsigned threads, size_t* result_size) {
    return guarded<void*>(nullptr, [&] {
        const qoc::File file = qoc::orFail(qoc::open(viewOf(packed, size)));
        if (file.archive) qoc::fail("this is a packed folder, open it with qoc_open_memory");
        return copyOut(qoc::orFail(qoc::decodeRange(file, 0, file.size, threads)), result_size);
    });
}

void qoc_free(void* result) { std::free(result); }

qoc_archive* qoc_open(const char* path, const char* password) {
    return guarded<qoc_archive*>(nullptr, [&] { return new qoc_archive(std::make_unique<qoc::DiskSource>(qoc::toPath(path)), password); });
}

qoc_archive* qoc_open_memory(const void* packed, size_t size, const char* password) {
    return guarded<qoc_archive*>(nullptr, [&] { return new qoc_archive(std::make_unique<MemorySource>(viewOf(packed, size)), password); });
}

void qoc_close(qoc_archive* archive) { delete archive; }

size_t qoc_count(const qoc_archive* archive) { return archive->entries.size(); }

int qoc_get(const qoc_archive* archive, size_t index, qoc_entry* entry) {
    return guarded(0, [&] {
        const qoc::Entry& found = archive->at(index);
        *entry = {found.path.c_str(), found.size, found.time, found.isFolder(), found.program};
        return 1;
    });
}

size_t qoc_find(const qoc_archive* archive, const char* path) {
    const auto found = archive->places.find(path);
    return found == archive->places.end() ? QOC_NOT_FOUND : found->second;
}

int qoc_read(const qoc_archive* archive, size_t index, uint64_t offset, void* out, size_t size, unsigned threads) {
    return guarded(0, [&] {
        const qoc::Entry& entry = archive->at(index);
        if (offset > entry.size || size > entry.size - offset) qoc::fail("the file is shorter than that");
        std::ranges::copy(archive->file->unpack(entry.start + offset, size, threads), static_cast<qoc::Byte*>(out));
        return 1;
    });
}

int qoc_extract(const qoc_archive* archive, const char* target, const char* path, unsigned threads) {
    return guarded(0, [&] {
        if (!archive->file->file().archive) qoc::fail("this archive holds one file and not a folder, use qoc_read");
        qoc::extract(*archive->file, qoc::toPath(target), path ? std::vector<std::string>{path} : std::vector<std::string>{}, threads);
        return 1;
    });
}

}  // extern "C"
