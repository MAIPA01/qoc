// QOC: everything the qoc program can do, for use in your own program.
//
//   pack      packs a file or folder on the disk: modes, packages, password
//   Archive   opens a packed file on the disk or in memory: the list, single files, unpacking everything
//
// All functions throw std::runtime_error with a description if something goes wrong. For passwords link with
// qoc::crypt in CMake, otherwise only qoc::qoc is needed.

#pragma once
#include <map>
#include <optional>

#include <qoc/qoc_disk.hpp>
#ifdef QOC_ENCRYPTION
#include <qoc/qoc_crypt.hpp>
#endif

namespace qoc {

struct PackOptions {
    Settings settings;            // the mode, the number of threads and more, see qoc_encode.hpp; `archive` and `files` are set by pack
    bool single = false;          // for folders: every file on its own, so that one file can be unpacked in a moment
    std::uint64_t partSize = 0;   // cut the result into packages of at most this size: result.qoc, result.001.qoc...; 0 = one file
    std::string_view password{};  // empty = do not encrypt
};
constexpr std::uint64_t minPart = 1024;

struct PackResult {
    std::uint64_t size = 0, packedSize = 0;
    size_t packages = 0;
    size_t skipped = 0;  // links and special files, which we do not pack
};

inline void checkSettings(const Settings& s) {
    if (s.unit < 1 || s.unit > maxUnit) fail(std::format("the unit should be from 1 to {}", maxUnit));
    if (s.chunk != 0 && (s.chunk < minChunk || s.chunk > maxChunk)) fail(std::format("the chunk should be from {} to {} bytes", minChunk, maxChunk));
    if (s.block < minBlock || s.block > maxBlock) fail(std::format("the block should be from {} to {} bytes", minBlock, maxBlock));
}

// The file being read must not be the one being written.
inline void mustDiffer(const fs::path& input, const fs::path& output) {
    std::error_code ignored;
    if (fs::equivalent(input, output, ignored)) fail("the result would overwrite its own source: " + toText(output));
}

// Packs through `to`, encrypting if there is a password. Returns the size of the result.
//   get(place, size)  returns a View of this part of the data, valid until the next call
inline std::uint64_t packTo(Sink& to, std::uint64_t size, auto&& get, const Settings& settings, [[maybe_unused]] std::string_view password) {
    Sink* sink = &to;
#ifdef QOC_ENCRYPTION
    std::optional<EncryptedSink> locked;
    if (!password.empty()) sink = &locked.emplace(to, Secret(std::string(password)), settings.threads);
#else
    if (!password.empty()) fail("QOC was built without encryption (QOC_ENCRYPTION)");
#endif
    encode(size, get, settings, [&](View part) { sink->write(part); });
    sink->finish();
    return sink->written();
}

// Packs a file or a whole folder. Data larger than memory is fine. If it fails, no unfinished result is left behind.
inline PackResult pack(const fs::path& input, const fs::path& output, PackOptions options = {}) {
    Settings& s = options.settings;
    checkSettings(s);
    if (options.partSize != 0 && options.partSize < minPart) fail(std::format("a package should have at least {} bytes", minPart));

    PackResult result;
    FolderData folder;
    std::optional<DiskSource> file;
    s.archive = fs::is_directory(input);
    s.files.clear();
    if (s.archive) {
        // The result may lie in the folder being packed, but must not pack itself.
        const fs::path self = fs::weakly_canonical(output);
        folder = scanFolder(input, [&](const fs::path& name) {  // the names first, because the exact place takes the system long to find
            return mainName(name).filename() == self.filename() && mainName(fs::weakly_canonical(name)) == self;
        });
        result.skipped = folder.skipped;
        result.size = folder.size;
        if (options.single) s.files = folder.starts();
        else if (s.chunk == 0 && s.level == Level::Fast) s.chunk = 8u << 20;  // similar files in a folder lie far apart
    } else {
        if (options.single) fail("packing every file on its own only makes sense for a folder");
        mustDiffer(input, output);
        file.emplace(input);
        result.size = fs::file_size(input);
    }

    DiskSink disk(output, options.partSize);
    Bytes data;  // the current block
    const auto get = [&](std::uint64_t place, size_t size) {
        data.resize(size);
        if (file) file->read(place, data);
        else folder.read(place, data, s.threads);
        return View(data);
    };
    result.packedSize = packTo(disk, result.size, get, s, options.password);
    result.packages = disk.parts();
    return result;
}

// The same for data in memory. `single` and `partSize` do not matter here.
inline Bytes pack(View data, const PackOptions& options = {}) {
    checkSettings(options.settings);
    Settings s = options.settings;
    s.archive = false;
    s.files.clear();
    MemorySink sink;
    packTo(sink, data.size(), [&](std::uint64_t place, size_t size) { return data.subspan(static_cast<size_t>(place), size); }, s, options.password);
    return std::move(sink.data);
}

// A packed file opened for reading. The contents stay on the disk until they are needed.
// Opened from the disk it may be used by one thread at a time, opened from memory by many at once.
class Archive {
public:
    explicit Archive(const fs::path& name, std::string_view password = {}, unsigned threads = 0) : place_(findMain(name)), packed_(std::make_unique<DiskSource>(place_)) { start(password, threads); }
    // The data is not copied, so it has to stay where it is.
    explicit Archive(View packed, std::string_view password = {}, unsigned threads = 0) : packed_(std::make_unique<MemorySource>(packed)) { start(password, threads); }
    Archive(const Archive&) = delete;
    Archive& operator=(const Archive&) = delete;

    // Is a password needed to open it?
    static bool isLocked(const fs::path& name) {
        DiskSource source(findMain(name));
        return isLocked(source);
    }
    static bool isLocked(View packed) { return isEncrypted(packed); }

    bool isFolder() const { return file_->file().archive; }
    std::uint64_t size() const { return file_->file().size; }  // after unpacking, for a folder together with the list
    std::uint64_t packedSize() const { return file_->packedSize(); }  // without the seals of encryption

    // Files and folders. A packed file that is not a folder is one entry with an empty path.
    const std::vector<Entry>& entries() const { return entries_; }
    const Entry* find(std::string_view path) const {
        const auto found = places_.find(path);
        return found == places_.end() ? nullptr : &entries_[found->second];
    }

    // Unpacks a whole file, or only out.size() bytes of it from `offset` on.
    Bytes read(const Entry& entry, unsigned threads = 0) const { return file_->unpack(entry.start, entry.size, threads); }
    void read(const Entry& entry, std::uint64_t offset, std::span<Byte> out, unsigned threads = 0) const {
        if (offset > entry.size || out.size() > entry.size - offset) fail("the file is shorter than that: " + entry.path);
        std::ranges::copy(file_->unpack(entry.start + offset, out.size(), threads), out.begin());
    }

    // Unpacks to the disk and returns the number of files.
    //   a folder   to the folder `target`; `wanted` holds paths of files or subfolders, empty = everything; nothing is overwritten
    //   a file     to the file `target`
    size_t extract(const fs::path& target, const std::vector<std::string>& wanted = {}, unsigned threads = 0) const {
        if (isFolder()) return qoc::extract(*file_, target, wanted, threads);
        if (!wanted.empty()) fail("this archive holds one file and not a folder, so there are no paths to choose from");
        for (size_t part = 0; !place_.empty() && fs::exists(partName(place_, part)); ++part) mustDiffer(partName(place_, part), target);
        std::optional<DiskSink> sink;  // created only when the first window has been unpacked without errors
        const Window all[] = {{0, size()}};
        for (const Window& window : chooseWindows(file_->file(), all)) {
            const Bytes data = file_->unpack(window.begin, window.end - window.begin, threads);
            if (!sink) sink.emplace(target);
            sink->write(data);
        }
        if (!sink) sink.emplace(target);
        sink->finish();
        return 1;
    }

private:
    static bool isLocked(Source& source) {
        const Bytes start = source.read(0, headerSize);
        return std::equal(magic.begin(), magic.end(), start.begin()) && start[magic.size()] == Encrypted;
    }

    // Somebody may point at one of the later packages.
    static fs::path findMain(const fs::path& name) {
        const fs::path first = mainName(name);
        if (first == name || !fs::exists(name)) return name;
        std::array<Byte, magic.size()> start{};
        if (fs::file_size(name) >= start.size()) readFrom(name, fs::file_size(name), 0, start);
        if (std::equal(magic.begin(), magic.end(), start.begin())) return name;
        if (!fs::exists(first)) fail("this is one of the packages, but the main file is missing: " + toText(first));
        return first;
    }

    void start(std::string_view password, [[maybe_unused]] unsigned threads) {
        Source* source = packed_.get();
        if (isLocked(*source)) {
            if (password.empty()) fail("the archive needs a password");
#ifdef QOC_ENCRYPTION
            unlocked_ = std::make_unique<DecryptedSource>(*packed_, Secret(std::string(password)), threads);
            source = unlocked_.get();
#else
            fail("the archive is encrypted, but QOC was built without encryption (QOC_ENCRYPTION)");
#endif
        }
        file_.emplace(*source);
        if (isFolder()) entries_ = readList(*file_, threads);
        else entries_.push_back({"", size(), 0, false, 0});
        for (size_t i = 0; i < entries_.size(); ++i) places_.emplace(entries_[i].path, i);
    }

    fs::path place_;  // on the disk, empty for data in memory
    std::unique_ptr<Source> packed_, unlocked_;
    std::optional<DiskFile> file_;
    std::vector<Entry> entries_;
    std::map<std::string_view, size_t> places_;  // the number of the entry with this path
};

}  // namespace qoc
