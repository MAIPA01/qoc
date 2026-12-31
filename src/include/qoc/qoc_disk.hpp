// QOC: packed files that stay on the disk, so that they can be larger than memory.
//
// Source gives any part of a packed file, and Sink takes it piece by piece from start to end. Both work with
// packages, that is with a file cut into pieces: archive.qoc, archive.001.qoc, archive.002.qoc, ...
// Joined in order they give the whole file. In qoc_crypt.hpp there are encrypted versions of both.

#pragma once
#include <qoc/qoc_archive.hpp>

namespace qoc {

class Source {
public:
    virtual ~Source() = default;
    // Fills `out` with the bytes from `place` on. Throws an exception if the file is shorter.
    virtual void read(std::uint64_t place, std::span<Byte> out) = 0;
    virtual bool endsAt(std::uint64_t place) = 0;  // does the file end exactly here?

    Bytes read(std::uint64_t place, size_t size) {
        Bytes data(size);
        read(place, data);
        return data;
    }
};

class Sink {
public:
    virtual ~Sink() = default;
    virtual void write(View data) = 0;
    virtual void finish() = 0;  // call after the last write
    virtual void change(std::uint64_t place, View data) = 0;  // changes bytes written before; they have to lie in the first package. Call after finish
    virtual std::uint64_t written() const = 0;
};

// Packed data in memory. It is not copied, so it has to stay where it is.
class MemorySource : public Source {
public:
    explicit MemorySource(View data) : data_(data) {}
    void read(std::uint64_t place, std::span<Byte> out) override {
        if (place > data_.size() || out.size() > data_.size() - place) fail("the file is cut off");
        std::ranges::copy(data_.subspan(static_cast<size_t>(place), out.size()), out.begin());
    }
    bool endsAt(std::uint64_t place) override { return place == data_.size(); }

private:
    View data_;
};

class MemorySink : public Sink {
public:
    Bytes data;
    void write(View part) override { append(data, part); }
    void finish() override {}
    void change(std::uint64_t place, View part) override { std::ranges::copy(part, data.begin() + static_cast<std::ptrdiff_t>(place)); }
    std::uint64_t written() const override { return data.size(); }
};

inline fs::path partName(const fs::path& name, size_t number) {
    if (number == 0) return name;
    return name.parent_path() / toPath(std::format("{}.{:03}{}", toText(name.stem()), number, toText(name.extension())));
}

// For archive.012.qoc returns archive.qoc, for other names the same name.
inline fs::path mainName(const fs::path& name) {
    const fs::path stem = name.stem();
    const std::string number = toText(stem.extension());  // for example ".012"
    if (number.size() < 4 || !std::all_of(number.begin() + 1, number.end(), [](char c) { return c >= '0' && c <= '9'; })) return name;
    return name.parent_path() / toPath(toText(stem.stem()) + toText(name.extension()));
}

class DiskSource : public Source {
public:
    explicit DiskSource(const fs::path& name) : name_(name) {
        open(0);
        ends_.push_back(fs::file_size(name));
    }
    void read(std::uint64_t place, std::span<Byte> out) override {
        if (out.empty()) return;
        findPackages(place + out.size());
        for (size_t part = 0; !out.empty(); ++part) {
            if (place >= ends_[part]) continue;
            open(part);
            const std::uint64_t start = part == 0 ? 0 : ends_[part - 1];
            const auto now = out.first(static_cast<size_t>(std::min<std::uint64_t>(out.size(), ends_[part] - place)));
            file_.seekg(static_cast<std::streamoff>(place - start));
            file_.read(reinterpret_cast<char*>(now.data()), static_cast<std::streamsize>(now.size()));
            if (!file_) fail("cannot read: " + toText(partName(name_, part)));
            place += now.size();
            out = out.subspan(now.size());
        }
    }
    bool endsAt(std::uint64_t place) override {
        findPackages(place);
        return place == ends_.back();
    }

private:
    // We do not know the number of packages in advance, so we look for the next ones only when they are needed.
    void findPackages(std::uint64_t place) {
        while (ends_.back() < place) {
            const fs::path next = partName(name_, ends_.size());
            if (!fs::exists(next)) fail("the file is cut off or a package is missing: " + toText(next));
            ends_.push_back(ends_.back() + fs::file_size(next));
        }
    }
    void open(size_t part) {
        if (file_.is_open() && opened_ == part) return;
        const fs::path name = partName(name_, part);
        file_ = std::ifstream(name, std::ios::binary);
        if (!file_ || fs::is_directory(name)) fail("cannot open: " + toText(name));
        opened_ = part;
    }

    fs::path name_;
    std::vector<std::uint64_t> ends_;  // where the known packages end
    std::ifstream file_;
    size_t opened_ = 0;
};

class DiskSink : public Sink {
public:
    // `partSize`: the size of a package, 0 = one file.
    explicit DiskSink(const fs::path& name, std::uint64_t partSize = 0) : name_(name), partSize_(partSize == 0 ? ~std::uint64_t{0} : partSize) { open(); }
    ~DiskSink() override {  // without finish() something went wrong, and half a file is worse than none
        if (finished_) return;
        file_.close();
        std::error_code ignored;
        for (size_t part = 0; part < parts_; ++part) fs::remove(partName(name_, part), ignored);
    }
    void write(View data) override {
        while (!data.empty()) {
            if (room_ == 0) open();
            const View now = data.first(static_cast<size_t>(std::min<std::uint64_t>(data.size(), room_)));
            file_.write(reinterpret_cast<const char*>(now.data()), static_cast<std::streamsize>(now.size()));
            if (!file_) fail("cannot write: " + toText(partName(name_, parts_ - 1)));
            room_ -= now.size();
            written_ += now.size();
            data = data.subspan(now.size());
        }
    }
    void finish() override {
        close();
        finished_ = true;
    }
    void change(std::uint64_t place, View data) override {
        std::fstream file(name_, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(static_cast<std::streamoff>(place));
        file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        file.close();
        if (!file) fail("cannot write: " + toText(name_));
    }
    std::uint64_t written() const override { return written_; }
    size_t parts() const { return parts_; }

private:
    void open() {
        if (parts_ > 0) close();
        const fs::path name = partName(name_, parts_);
        file_ = std::ofstream(name, std::ios::binary);
        if (!file_) fail("cannot write: " + toText(name));
        ++parts_;
        room_ = partSize_;
    }
    void close() {
        file_.close();
        if (!file_) fail("cannot write: " + toText(partName(name_, parts_ - 1)));
    }

    fs::path name_;
    std::uint64_t partSize_, room_ = 0, written_ = 0;
    std::ofstream file_;
    size_t parts_ = 0;
    bool finished_ = false;
};

// A packed file on the disk. In memory there are only the headers of its chunks. Works with readList and extract.
class DiskFile {
public:
    explicit DiskFile(Source& source) : source_(source) {
        file_ = orFail(openHeader(source.read(0, headerSize)));
        std::uint64_t place = headerSize;
        while (file_.known() < file_.size) {
            const Bytes header = source.read(place, chunkHeaderSize);
            Reader reader(header);
            const size_t bytes = readChunkHeader(reader, file_);
            if (bytes == 0) fail("the file is damaged (chunk header)");
            places_.push_back(place + chunkHeaderSize);
            sizes_.push_back(bytes);
            place += chunkHeaderSize + bytes;
        }
        if (!source.endsAt(place)) fail("the file is damaged (size of the data)");
    }

    const File& file() const { return file_; }
    std::uint64_t packedSize() const { return places_.empty() ? headerSize : places_.back() + sizes_.back(); }

    // Unpacks a part of the data. Reads from the disk only the chunks it needs.
    Bytes unpack(std::uint64_t begin, std::uint64_t length, unsigned threads) const {
        if (length == 0) return {};
        if (begin > file_.size || length > file_.size - begin) fail("the file is damaged (a place outside the data)");
        const size_t first = file_.chunks[chunkAt(file_, begin)].chain, last = chunkAt(file_, begin + length - 1);
        const Bytes packed = source_.read(places_[first], static_cast<size_t>(places_[last] + sizes_[last] - places_[first]));
        File part;
        part.chunks.assign(file_.chunks.begin() + static_cast<std::ptrdiff_t>(first), file_.chunks.begin() + static_cast<std::ptrdiff_t>(last) + 1);
        for (size_t i = 0; i < part.chunks.size(); ++i) {
            File::Chunk& chunk = part.chunks[i];
            chunk.content = View(packed).subspan(static_cast<size_t>(places_[first + i] - places_[first]), sizes_[first + i]);
            chunk.start -= file_.chunks[first].start;
            chunk.chain -= first;
        }
        part.size = part.known();
        return orFail(decodeRange(part, begin - file_.chunks[first].start, length, threads));
    }

private:
    Source& source_;
    File file_;
    std::vector<std::uint64_t> places_;  // where the content of each chunk lies
    std::vector<size_t> sizes_;          // and how long it is
};
inline const File& chunksOf(const DiskFile& archive) { return archive.file(); }
inline Bytes unpack(const DiskFile& archive, std::uint64_t begin, std::uint64_t length, unsigned threads) { return archive.unpack(begin, length, threads); }

}  // namespace qoc
