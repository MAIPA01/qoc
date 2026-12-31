// Tests: random data there and back, files damaged on purpose, and folders.
#include <qoc/qoc_files.hpp>
#include <array>
#include <cstdlib>
#include <functional>
#include <print>
#include <random>
namespace fs = std::filesystem;

void expect(bool ok, const char* what) {
    if (ok) return;
    std::println("ERROR: {}", what);
    std::exit(1);
}
bool refuses(auto&& work) {
    try { work(); } catch (const std::exception&) { return true; }
    return false;
}

// A folder as data to pack, all in memory.
qoc::Bytes packFolder(const fs::path& name) {
    const qoc::FolderData folder = qoc::scanFolder(name, [](const fs::path&) { return false; });
    qoc::Bytes data(static_cast<size_t>(folder.size));
    folder.read(0, data);
    return data;
}

void testFolders() {
    const fs::path base = fs::temp_directory_path() / "qoc_test_folder";
    fs::remove_all(base);
    const fs::path source = qoc::toPath("źródło"), in = base / source;  // Polish letters on purpose: names do not have to be ASCII
    fs::create_directories(in / "empty folder");
    fs::create_directories(in / "a" / "b");
    const auto text = [](std::string s) { return qoc::Bytes(s.begin(), s.end()); };
    const std::vector<std::pair<std::string, qoc::Bytes>> files{
        {"a.txt", text("the quick brown fox")}, {"a/b/zażółć.txt", qoc::Bytes(300000, 7)}, {"a/empty.bin", {}}, {"ab.txt", text("ab")}, {"a/b.txt", qoc::Bytes(5000, 'x')}};
    for (const auto& [name, content] : files) qoc::writeFile(in / qoc::toPath(name), content);
    qoc::writeTime(in / "a.txt", 1000000000);
    qoc::makeProgram(in / "ab.txt");
    const bool marks = qoc::isProgram(in / "ab.txt");  // not on Windows

    qoc::Settings s;
    s.archive = true;
    s.chunk = 1024;  // many chunks, so that files lie on their borders
    const qoc::Bytes packed = qoc::encode(packFolder(in), s);
    const qoc::File file = qoc::orFail(qoc::open(packed));

    // Every file on its own: the same content, and no file needs chunks of another one.
    for (const qoc::Level level : {qoc::Level::Fast, qoc::Level::High, qoc::Level::Ultra}) {
        const qoc::Bytes data = packFolder(in);
        qoc::Settings one;
        one.level = level;
        one.archive = true;
        one.files = qoc::scanFolder(in, [](const fs::path&) { return false; }).starts();
        const qoc::Bytes single = qoc::encode(data, one);
        const qoc::File opened = qoc::orFail(qoc::open(single));
        expect(qoc::orFail(qoc::decode(single)) == data, "files packed on their own");
        for (const qoc::Entry& entry : qoc::readList(opened))
            if (entry.size > 0) expect(opened.chunks[opened.chunks[qoc::chunkAt(opened, entry.start)].chain].start == entry.start, "a file starts its own chain");
        const fs::path target = base / ("single" + std::to_string(static_cast<int>(level)));
        expect(qoc::extract(opened, target, {"źródło/a/b.txt", "źródło/a.txt"}) == 2, "two distant files");
        expect(qoc::readFile(target / source / "a" / "b.txt") == files[4].second, "content of a file on its own");
    }

    expect(qoc::extract(file, base / "all", {}) == files.size(), "number of files");
    for (const auto& [name, content] : files) expect(qoc::readFile(base / "all" / source / qoc::toPath(name)) == content, "content of a file");
    expect(fs::is_directory(base / "all" / source / "empty folder"), "empty folder");
    expect(qoc::readTime(base / "all" / source / "a.txt") == 1000000000, "date of a file");
    expect(qoc::isProgram(base / "all" / source / "ab.txt") == marks && !qoc::isProgram(base / "all" / source / "a.txt"), "programs marked");
    expect(refuses([&] { qoc::extract(file, base / "all", {}); }), "overwriting files");

    expect(qoc::extract(file, base / "one", {"źródło/a/b.txt"}) == 1, "one file");
    expect(qoc::readFile(base / "one" / source / "a" / "b.txt") == files[4].second, "content of one file");
    expect(qoc::extract(file, base / "subfolder", {"źródło/a/"}) == 3, "subfolder");
    expect(refuses([&] { qoc::extract(file, base / "none", {"źródło/missing"}); }), "file that does not exist");

    // A malicious archive: the path leads out of the folder.
    for (const std::string path : {"../escape.txt", "/escape.txt", "a/../../escape.txt"}) {
        qoc::Bytes evil;
        qoc::put(evil, 12 + qoc::entrySize + path.size(), 8);
        qoc::put(evil, 1, 4);
        qoc::put(evil, 2, 8);
        qoc::put(evil, 0, 8);
        qoc::put(evil, 0, 1);
        qoc::put(evil, path.size(), 2);
        evil.insert(evil.end(), path.begin(), path.end());
        qoc::append(evil, text("ha"));
        const qoc::Bytes evilPacked = qoc::encode(evil, s);
        expect(refuses([&] { qoc::extract(qoc::orFail(qoc::open(evilPacked)), base / "target", {}); }), "unsafe path");
    }
    expect(!fs::exists(base / "escape.txt"), "file outside the folder");

    // Damaged lists of files must not cause a crash.
    std::mt19937 rng(2);
    const qoc::Bytes good = packFolder(in);
    for (int k = 0; k < 3000; ++k) {
        qoc::Bytes bad = good;
        for (int m = 0; m < 3; ++m) bad[rng() % 200] = static_cast<qoc::Byte>(rng());
        s.chunk = 1 << 20;
        s.forceUnit = true;
        s.filter = qoc::Filter::None;
        const qoc::Bytes badPacked = qoc::encode(qoc::View(bad).first(rng() % 4 ? 400 : bad.size() % 5000), s);
        refuses([&] { qoc::readList(qoc::orFail(qoc::open(badPacked))); });
    }
    fs::remove_all(base);
    std::println("folders OK");
}

// Packed files that stay on the disk, whole and as packages, packed in small blocks and unpacked in small windows.
void testDisk() {
    const fs::path base = fs::temp_directory_path() / "qoc_test_disk";
    fs::remove_all(base);
    fs::create_directories(base);
    std::mt19937 rng(3);
    for (int k = 0; k < 60; ++k) {
        qoc::Bytes data(rng() % 400000);
        for (size_t i = 0; i < data.size(); ++i) data[i] = i > 5000 && rng() % 20 ? data[i - 5000] : static_cast<qoc::Byte>(rng());
        qoc::Settings s;
        s.level = static_cast<qoc::Level>(k % 4);
        s.chunk = 1024 << rng() % 6;
        s.block = 40000;
        const fs::path name = base / std::format("{}.qoc", k);
        qoc::DiskSink sink(name, k % 3 ? 1000 + rng() % 50000 : 0);
        qoc::encode(data.size(), [&](std::uint64_t place, size_t size) { return qoc::View(data).subspan(static_cast<size_t>(place), size); }, s, [&](qoc::View part) { sink.write(part); });
        sink.finish();

        qoc::DiskSource source(name);
        const qoc::DiskFile file(source);
        expect(file.packedSize() == sink.written(), "size of a packed file");
        qoc::Bytes back;
        const qoc::Window all[] = {{0, data.size()}};
        for (const qoc::Window& window : qoc::chooseWindows(file.file(), all, 90000)) qoc::append(back, file.unpack(window.begin, window.end - window.begin, 2));
        expect(back == data, "content of a file on the disk");
        for (int m = 0; m < 5 && !data.empty(); ++m) {
            const size_t begin = rng() % data.size(), size = rng() % (data.size() - begin + 1);
            expect(std::ranges::equal(file.unpack(begin, size, 1), qoc::View(data).subspan(begin, size)), "a part of a file on the disk");
        }
        // Without its end or with something after it.
        const fs::path last = qoc::partName(name, sink.parts() - 1);
        qoc::Bytes end = qoc::readFile(last);
        end.push_back(0);
        qoc::writeFile(last, end);
        expect(refuses([&] { qoc::DiskSource longer(name); qoc::DiskFile{longer}; }), "bytes after the end of a file on the disk");
        fs::resize_file(last, end.size() - 2);
        expect(refuses([&] { qoc::DiskSource shorter(name); qoc::DiskFile{shorter}.unpack(0, data.size(), 1); }), "cut off file on the disk");
    }
    // A sink that was not finished leaves nothing behind.
    { qoc::DiskSink sink(base / "half.qoc", 10); sink.write(qoc::Bytes(35)); }
    expect(!fs::exists(base / "half.qoc") && !fs::exists(base / "half.003.qoc"), "unfinished file left behind");
    fs::remove_all(base);
    std::println("disk OK");
}

// The functions that the program and the functions for C are made of.
void testFiles() {
    const fs::path base = fs::temp_directory_path() / "qoc_test_files", in = base / qoc::toPath("żółw");
    fs::remove_all(base);
    fs::create_directories(in / "a");
    qoc::Bytes text(200000);
    for (size_t i = 0; i < text.size(); ++i) text[i] = static_cast<qoc::Byte>(i * i / 900);
    qoc::writeFile(in / "a" / "one.bin", text);
    qoc::writeFile(in / "two.bin", qoc::View(text).first(777));

#ifdef QOC_ENCRYPTION
    const std::string_view passwords[] = {"", "a password"};
#else
    const std::string_view passwords[] = {""};
#endif
    for (const std::string_view password : passwords)
        for (const bool single : {false, true})
            for (const std::uint64_t partSize : {0, 5000}) {
                qoc::PackOptions options;
                options.single = single;
                options.partSize = partSize;
                options.password = password;
                // The result lies in the packed folder and has to leave itself out.
                const fs::path name = in / "result.qoc", target = base / std::format("out{}{}{}", password.size(), single, partSize);
                const qoc::PackResult result = qoc::pack(in, name, options);
                expect((result.packages > 1) == (partSize > 0) && fs::file_size(name) <= result.packedSize, "result of packing");
                expect(qoc::Archive::isLocked(name) == !password.empty(), "is a password needed");
                expect(password.empty() || refuses([&] { qoc::Archive{name}; }), "opening without a password");
                {  // Windows does not remove a file that is still open
                    const qoc::Archive archive(partSize > 0 ? qoc::partName(name, 1) : name, password);
                    expect(archive.isFolder() && archive.entries().size() == 4 && archive.find("żółw/a/") && !archive.find("a"), "list of files");
                    const qoc::Entry* one = archive.find("żółw/a/one.bin");
                    expect(one && archive.read(*one) == text, "one file");
                    qoc::Bytes part(1000);
                    archive.read(*one, 5000, part, 1);
                    expect(std::ranges::equal(part, qoc::View(text).subspan(5000, 1000)) && refuses([&] { archive.read(*one, text.size() - 999, part); }), "a part of a file");
                    expect(archive.extract(target, {"żółw/two.bin", "żółw/a"}) == 2 && qoc::readFile(target / qoc::toPath("żółw") / "a" / "one.bin") == text, "extracting");
                }
                for (size_t i = 0; i < result.packages; ++i) fs::remove(qoc::partName(name, i));
            }

    // One file, on the disk and in memory.
    const fs::path name = in / "two.bin", packed = base / "file.qoc";
    qoc::pack(name, packed);
    expect(refuses([&] { qoc::pack(name, name); }) && refuses([&] { qoc::Archive(packed).extract(packed); }), "overwriting the source");
    expect(qoc::Archive(packed).extract(base / "file") == 1 && qoc::readFile(base / "file") == qoc::readFile(name), "one packed file");
    for (const std::string_view password : passwords) {
        qoc::PackOptions options;
        options.password = password;
        options.settings.level = qoc::Level::High;
        const qoc::Bytes memory = qoc::pack(text, options);
        const qoc::Archive archive(memory, password);
        expect(!archive.isFolder() && archive.entries().size() == 1 && archive.read(archive.entries()[0]) == text, "packing in memory");
    }
    qoc::PackOptions wrong;
    wrong.settings.chunk = 5;
    expect(refuses([&] { qoc::pack(name, packed, wrong); }), "wrong options");
    fs::remove_all(base);
    std::println("files OK");
}

// The end of the file follows from the sizes in the headers, so no end marker is needed.
void testEnding() {
    {
        qoc::Bytes data(5000);
        for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<qoc::Byte>(i * i / 700);
        qoc::Settings s;
        s.chunk = 1024;
        const qoc::Bytes packed = qoc::encode(data, s);
        expect(qoc::decode(packed) == data, "whole file");
        for (size_t n = 0; n < packed.size(); ++n) {
            expect(!qoc::decode(qoc::View(packed).first(n)), "file cut off");
        }
        for (size_t n = 1; n < 40; ++n) {
            qoc::Bytes longer = packed;
            longer.resize(packed.size() + n);
            expect(!qoc::decode(longer), "bytes after the end of the file");
        }
        qoc::Bytes other = packed;
        other[3] = '9';
        expect(!qoc::decode(other), "unknown kind");
    }
    std::println("end of file OK");
}

// Chunks that copy from earlier ones: various sizes, filters and numbers of threads.
void testLinked() {
    std::mt19937 rng(3);
    qoc::Bytes once(90000);
    for (size_t i = 0; i < once.size(); ++i) once[i] = static_cast<qoc::Byte>(rng() % 9 == 0 ? 0xE8 : i / 7 % 5 == 0 ? 0 : rng());
    qoc::Bytes data;
    for (size_t k = 0; k < 5; ++k) {
        qoc::append(data, qoc::View(once).subspan(k * 97));
        for (int m = 0; m < 20; ++m) data[rng() % data.size()] ^= 1;
    }
    size_t linked = 0;
    for (const size_t chunk : {3000, 65536, 100000})
        for (const auto level : {qoc::Level::High, qoc::Level::Max})
            for (const size_t unit : {1, 3, 200})
                for (int filter = -1; filter < 7; ++filter)
                    for (const unsigned threads : {1u, 7u}) {
                        qoc::Settings s;
                        s.chunk = chunk;
                        s.level = level;
                        s.unit = unit;
                        s.forceUnit = true;
                        if (filter >= 0) s.filter = static_cast<qoc::Filter>(filter);
                        const qoc::Bytes packed = qoc::encode(data, s);
                        expect(qoc::decode(packed, threads) == data, "chunks that copy from earlier ones");
                        const qoc::File file = qoc::orFail(qoc::open(packed));
                        for (const auto& c : file.chunks) linked += c.settings.linked;
                        const auto part = qoc::decodeRange(file, 200000, 1000, threads);
                        expect(part && std::ranges::equal(*part, qoc::View(data).subspan(200000, 1000)), "part of the data");
                    }
    expect(linked > 0, "no chunk uses earlier ones");

    // A repeat farther than 16 MB needs a 4-byte distance.
    qoc::Bytes distant((17u << 20) + 500);
    for (auto& byte : distant) byte = static_cast<qoc::Byte>(rng());
    qoc::append(distant, qoc::Bytes(distant.begin(), distant.begin() + 300000));
    {
        qoc::Settings s;
        s.level = qoc::Level::High;
        const qoc::Bytes packed = qoc::encode(distant, s);
        expect(packed.size() < distant.size() - 200000, "a distant repeat did not get shorter");
        expect(qoc::decode(packed) == distant, "distant repeat");
    }
    std::println("chains of chunks OK");
}

// Every filter must be reversible, also on data full of bytes that look like processor instructions.
void testFilters() {
    std::mt19937 rng(5);
    const qoc::Byte codes[] = {0xE8, 0xE9, 0x0F, 0x80, 0x8F, 0x48, 0x4F, 0x8B, 0x8D, 0x05, 0x3D, 0x00, 0xFF, 0x01, 0x94, 0x97, 0x90, 0xB0, 0xF0};
    for (int k = 0; k < 20000; ++k) {
        qoc::Bytes data(rng() % 70);
        for (auto& b : data) b = codes[rng() % std::size(codes)];
        const size_t unit = 3 + rng() % 2;
        const qoc::ChunkSettings all[] = {{1, qoc::Filter::X86}, {1, qoc::Filter::Arm64}, {1, qoc::Filter::Delta, 1 + rng() % 9}, {unit, qoc::Filter::UnitByte, 1, rng() % unit},
                                          {unit, qoc::Filter::UnitByteStep, 1 + rng() % 9, rng() % unit}, {2, qoc::Filter::Predict16, 2 + 2 * (rng() % 3), rng() % 2},
                                          {1, qoc::Filter::Parts, 1 + rng() % 65535, rng() % 256}};
        for (const auto& c : all) {
            qoc::Bytes room;
            const qoc::View changed = qoc::filterChunk(data, c, room);
            qoc::Bytes back(changed.begin(), changed.end());
            qoc::undoFilter(back, c);
            expect(back == data, "the filter did not return the same data");
        }
    }
    std::println("filters OK");
}

#ifdef QOC_ENCRYPTION
void testEncryption() {
    const qoc::KeyCost cheap{64, 1};  // a weak key, only to make the test quick
    const qoc::Secret password(std::string("a long password, zażółć")), other(std::string("a long password, zażółc"));
    qoc::Bytes data(3000);
    for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<qoc::Byte>(i * i / 300);
    const qoc::Bytes file = qoc::encode(data, {});

    const fs::path name = fs::temp_directory_path() / "qoc_test_locked.qoc";
    const auto encrypt = [&](const qoc::Bytes& content, size_t piece) {
        qoc::DiskSink disk(name);
        qoc::EncryptedSink sink(disk, password, 3, cheap);
        for (size_t i = 0; i < content.size(); i += piece) sink.write(qoc::View(content).subspan(i, std::min(piece, content.size() - i)));
        sink.finish();
        return qoc::readFile(name);
    };
    const auto decrypt = [&](qoc::View content, const qoc::Secret& key, size_t size) {
        qoc::writeFile(name, content);
        qoc::DiskSource disk(name);
        return qoc::DecryptedSource(disk, key, 2).Source::read(0, size);
    };
    const auto accepts = [&](qoc::View content, const qoc::Secret& key, size_t size) { return !refuses([&] { decrypt(content, key, size); }); };

    const qoc::Bytes locked = encrypt(file, 100);
    const size_t size = file.size();
    expect(decrypt(locked, password, size) == file, "encryption");
    expect(!accepts(locked, other, size), "wrong password accepted");
    expect(!qoc::open(locked), "encrypted file opened without a password");
    expect(encrypt(file, 1000) != locked, "encrypting twice gave the same result");
    for (size_t i = 0; i < locked.size(); ++i) {
        if (i >= 28 && i < 36) continue;  // the cost of the key: checked separately below, because it can take a lot of memory
        qoc::Bytes changed = locked;
        changed[i] ^= 1;
        expect(!accepts(changed, password, size), "changed file accepted");
        expect(!accepts(qoc::View(locked).first(i), password, size), "cut off file accepted");
    }
    qoc::Bytes changed = locked;
    changed[28] ^= 1;
    expect(!accepts(changed, password, size), "changed key cost accepted");
    changed[31] = 255;
    expect(!accepts(changed, password, size), "key cost that is too high accepted");
    changed = locked;
    changed.push_back(0);
    expect(!accepts(changed, password, size), "bytes after the end accepted");

    // Several parts of 1 MB: they must not be swapped, and a size on the border has to work.
    for (const size_t all : {size_t{1}, qoc::cryptPart, qoc::cryptPart + 1, 3 * qoc::cryptPart}) {
        qoc::Bytes big(all);
        for (size_t i = 0; i < all; ++i) big[i] = static_cast<qoc::Byte>(i * i >> 9);
        qoc::Bytes parts = encrypt(big, 300000);
        expect(parts == qoc::readFile(name) && decrypt(parts, password, all) == big, "file size in encryption");
        if (all < 2 * qoc::cryptPart) continue;
        {
            qoc::DiskSource disk(name);
            qoc::DecryptedSource source(disk, password);
            for (const size_t place : {size_t{0}, qoc::cryptPart - 5, qoc::cryptPart, 2 * qoc::cryptPart + 7})
                for (const size_t n : {size_t{0}, size_t{1}, size_t{20}, qoc::cryptPart - 10})
                    expect(std::ranges::equal(source.Source::read(place, n), qoc::View(big).subspan(place, n)), "a part of an encrypted file");
        }
        // The last part is cut off and the size in the header is corrected to match.
        qoc::Bytes shorter(parts.begin(), parts.end() - static_cast<std::ptrdiff_t>((all - 1) % qoc::cryptPart + 1 + qoc::sealSize));
        const size_t less = (all - 1) / qoc::cryptPart * qoc::cryptPart;
        qoc::store(&shorter[4], std::uint64_t{less});
        expect(!accepts(shorter, password, less), "file without its last part accepted");
        const auto first = parts.begin() + qoc::encryptedHeaderSize, second = first + static_cast<std::ptrdiff_t>(qoc::cryptPart + qoc::sealSize);
        std::swap_ranges(first, second, second);
        expect(!accepts(parts, password, all), "swapped parts accepted");
    }
    fs::remove(name);
    std::println("encryption OK");
}
#endif

// The number of random attempts: qoc_test 30000. Without it, 2000.
// The format is frozen: files packed by the first version have to be readable forever. format-1.qoc was packed once,
// on 30 December 2026, and must never be replaced. It holds the data below, with every filter and every mode.
qoc::Bytes frozenData() {
    std::mt19937 rng(2026);
    qoc::Bytes data;
    for (int kind = 0; kind < 8; ++kind)
        for (int mode = 0; mode < 4; ++mode)
            for (size_t i = 0; i < 4800; ++i) {
                const size_t n = data.size();
                if (n > 6000 && i % 1600 > 1200) data.push_back(data[n - 5003]);                      // distant repeats
                else if (n > 90 && i % 800 > 500) data.push_back(static_cast<qoc::Byte>(data[n - 60] + rng() % 5));  // small differences
                else if (i % 5 == 0 && kind == 1) data.push_back(0xE8);                               // jumps of x86
                else if (i % 4 == 3 && kind == 6) data.push_back(0x94);                               // jumps of ARM
                else data.push_back(static_cast<qoc::Byte>(i % 3 ? i / 7 : rng() % 20));
            }
    return data;
}
void testFrozenFormat(bool create) {
    const qoc::Bytes data = frozenData();
    const fs::path name = fs::path(QOC_TESTS) / "format-1.qoc";
    if (create) {  // only when the format changes, that is for a new version with another name
        qoc::Bytes packed(qoc::magic.begin(), qoc::magic.end());
        qoc::put(packed, qoc::Plain, 1);
        qoc::put(packed, data.size(), 8);
        for (size_t i = 0; i < 32; ++i) {
            qoc::Settings s;
            s.filter = static_cast<qoc::Filter>(i / 4);
            s.level = static_cast<qoc::Level>(i % 4);
            s.chunk = 2000;
            qoc::append(packed, qoc::View(qoc::encode(qoc::View(data).subspan(i * 4800, 4800), s)).subspan(qoc::headerSize));
        }
        qoc::writeFile(name, packed);
    }
    const qoc::Bytes packed = qoc::readFile(name);
    expect(qoc::decode(packed) == data, "a file packed by the first version");
    std::array<bool, 8> filters{};
    bool linked = false;
    const qoc::File file = qoc::orFail(qoc::open(packed));
    for (const auto& chunk : file.chunks) filters[static_cast<size_t>(chunk.settings.filter)] = true, linked |= chunk.settings.linked;
    expect(std::ranges::all_of(filters, std::identity{}) && linked, "every filter in the file of the first version");
    std::println("frozen format OK");
}

int main(int argc, char** argv) {
    const bool create = argc > 1 && std::string(argv[1]) == "--create-format-file";
    const int attempts = argc > 1 && !create ? std::stoi(argv[1]) : 2000;
    testFrozenFormat(create);
    testFolders();
    testDisk();
    testFiles();
    testEnding();
    testLinked();
    testFilters();
#ifdef QOC_ENCRYPTION
    testEncryption();
#endif
    std::mt19937 rng(1);
    auto r = [&](size_t n) { return static_cast<size_t>(rng() % n); };
    size_t accepted = 0, rejected = 0, damagedButAccepted = 0;
    auto check = [&](const qoc::Bytes& b, size_t unit) {
        constexpr size_t chunks[] = {1024, 1500, 70000, 4u << 20};
        qoc::Settings s;
        s.unit = r(3) ? unit : 1;
        s.forceUnit = r(2) == 1;
        if (r(2)) s.filter = static_cast<qoc::Filter>(r(8));
        s.chunk = chunks[r(4)];
        s.level = static_cast<qoc::Level>(r(4));
        s.threads = static_cast<unsigned>(1 + r(3));
        auto packed = qoc::encode(b, s);
        const auto back = qoc::decode(packed, 1 + rng() % 3);
        const size_t limit = qoc::headerSize + b.size() + qoc::chunkHeaderSize * (b.size() / (s.chunk - qoc::border) + 1);
        if (!back || *back != b || packed.size() > limit) { std::println("ERROR: size {}, unit {}", b.size(), unit); std::exit(1); }
        return packed;
    };
    for (size_t unit : {1, 2, 3, 4, 5, 7, 16, 255})
        for (size_t n = 0; n < 300; ++n) { check(qoc::Bytes(n, 0), unit); check(qoc::Bytes(n, 7), unit); }
    qoc::Bytes noise(400000);
    for (auto& x : noise) x = static_cast<qoc::Byte>(rng());
    for (size_t unit : {1, 2, 3})
        for (size_t d : {1023, 1024, 1025, 65535, 65536, 65537}) { auto c = noise; std::copy_n(c.begin(), 300 * unit, c.begin() + static_cast<long>(d * unit)); check(c, unit); }
    for (int k = 0; k < attempts; ++k) {
        qoc::Bytes b;
        const size_t n = r(20) ? r(900) : r(150000), alphabet = 1 + r(4), unit = 1 + r(r(4) ? 6 : 255);
        while (b.size() < n) {
            if (b.size() > 9 && r(3) == 0) { size_t from = r(b.size()); for (size_t l = 1 + r(80); l--;) b.push_back(b[from++]); }
            else if (b.size() > unit && r(3) == 0) for (size_t l = (1 + r(r(4) ? 8 : 400)) * unit; l--;) b.push_back(static_cast<qoc::Byte>(b[b.size() - unit] + r(18) - 9));
            else if (r(12) == 0) for (int v : {0xE8 + (int)r(2), (int)r(256), (int)r(256), (int)r(3), r(2) ? 0 : 255}) b.push_back(static_cast<qoc::Byte>(v));
            else if (b.size() > 700 && r(4) == 0) for (size_t l = 200 + r(3000), w = 30 * unit; l-- && w < b.size();) b.push_back(static_cast<qoc::Byte>(b[b.size() - w] + r(15) - 7));
            else b.insert(b.end(), 1 + r(r(3) ? 3 : 90), static_cast<qoc::Byte>(r(alphabet) + r(2) * rng()));
        }
        auto e = check(b, unit);
        const auto good = e;
        for (size_t m = 1 + r(4); m--;) e[r(8) || e.size() < 21 ? r(e.size()) : 20 + r(e.size() - 20)] = static_cast<qoc::Byte>(rng());
        if (r(5) == 0) e.resize(r(e.size()));
        const auto d = qoc::decode(e, 1);
        (d ? accepted : rejected)++;
        if (d && *d != b) ++damagedButAccepted;
    }
    std::println("tests OK; damaged files: {} rejected, {} accepted with wrong content", rejected, damagedButAccepted);
}
