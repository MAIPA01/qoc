// Program qoc. Wszystkie nazwy plików w środku to tekst UTF-8, także w Windows.

#include <qoc/qoc_archive.hpp>
#ifdef QOC_ENCRYPTION
#include <qoc/qoc_crypt.hpp>
#ifndef _WIN32
#include <termios.h>
#endif
#endif

#include <charconv>
#include <cstdio>
#include <iostream>
#include <print>

using qoc::fail, qoc::toPath, qoc::toText, qoc::readFile, qoc::writeFile;
namespace fs = std::filesystem;

constexpr const char* help =
    "qoc compress   PLIK_LUB_FOLDER WYNIK.qoc [opcje]    pakuj      (krócej: c)\n"
    "qoc decompress ARCHIWUM.qoc WYNIK [-t N]            rozpakuj   (krócej: d)\n"
    "qoc decompress ARCHIWUM.qoc FOLDER -f ŚCIEŻKA       wyjmij z folderu jeden plik\n"
    "qoc list       ARCHIWUM.qoc                         co jest w środku (krócej: l)\n"
    "\n"
    "Pakowanie:\n"
    "  -m, --mode TRYB        0 albo fast   szybko (domyślnie)\n"
    "                         1 albo high   mniejszy plik, wolniej\n"
    "                         2 albo max    jeszcze mniejszy, jeszcze wolniej\n"
    "                         3 albo ultra  najmniejszy plik, najwolniej\n"
    "  -r, --rans             skracaj bajty: mniejszy plik, trochę wolniej\n"
    "  -c, --chunk 4M         największy chunk, 1K-64M (domyślnie 4M, dla ultra 8M)\n"
    "  -p, --package 100M     podziel na paczki najwyżej tej wielkości: wynik.qoc, wynik.001.qoc, ...\n"
    "  -P, --password         zaszyfruj hasłem, program sam o nie zapyta; zapomnianego nie da się odzyskać\n"
    "\n"
    "Każdy chunk sam wybiera jednostkę i filtr. Można mu pomóc albo go zmusić:\n"
    "  -u, --unit 4           podstawowa jednostka w bajtach, 1-255 (domyślnie 1);\n"
    "                         chunk użyje innej tylko wtedy, gdy wyraźnie pomaga\n"
    "  -U, --force-unit 4     dokładnie taka jednostka w każdym chunku\n"
    "  -x, --x86              zawsze filtr dla programów\n"
    "  -d, --delta            zawsze filtr delta, pomaga np. w tabelach\n"
    "  -F, --no-filter        nigdy nie używaj filtra\n"
    "\n"
    "Rozpakowanie:\n"
    "  -f, --file ŚCIEŻKA     wyjmij tylko ten plik lub podfolder (można podać kilka razy)\n"
    "\n"
    "Zawsze:\n"
    "  -t, --tasks 4          liczba wątków (domyślnie wszystkie)\n"
    "  -h, --help             ta pomoc\n";

// Paczki to pocięty plik: archiwum.qoc (główna, z nagłówkiem), archiwum.001.qoc,
// archiwum.002.qoc, ... Sklejone po kolei dają cały plik.
fs::path partName(const fs::path& name, std::size_t number) {
    return name.parent_path() / toPath(std::format("{}.{:03}{}", toText(name.stem()), number, toText(name.extension())));
}

std::size_t writeParts(const fs::path& name, qoc::View data, std::size_t partSize) {
    writeFile(name, data.first(std::min(partSize, data.size())));
    std::size_t number = 0;
    for (std::size_t i = partSize; i < data.size(); i += partSize) writeFile(partName(name, ++number), data.subspan(i, std::min(partSize, data.size() - i)));
    return number + 1;
}

// Dla archiwum.012.qoc zwraca archiwum.qoc, a dla innych nazw to samo.
fs::path mainName(const fs::path& name) {
    const fs::path stem = name.stem();
    const std::string number = toText(stem.extension());  // np. ".012"
    if (number.size() < 4 || !std::all_of(number.begin() + 1, number.end(), [](char c) { return c >= '0' && c <= '9'; })) return name;
    return name.parent_path() / toPath(toText(stem.stem()) + toText(name.extension()));
}

qoc::Bytes readParts(fs::path name) {
    qoc::Bytes data = readFile(name);
    if (const fs::path first = mainName(name); !qoc::hasHeader(data) && !qoc::isEncrypted(data) && first != name) {
        if (!fs::exists(first)) fail("to jest jedna z paczek, a brakuje pliku głównego: " + toText(first));
        name = first;
        data = readFile(name);
    }
    for (std::size_t number = 1; !qoc::isWhole(data); ++number) {
        const fs::path next = partName(name, number);
        if (!fs::exists(next)) fail("plik jest urwany albo brakuje paczki: " + toText(next));
        qoc::append(data, readFile(next));
    }
    return data;
}

std::size_t parseNumber(std::string text, std::size_t min, std::size_t max) {
    const std::string original = text;
    std::size_t scale = 1;
    if (text.ends_with('K')) scale = 1u << 10;
    if (text.ends_with('M')) scale = 1u << 20;
    if (text.ends_with('G')) scale = 1u << 30;
    if (scale > 1) text.pop_back();
    std::size_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value > max / scale || value * scale < min)
        fail(std::format("'{}' powinno być liczbą od {} do {}", original, min, max));
    return value * scale;
}

struct Options {
    enum class Command { Help, Compress, Decompress, List } command = Command::Help;
    std::string input, output;
    qoc::Settings settings;
    bool chunkGiven = false;
    std::size_t partSize = 0;         // 0 = bez paczek
    bool encrypt = false;
    std::vector<std::string> wanted;  // pliki z -f, puste = wszystkie
};

qoc::Level parseLevel(const std::string& text) {
    if (text == "0" || text == "fast") return qoc::Level::Fast;
    if (text == "1" || text == "high") return qoc::Level::High;
    if (text == "2" || text == "max") return qoc::Level::Max;
    if (text == "3" || text == "ultra") return qoc::Level::Ultra;
    fail(std::format("nieznany tryb '{}', możliwe: 0/fast, 1/high, 2/max, 3/ultra", text));
}

Options parseOptions(const std::vector<std::string>& args) {
    Options o;
    qoc::Settings& s = o.settings;
    std::vector<std::string> names;
    bool packing = false;  // czy podano opcję, która ma sens tylko przy pakowaniu
    bool wantsHelp = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string option = args[i];
        if (!option.starts_with('-') || option == "-") {
            names.push_back(option);
            continue;
        }
        // Wartość może stać po spacji albo po znaku równości: --mode max, --mode=max.
        std::string attached;
        const std::size_t equals = option.find('=');
        const bool hasAttached = equals != std::string::npos;
        if (hasAttached) attached = option.substr(equals + 1), option.resize(equals);
        bool usedValue = false;
        auto is = [&](const char* shortName, const char* longName) { return option == shortName || option == longName; };
        auto value = [&] {
            usedValue = true;
            if (hasAttached) return attached;
            if (++i == args.size()) fail("brakuje wartości po " + option);
            return args[i];
        };
        auto setFilter = [&](qoc::Filter filter) {
            if (s.filter && *s.filter != filter) fail("można wybrać tylko jedno z: --x86, --delta, --no-filter");
            s.filter = filter;
        };

        bool general = true;  // opcja, która działa z każdym poleceniem
        if (is("-h", "--help")) wantsHelp = true;
        else if (is("-t", "--tasks")) s.threads = static_cast<unsigned>(parseNumber(value(), 1, 1024));
        else if (is("-f", "--file")) o.wanted.push_back(value());
        else general = false;

        packing = packing || !general;
        if (general) {}
        else if (is("-m", "--mode")) s.level = parseLevel(value());
        else if (is("-r", "--rans")) s.rans = true;
        else if (is("-c", "--chunk")) s.chunk = parseNumber(value(), qoc::minChunk, qoc::maxChunk), o.chunkGiven = true;
        else if (is("-p", "--package")) o.partSize = parseNumber(value(), 1024, std::size_t{1} << 50);
        else if (is("-P", "--password")) o.encrypt = true;
        else if (is("-u", "--unit")) s.unit = parseNumber(value(), 1, qoc::maxUnit);
        else if (is("-U", "--force-unit")) s.unit = parseNumber(value(), 1, qoc::maxUnit), s.forceUnit = true;
        else if (is("-x", "--x86")) setFilter(qoc::Filter::X86);
        else if (is("-d", "--delta")) setFilter(qoc::Filter::Delta);
        else if (is("-F", "--no-filter")) setFilter(qoc::Filter::None);
        else fail("nieznana opcja: " + option);
        if (hasAttached && !usedValue) fail("ta opcja nie przyjmuje wartości: " + option);
    }
    if (wantsHelp || names.empty()) return o;

    auto isCommand = [&](const char* shortName, const char* longName) { return names[0] == shortName || names[0] == longName; };
    if (isCommand("c", "compress")) o.command = Options::Command::Compress;
    else if (isCommand("d", "decompress")) o.command = Options::Command::Decompress;
    else if (isCommand("l", "list")) o.command = Options::Command::List;
    else fail("nieznane polecenie: " + names[0] + " (pomoc: qoc --help)");

    const bool list = o.command == Options::Command::List, compress = o.command == Options::Command::Compress;
    if (names.size() != (list ? 2 : 3)) fail(list ? "podaj jedno archiwum: qoc list ARCHIWUM.qoc" : "podaj dwie nazwy: co i dokąd (pomoc: qoc --help)");
    if (packing && !compress) fail("tryb, chunk, jednostkę, filtr, paczki i hasło ustawia się tylko przy pakowaniu");
    if (!o.wanted.empty() && o.command != Options::Command::Decompress) fail("--file działa tylko przy rozpakowaniu");
    o.input = names[1];
    if (!list) o.output = names[2];
    return o;
}

#ifdef QOC_ENCRYPTION
// Czyta hasło tak, żeby nie było go widać na ekranie. Gdy wejście to nie terminal, czyta jeden wiersz,
// więc hasło można podać ze skryptu. W opcji programu nie wolno, bo zobaczyłyby je inne programy.
bool isTerminal() {
#ifdef _WIN32
    DWORD mode = 0;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
#else
    return isatty(STDIN_FILENO) != 0;
#endif
}
std::string readPassword(const char* question) {
    std::string text;
    text.reserve(1024);  // od razu dużo miejsca, żeby hasło nie zostawiało kopii w pamięci
    if (isTerminal()) std::print(stderr, "{}", question);
#ifdef _WIN32
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(input, &mode)) {
        std::wstring wide(512, L'\0');
        DWORD count = 0;
        SetConsoleMode(input, (mode & ~ENABLE_ECHO_INPUT) | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT);
        const bool ok = ReadConsoleW(input, wide.data(), 511, &count, nullptr);
        SetConsoleMode(input, mode);
        std::println(stderr, "");
        if (!ok) fail("nie mogę odczytać hasła");
        while (count > 0 && (wide[count - 1] == L'\n' || wide[count - 1] == L'\r')) --count;
        text.resize(1023);
        text.resize(static_cast<std::size_t>(WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(count), text.data(), 1023, nullptr, nullptr)));
        crypto_wipe(wide.data(), wide.size() * sizeof(wchar_t));
        return text;
    }
    std::getline(std::cin, text);
#else
    termios old{};
    const bool terminal = isTerminal() && tcgetattr(STDIN_FILENO, &old) == 0;
    if (terminal) {
        termios hidden = old;
        hidden.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden);
    }
    std::getline(std::cin, text);
    if (terminal) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
        std::println(stderr, "");
    }
#endif
    if (text.ends_with('\r')) text.pop_back();
    return text;
}
#endif

// Pyta o hasło do nowego archiwum i szyfruje gotowy plik.
qoc::Bytes lockWithPassword([[maybe_unused]] const qoc::Bytes& file, [[maybe_unused]] unsigned threads) {
#ifdef QOC_ENCRYPTION
    const qoc::Secret password(readPassword("Hasło: "));
    if (password.text.empty()) fail("hasło nie może być puste");
    if (isTerminal()) {
        if (password.text.size() < 12) std::println(stderr, "Uwaga: krótkie hasło łatwo zgadnąć. Lepiej użyć kilku losowych słów.");
        if (qoc::Secret(readPassword("Powtórz hasło: ")).text != password.text) fail("hasła się różnią");
    }
    return qoc::encrypt(file, password, threads);
#else
    fail("ten program zbudowano bez szyfrowania (QOC_ENCRYPTION)");
#endif
}

// Czyta archiwum, a jeśli jest zaszyfrowane, pyta o hasło.
qoc::Bytes readArchive(const fs::path& name, [[maybe_unused]] unsigned threads) {
    qoc::Bytes data = readParts(name);
    if (!qoc::isEncrypted(data)) return data;
#ifdef QOC_ENCRYPTION
    return qoc::orFail(qoc::decrypt(data, qoc::Secret(readPassword("Hasło: ")), threads));
#else
    fail("plik jest zaszyfrowany, a ten program zbudowano bez szyfrowania (QOC_ENCRYPTION)");
#endif
}

void compress(Options o) {
    const fs::path input = toPath(o.input), output = toPath(o.output);
    qoc::Bytes data;
    if (fs::is_directory(input)) {
        // Wynik może leżeć w pakowanym folderze, ale nie może pakować sam siebie.
        const fs::path self = fs::weakly_canonical(output);
        std::size_t skipped = 0;
        data = qoc::packFolder(input, [&](const fs::path& file) { return mainName(fs::weakly_canonical(file)) == self; }, skipped);
        if (skipped > 0) std::println("pominięto dowiązania i pliki specjalne: {}", skipped);
        o.settings.archive = true;
        if (!o.chunkGiven && o.settings.level == qoc::Level::Fast) o.settings.chunk = 8u << 20;  // w folderze podobne pliki leżą daleko od siebie
    } else {
        data = readFile(input);
    }
    qoc::Bytes packed = qoc::encode(data, o.settings);
    if (o.encrypt) packed = lockWithPassword(packed, o.settings.threads);
    std::print("{} -> {} bajtów ({:.2f}%)", data.size(), packed.size(),
               100.0 * static_cast<double>(packed.size()) / static_cast<double>(std::max<std::size_t>(data.size(), 1)));
    if (o.partSize > 0) std::print(", paczek: {}", writeParts(output, packed, o.partSize));
    else writeFile(output, packed);
    std::println("");
}

void decompress(const Options& o) {
    const qoc::Bytes packed = readArchive(toPath(o.input), o.settings.threads);
    const auto file = qoc::orFail(qoc::open(packed));
    if (file.archive) {
        std::println("wypakowano plików: {}", qoc::extract(file, toPath(o.output), o.wanted, o.settings.threads));
    } else {
        if (!o.wanted.empty()) fail("w tym archiwum jest jeden plik, a nie folder, więc --file nie ma tu sensu");
        writeFile(toPath(o.output), qoc::orFail(qoc::decodeRange(file, 0, file.size, o.settings.threads)));
    }
}

void list(const Options& o) {
    const qoc::Bytes packed = readArchive(toPath(o.input), o.settings.threads);
    const auto file = qoc::orFail(qoc::open(packed));
    if (!file.archive) {
        std::println("jeden plik, {} bajtów po rozpakowaniu", file.size);
        return;
    }
    std::size_t files = 0;
    std::uint64_t bytes = 0;
    for (const qoc::Entry& entry : qoc::readList(file)) {
        if (entry.isFolder()) continue;
        std::println("{:>14}  {:%Y-%m-%d %H:%M}  {}", entry.size, std::chrono::sys_seconds(std::chrono::seconds(entry.time)), entry.path);
        ++files;
        bytes += entry.size;
    }
    std::println("{:>14}  plików: {}, w archiwum {} bajtów, daty w UTC", bytes, files, packed.size());
}

int run(const std::vector<std::string>& args) {
    try {
        const Options o = parseOptions(args);
        switch (o.command) {
        case Options::Command::Help: std::print("{}", help); break;
        case Options::Command::Compress: compress(o); break;
        case Options::Command::Decompress: decompress(o); break;
        case Options::Command::List: list(o); break;
        }
        return 0;
    } catch (const std::exception& e) {
        std::println(stderr, "Błąd: {}", e.what());
        return 1;
    }
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        const auto text = std::filesystem::path(argv[i]).u8string();  // z UTF-16 na UTF-8
        args.emplace_back(text.begin(), text.end());
    }
    return run(args);
}
#else
int main(int argc, char** argv) { return run({argv + std::min(argc, 1), argv + argc}); }
#endif
