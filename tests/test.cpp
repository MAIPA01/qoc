// Testy: losowe dane tam i z powrotem, celowo uszkodzone pliki i foldery.
#include <qoc/qoc_archive.hpp>
#ifdef QOC_ENCRYPTION
#include <qoc/qoc_crypt.hpp>
#endif
#include <cstdlib>
#include <print>
#include <random>
namespace fs = std::filesystem;

void expect(bool ok, const char* what) {
    if (ok) return;
    std::println("BŁĄD: {}", what);
    std::exit(1);
}
bool refuses(auto&& work) {
    try { work(); } catch (const std::exception&) { return true; }
    return false;
}

void testFolders() {
    const fs::path base = fs::temp_directory_path() / "qoc_test_folder";
    fs::remove_all(base);
    const fs::path in = base / "źródło";
    fs::create_directories(in / "pusty folder");
    fs::create_directories(in / "a" / "b");
    const auto text = [](std::string s) { return qoc::Bytes(s.begin(), s.end()); };
    const std::vector<std::pair<std::string, qoc::Bytes>> files{
        {"a.txt", text("ala ma kota")}, {"a/b/zażółć.txt", qoc::Bytes(300000, 7)}, {"a/pusty.bin", {}}, {"ab.txt", text("ab")}, {"a/b.txt", qoc::Bytes(5000, 'x')}};
    for (const auto& [name, content] : files) qoc::writeFile(in / qoc::toPath(name), content);
    qoc::writeTime(in / "a.txt", 1000000000);

    size_t skipped = 0;
    qoc::Settings s;
    s.archive = true;
    s.chunk = 1024;  // dużo chunków, żeby pliki leżały na granicach
    const qoc::Bytes packed = qoc::encode(qoc::packFolder(in, [](const fs::path&) { return false; }, skipped), s);
    const qoc::File file = qoc::orFail(qoc::open(packed));

    expect(qoc::extract(file, base / "wszystko", {}) == files.size(), "liczba plików");
    for (const auto& [name, content] : files) expect(qoc::readFile(base / "wszystko" / "źródło" / qoc::toPath(name)) == content, "treść pliku");
    expect(fs::is_directory(base / "wszystko" / "źródło" / "pusty folder"), "pusty folder");
    expect(qoc::readTime(base / "wszystko" / "źródło" / "a.txt") == 1000000000, "data pliku");
    expect(refuses([&] { qoc::extract(file, base / "wszystko", {}); }), "nadpisywanie plików");

    expect(qoc::extract(file, base / "jeden", {"źródło/a/b.txt"}) == 1, "jeden plik");
    expect(qoc::readFile(base / "jeden" / "źródło" / "a" / "b.txt") == files[4].second, "treść jednego pliku");
    expect(qoc::extract(file, base / "podfolder", {"źródło/a/"}) == 3, "podfolder");
    expect(refuses([&] { qoc::extract(file, base / "brak", {"źródło/nie ma"}); }), "nieistniejący plik");

    // Złośliwe archiwum: ścieżka wychodzi z folderu.
    for (const std::string path : {"../ucieczka.txt", "/ucieczka.txt", "a/../../ucieczka.txt"}) {
        qoc::Bytes evil;
        qoc::put(evil, 12 + 18 + path.size(), 8);
        qoc::put(evil, 1, 4);
        qoc::put(evil, 2, 8);
        qoc::put(evil, 0, 8);
        qoc::put(evil, path.size(), 2);
        evil.insert(evil.end(), path.begin(), path.end());
        qoc::append(evil, text("ha"));
        const qoc::Bytes evilPacked = qoc::encode(evil, s);
        expect(refuses([&] { qoc::extract(qoc::orFail(qoc::open(evilPacked)), base / "cel", {}); }), "niebezpieczna ścieżka");
    }
    expect(!fs::exists(base / "ucieczka.txt"), "plik poza folderem");

    // Uszkodzone listy plików nie mogą spowodować awarii.
    std::mt19937 rng(2);
    const qoc::Bytes good = qoc::packFolder(in, [](const fs::path&) { return false; }, skipped);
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
    std::println("foldery OK");
}

// Koniec pliku poznajemy po wielkościach z nagłówków, więc nie trzeba znacznika końca.
void testEnding() {
    for (const bool rans : {false, true}) {
        qoc::Bytes data(5000);
        for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<qoc::Byte>(i * i / 700);
        qoc::Settings s;
        s.chunk = 1024;
        s.rans = rans;
        const qoc::Bytes packed = qoc::encode(data, s);
        expect(qoc::decode(packed) == data && qoc::isWhole(packed), "cały plik");
        for (size_t n = 0; n < packed.size(); ++n) {
            expect(!qoc::decode(qoc::View(packed).first(n)), "urwany plik");
            expect(n < 1 || !qoc::isWhole(qoc::View(packed).first(n)), "urwany plik wygląda na cały");
        }
        for (size_t n = 1; n < 40; ++n) {
            qoc::Bytes longer = packed;
            longer.resize(packed.size() + n);
            expect(!qoc::decode(longer), "bajty za końcem pliku");
        }
        qoc::Bytes other = packed;
        other[3] = '9';
        expect(!qoc::decode(other), "nieznane flagi");
    }
    std::println("koniec pliku OK");
}

// Chunki, które kopiują z wcześniejszych: różne wielkości, filtry i liczby wątków.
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
                for (int filter = -1; filter < 6; ++filter)
                    for (const unsigned threads : {1u, 7u}) {
                        qoc::Settings s;
                        s.chunk = chunk;
                        s.level = level;
                        s.unit = unit;
                        s.forceUnit = true;
                        s.rans = threads > 1;
                        if (filter >= 0) s.filter = static_cast<qoc::Filter>(filter);
                        const qoc::Bytes packed = qoc::encode(data, s);
                        expect(qoc::decode(packed, threads) == data, "chunki kopiujące z wcześniejszych");
                        const qoc::File file = qoc::orFail(qoc::open(packed));
                        for (const auto& c : file.chunks) linked += c.settings.linked;
                        const auto part = qoc::decodeRange(file, 200000, 1000, threads);
                        expect(part && std::ranges::equal(*part, qoc::View(data).subspan(200000, 1000)), "fragment danych");
                    }
    expect(linked > 0, "żaden chunk nie korzysta z wcześniejszych");

    // Powtórzenie dalej niż 16 MB wymaga odległości na 4 bajtach.
    qoc::Bytes distant((17u << 20) + 500);
    for (auto& byte : distant) byte = static_cast<qoc::Byte>(rng());
    qoc::append(distant, qoc::Bytes(distant.begin(), distant.begin() + 300000));
    for (const bool rans : {false, true}) {
        qoc::Settings s;
        s.level = qoc::Level::High;
        s.rans = rans;
        const qoc::Bytes packed = qoc::encode(distant, s);
        const qoc::File file = qoc::orFail(qoc::open(packed));
        expect(std::ranges::any_of(file.chunks, [](const auto& c) { return c.settings.wide; }), "żaden chunk nie ma dalekiego zasięgu");
        expect(packed.size() < distant.size() - 200000, "dalekie powtórzenie się nie skróciło");
        expect(qoc::decode(packed) == distant, "dalekie powtórzenie");
    }
    std::println("łańcuchy chunków OK");
}

// Każdy filtr musi dać się cofnąć, także na danych pełnych bajtów, które wyglądają jak rozkazy procesora.
void testFilters() {
    std::mt19937 rng(5);
    const qoc::Byte codes[] = {0xE8, 0xE9, 0x0F, 0x80, 0x8F, 0x48, 0x4F, 0x8B, 0x8D, 0x05, 0x3D, 0x00, 0xFF, 0x01};
    for (int k = 0; k < 20000; ++k) {
        qoc::Bytes data(rng() % 70);
        for (auto& b : data) b = codes[rng() % std::size(codes)];
        const size_t unit = 3 + rng() % 2;
        const qoc::ChunkSettings all[] = {{1, qoc::Filter::X86}, {1, qoc::Filter::Delta, 1 + rng() % 9}, {unit, qoc::Filter::UnitByte, 1, rng() % unit},
                                          {unit, qoc::Filter::UnitByteStep, 1 + rng() % 9, rng() % unit}, {2, qoc::Filter::Predict16, 2 + 2 * (rng() % 3), rng() % 2}};
        for (const auto& c : all) {
            qoc::Bytes room;
            const qoc::View changed = qoc::filterChunk(data, c, room);
            qoc::Bytes back(changed.begin(), changed.end());
            qoc::undoFilter(back, c);
            expect(back == data, "filtr nie wrócił do tych samych danych");
        }
    }
    std::println("filtry OK");
}

#ifdef QOC_ENCRYPTION
void testEncryption() {
    const qoc::KeyCost cheap{64, 1};  // słaby klucz, tylko żeby test był szybki
    const qoc::Secret password(std::string("długie hasło, zażółć")), other(std::string("długie hasło, zażółc"));
    qoc::Bytes data(3000);
    for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<qoc::Byte>(i * i / 300);
    const qoc::Bytes file = qoc::encode(data, {});
    const qoc::Bytes locked = qoc::encrypt(file, password, 0, cheap);
    expect(qoc::decrypt(locked, password) == file && qoc::isWhole(locked), "szyfrowanie");
    expect(!qoc::decrypt(locked, other), "przyjęte złe hasło");
    expect(!qoc::open(locked), "zaszyfrowany plik otwarty bez hasła");
    expect(qoc::encrypt(file, password, 0, cheap) != locked, "dwa szyfrowania dały to samo");
    for (size_t i = 0; i < locked.size(); ++i) {
        if (i >= 28 && i < 36) continue;  // koszt klucza: osobno niżej, bo może zająć dużo pamięci
        qoc::Bytes changed = locked;
        changed[i] ^= 1;
        expect(!qoc::decrypt(changed, password), "przyjęty zmieniony plik");
        expect(!qoc::decrypt(qoc::View(locked).first(i), password) && !qoc::isWhole(qoc::View(locked).first(i)), "przyjęty urwany plik");
    }
    qoc::Bytes changed = locked;
    changed[28] ^= 1;
    expect(!qoc::decrypt(changed, password), "przyjęta zmiana kosztu klucza");
    changed[31] = 255;
    expect(!qoc::decrypt(changed, password), "przyjęty za duży koszt klucza");

    // Kilka części po 1 MB: nie wolno ich przestawić, a wielkość na granicy musi działać.
    for (const size_t size : {size_t{0}, size_t{1}, qoc::cryptPart, qoc::cryptPart + 1, 3 * qoc::cryptPart}) {
        const qoc::Bytes big(size, 7);
        qoc::Bytes parts = qoc::encrypt(big, password, 3, cheap);
        expect(qoc::decrypt(parts, password, 2) == big, "wielkość pliku w szyfrowaniu");
        if (size < 2 * qoc::cryptPart) continue;
        const auto first = parts.begin() + qoc::encryptedHeaderSize, second = first + static_cast<std::ptrdiff_t>(qoc::cryptPart + qoc::sealSize);
        std::swap_ranges(first, second, second);
        expect(!qoc::decrypt(parts, password), "przyjęte przestawione części");
    }
    std::println("szyfrowanie OK");
}
#endif

// Liczba losowych prób: qoc_test 30000. Bez niej 2000.
int main(int argc, char** argv) {
    const int attempts = argc > 1 ? std::stoi(argv[1]) : 2000;
    testFolders();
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
        if (r(2)) s.filter = static_cast<qoc::Filter>(r(6));
        s.chunk = chunks[r(4)];
        s.rans = r(2) == 1;
        s.level = static_cast<qoc::Level>(r(4));
        s.threads = static_cast<unsigned>(1 + r(3));
        auto packed = qoc::encode(b, s);
        const auto back = qoc::decode(packed, 1 + rng() % 3);
        const size_t limit = qoc::headerSize + b.size() + 16 * (b.size() / (s.chunk - 24) + 1);
        if (!back || *back != b || packed.size() > limit) { std::println("BLAD: rozmiar {}, jednostka {}, rans {}", b.size(), unit, s.rans); std::exit(1); }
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
    std::println("testy OK; uszkodzone: odrzucone {}, przyjęte ze złą treścią {}", rejected, damagedButAccepted);
}
