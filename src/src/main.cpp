// The qoc program. All file names inside are UTF-8 text, also on Windows.

#include <qoc/qoc_disk.hpp>
#ifdef QOC_ENCRYPTION
#include <qoc/qoc_crypt.hpp>
#ifndef _WIN32
#include <termios.h>
#endif
#endif

#include <charconv>
#include <cstdio>
#include <iostream>
#include <memory>
#include <optional>
#include <print>

using qoc::fail, qoc::toPath, qoc::toText;
namespace fs = std::filesystem;

constexpr const char* help =
    "qoc compress   FILE_OR_FOLDER RESULT.qoc [options]  pack     (short: c)\n"
    "qoc decompress ARCHIVE.qoc RESULT [-t N]            unpack   (short: d)\n"
    "qoc decompress ARCHIVE.qoc FOLDER -f PATH           extract one file from a folder\n"
    "qoc list       ARCHIVE.qoc                          show what is inside (short: l)\n"
    "\n"
    "Packing:\n"
    "  -m, --mode MODE        0 or fast    quick (default)\n"
    "                         1 or high    smaller file, slower\n"
    "                         2 or max     even smaller, even slower\n"
    "                         3 or ultra   smallest file, slowest\n"
    "  -c, --chunk 4M         largest chunk, 1K-64M (default 4M, for ultra 8M)\n"
    "  -s, --single           pack every file of a folder on its own: the result is larger,\n"
    "                         but one file can be extracted in a moment\n"
    "  -b, --block 256M       how much data to pack together, 1M-256M; a smaller block needs less memory,\n"
    "                         also for unpacking, but the result is larger\n"
    "  -p, --package 100M     split into packages of at most this size: result.qoc, result.001.qoc, ...\n"
    "  -P, --password         encrypt with a password, the program asks for it; a forgotten one cannot be recovered\n"
    "\n"
    "Every chunk chooses its unit and filter by itself. You can help or force it:\n"
    "  -u, --unit 4           default unit in bytes, 1-255 (normally 1);\n"
    "                         a chunk uses another one only if it clearly helps\n"
    "  -U, --force-unit 4     exactly this unit in every chunk\n"
    "  -x, --x86              always the filter for x86 programs\n"
    "  -a, --arm              always the filter for 64-bit ARM programs\n"
    "  -d, --delta            always the delta filter, helps with tables for example\n"
    "  -F, --no-filter        never use a filter\n"
    "\n"
    "Unpacking:\n"
    "  -f, --file PATH        extract only this file or subfolder (may be given several times)\n"
    "\n"
    "Always:\n"
    "  -t, --tasks 4          number of threads (default: all)\n"
    "  -h, --help             this help\n";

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
        fail(std::format("'{}' should be a number from {} to {}", original, min, max));
    return value * scale;
}

struct Options {
    enum class Command { Help, Compress, Decompress, List } command = Command::Help;
    std::string input, output;
    qoc::Settings settings;
    bool chunkGiven = false;
    bool single = false;              // every file of a folder on its own
    std::size_t partSize = 0;         // 0 = no packages
    bool encrypt = false;
    std::vector<std::string> wanted;  // files given with -f, empty = all
};

qoc::Level parseLevel(const std::string& text) {
    if (text == "0" || text == "fast") return qoc::Level::Fast;
    if (text == "1" || text == "high") return qoc::Level::High;
    if (text == "2" || text == "max") return qoc::Level::Max;
    if (text == "3" || text == "ultra") return qoc::Level::Ultra;
    fail(std::format("unknown mode '{}', possible: 0/fast, 1/high, 2/max, 3/ultra", text));
}

Options parseOptions(const std::vector<std::string>& args) {
    Options o;
    qoc::Settings& s = o.settings;
    std::vector<std::string> names;
    bool packing = false;  // was an option given that only makes sense for packing?
    bool wantsHelp = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string option = args[i];
        if (!option.starts_with('-') || option == "-") {
            names.push_back(option);
            continue;
        }
        // The value may follow after a space or an equals sign: --mode max, --mode=max.
        std::string attached;
        const std::size_t equals = option.find('=');
        const bool hasAttached = equals != std::string::npos;
        if (hasAttached) attached = option.substr(equals + 1), option.resize(equals);
        bool usedValue = false;
        auto is = [&](const char* shortName, const char* longName) { return option == shortName || option == longName; };
        auto value = [&] {
            usedValue = true;
            if (hasAttached) return attached;
            if (++i == args.size()) fail("missing value after " + option);
            return args[i];
        };
        auto setFilter = [&](qoc::Filter filter) {
            if (s.filter && *s.filter != filter) fail("only one of these can be chosen: --x86, --arm, --delta, --no-filter");
            s.filter = filter;
        };

        bool general = true;  // an option that works with every command
        if (is("-h", "--help")) wantsHelp = true;
        else if (is("-t", "--tasks")) s.threads = static_cast<unsigned>(parseNumber(value(), 1, 1024));
        else if (is("-f", "--file")) o.wanted.push_back(value());
        else general = false;

        packing = packing || !general;
        if (general) {}
        else if (is("-m", "--mode")) s.level = parseLevel(value());
        else if (is("-s", "--single")) o.single = true;
        else if (is("-c", "--chunk")) s.chunk = parseNumber(value(), qoc::minChunk, qoc::maxChunk), o.chunkGiven = true;
        else if (is("-b", "--block")) s.block = parseNumber(value(), 1 << 20, qoc::maxBlock);
        else if (is("-p", "--package")) o.partSize = parseNumber(value(), 1024, std::size_t{1} << 50);
        else if (is("-P", "--password")) o.encrypt = true;
        else if (is("-u", "--unit")) s.unit = parseNumber(value(), 1, qoc::maxUnit);
        else if (is("-U", "--force-unit")) s.unit = parseNumber(value(), 1, qoc::maxUnit), s.forceUnit = true;
        else if (is("-x", "--x86")) setFilter(qoc::Filter::X86);
        else if (is("-a", "--arm")) setFilter(qoc::Filter::Arm64);
        else if (is("-d", "--delta")) setFilter(qoc::Filter::Delta);
        else if (is("-F", "--no-filter")) setFilter(qoc::Filter::None);
        else fail("unknown option: " + option);
        if (hasAttached && !usedValue) fail("this option takes no value: " + option);
    }
    if (wantsHelp || names.empty()) return o;

    auto isCommand = [&](const char* shortName, const char* longName) { return names[0] == shortName || names[0] == longName; };
    if (isCommand("c", "compress")) o.command = Options::Command::Compress;
    else if (isCommand("d", "decompress")) o.command = Options::Command::Decompress;
    else if (isCommand("l", "list")) o.command = Options::Command::List;
    else fail("unknown command: " + names[0] + " (help: qoc --help)");

    const bool list = o.command == Options::Command::List, compress = o.command == Options::Command::Compress;
    if (names.size() != (list ? 2 : 3)) fail(list ? "give one archive: qoc list ARCHIVE.qoc" : "give two names: what and where to (help: qoc --help)");
    if (packing && !compress) fail("mode, chunk, block, unit, filter, --single, packages and password can only be set when packing");
    if (!o.wanted.empty() && o.command != Options::Command::Decompress) fail("--file only works when unpacking");
    o.input = names[1];
    if (!list) o.output = names[2];
    return o;
}

#ifdef QOC_ENCRYPTION
// Reads a password so that it does not show on the screen. If the input is not a terminal, it reads one line,
// so a script can supply the password. An option is not allowed, because other programs could see it.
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
    text.reserve(1024);  // plenty of room right away, so that the password leaves no copies in memory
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
        if (!ok) fail("cannot read the password");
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

// The file being read must not be the one being written.
void mustDiffer(const fs::path& input, const fs::path& output) {
    std::error_code ignored;
    if (fs::equivalent(input, output, ignored)) fail("the result would overwrite its own source: " + toText(output));
}

#ifdef QOC_ENCRYPTION
// Asks for a password for a new archive.
std::string newPassword() {
    const qoc::Secret password(readPassword("Password: "));
    if (password.text.empty()) fail("the password must not be empty");
    if (isTerminal()) {
        if (password.text.size() < 12) std::println(stderr, "Warning: a short password is easy to guess. A few random words are better.");
        if (qoc::Secret(readPassword("Repeat the password: ")).text != password.text) fail("the passwords differ");
    }
    return password.text;
}
#endif

void compress(Options o) {
    const fs::path input = toPath(o.input), output = toPath(o.output);
    qoc::FolderData folder;
    std::optional<qoc::DiskSource> file;
    std::uint64_t size = 0;
    if (fs::is_directory(input)) {
        // The result may lie in the folder being packed, but must not pack itself.
        const fs::path self = fs::weakly_canonical(output);
        folder = qoc::scanFolder(input, [&](const fs::path& name) {  // the names first, because the exact place takes the system long to find
            return qoc::mainName(name).filename() == self.filename() && qoc::mainName(fs::weakly_canonical(name)) == self;
        });
        if (folder.skipped > 0) std::println("skipped links and special files: {}", folder.skipped);
        size = folder.size;
        o.settings.archive = true;
        if (o.single) o.settings.files = folder.starts();
        if (!o.chunkGiven && !o.single && o.settings.level == qoc::Level::Fast) o.settings.chunk = 8u << 20;  // similar files in a folder lie far apart
    } else {
        if (o.single) fail("--single only makes sense for a folder");
        mustDiffer(input, output);
        file.emplace(input);
        size = fs::file_size(input);
    }

    std::unique_ptr<qoc::Sink> locked;
#ifdef QOC_ENCRYPTION
    std::optional<qoc::Secret> password;
    if (o.encrypt) password.emplace(newPassword());
#else
    if (o.encrypt) fail("this program was built without encryption (QOC_ENCRYPTION)");
#endif
    qoc::DiskSink disk(output, o.partSize);
#ifdef QOC_ENCRYPTION
    if (password) locked = std::make_unique<qoc::EncryptedSink>(disk, *password, o.settings.threads);
#endif
    qoc::Sink& sink = locked ? *locked : disk;
    qoc::Bytes data;  // the current block
    qoc::encode(size, [&](std::uint64_t place, std::size_t length) -> qoc::View {
        data.resize(length);
        if (file) file->read(place, data);
        else folder.read(place, data, o.settings.threads);
        return data;
    }, o.settings, [&](qoc::View part) { sink.write(part); });
    sink.finish();

    std::print("{} -> {} bytes ({:.2f}%)", size, sink.written(), 100.0 * static_cast<double>(sink.written()) / static_cast<double>(std::max<std::uint64_t>(size, 1)));
    if (o.partSize > 0) std::print(", packages: {}", disk.parts());
    std::println("");
}

// An archive opened for reading. If it is encrypted, asks for the password.
class Archive {
public:
    explicit Archive(const fs::path& given, [[maybe_unused]] unsigned threads) {
        fs::path name = given;
        disk_ = std::make_unique<qoc::DiskSource>(name);
        const auto start = [&] { return disk_->read(0, static_cast<std::size_t>(std::min<std::uint64_t>(fs::file_size(name), qoc::encryptedHeaderSize))); };
        qoc::Bytes header = start();
        // Somebody may point at one of the later packages.
        if (const fs::path first = qoc::mainName(name); first != name && !qoc::openHeader(header) && !qoc::isEncrypted(header)) {
            if (!fs::exists(first)) fail("this is one of the packages, but the main file is missing: " + toText(first));
            name = first;
            disk_ = std::make_unique<qoc::DiskSource>(name);
            header = start();
        }
        source_ = disk_.get();
        if (qoc::isEncrypted(header)) {
#ifdef QOC_ENCRYPTION
            unlocked_ = std::make_unique<qoc::DecryptedSource>(*disk_, qoc::Secret(readPassword("Password: ")), threads);
            source_ = unlocked_.get();
#else
            fail("the file is encrypted, but this program was built without encryption (QOC_ENCRYPTION)");
#endif
        }
        packed.emplace(*source_);
    }
    std::optional<qoc::DiskFile> packed;

private:
    std::unique_ptr<qoc::Source> disk_, unlocked_;
    qoc::Source* source_ = nullptr;
};

void decompress(const Options& o) {
    const fs::path input = toPath(o.input), output = toPath(o.output);
    const Archive archive(input, o.settings.threads);
    const qoc::File& file = archive.packed->file();
    if (file.archive) {
        std::println("files extracted: {}", qoc::extract(*archive.packed, output, o.wanted, o.settings.threads));
        return;
    }
    if (!o.wanted.empty()) fail("this archive holds one file and not a folder, so --file makes no sense here");
    mustDiffer(input, output);
    std::optional<qoc::DiskSink> sink;  // created only when the first window has been unpacked without errors
    const qoc::Window all[] = {{0, file.size}};
    for (const qoc::Window& window : qoc::chooseWindows(file, all)) {
        const qoc::Bytes data = archive.packed->unpack(window.begin, window.end - window.begin, o.settings.threads);
        if (!sink) sink.emplace(output);
        sink->write(data);
    }
    if (!sink) sink.emplace(output);
    sink->finish();
}

void list(const Options& o) {
    const Archive archive(toPath(o.input), o.settings.threads);
    if (!archive.packed->file().archive) {
        std::println("one file, {} bytes after unpacking", archive.packed->file().size);
        return;
    }
    std::size_t files = 0;
    std::uint64_t bytes = 0;
    for (const qoc::Entry& entry : qoc::readList(*archive.packed)) {
        if (entry.isFolder()) continue;
        std::println("{:>14}  {:%Y-%m-%d %H:%M}  {}", entry.size, std::chrono::sys_seconds(std::chrono::seconds(entry.time)), entry.path);
        ++files;
        bytes += entry.size;
    }
    std::println("{:>14}  files: {}, {} bytes in the archive, dates in UTC", bytes, files, archive.packed->packedSize());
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
        std::println(stderr, "Error: {}", e.what());
        return 1;
    }
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        const auto text = std::filesystem::path(argv[i]).u8string();  // from UTF-16 to UTF-8
        args.emplace_back(text.begin(), text.end());
    }
    return run(args);
}
#else
int main(int argc, char** argv) { return run({argv + std::min(argc, 1), argv + argc}); }
#endif
