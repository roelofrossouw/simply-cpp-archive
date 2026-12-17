// Compound files: two Word documents textutil wrote (resource/small.doc, whose streams sit in the
// mini stream, and resource/large.doc, whose WordDocument stream has sectors of its own), read from a
// file and from memory: their streams, a path's case, a storage's stream by path, and errors.
#include <sc/archive/archive_compound.h>
#include <sc_test.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {
    const fs::path resource{SC_ARCHIVE_TEST_RESOURCE};

    std::string bytes_of(const fs::path &file) {
        std::ifstream in{file, std::ios::binary};
        std::ostringstream out;
        out << in.rdbuf();
        return out.str();
    }

    bool has(const std::vector<std::string> &names, const std::string &name) { return std::ranges::find(names, name) != names.end(); }
}

int main() {
    SECTION("is_compound(): by the first bytes");
    {
        CHECK(sc::archive::is_compound(bytes_of(resource / "small.doc")));
        CHECK(!sc::archive::is_compound("PK\x03\x04 not one"));
        CHECK(!sc::archive::is_compound(""));
    }

    SECTION("A small file: its streams, read from the mini stream");
    {
        const sc::archive::compound_file doc{resource / "small.doc"};
        const auto streams = doc.streams();
        CHECK(has(streams, "WordDocument"));
        CHECK(doc.contains("WordDocument"));
        CHECK(doc.contains("worddocument")); // names are matched case aside
        CHECK(!doc.contains("NoSuchStream"));
        const auto word = doc.read("WordDocument");
        CHECK(word.size() > 0x200);
        CHECK_EQ(static_cast<unsigned char>(word[0]), 0xEC); // the FIB's wIdent, 0xA5EC
        CHECK_EQ(static_cast<unsigned char>(word[1]), 0xA5);
        const bool table = doc.contains("1Table") || doc.contains("0Table");
        CHECK(table);
        CHECK_THROWS_AS((void) doc.read("NoSuchStream"), std::out_of_range);
    }

    SECTION("A larger file from memory: a stream in sectors of its own, and its text");
    {
        const auto doc = sc::archive::compound_file::from_bytes(bytes_of(resource / "large.doc"));
        const auto word = doc.read("WordDocument");
        CHECK(word.size() >= 4096); // past the mini stream's cutoff
        const auto utf16 = [](const std::string &text) {
            std::string out;
            for (const char c: text) out += std::string{c, '\0'};
            return out;
        };
        CHECK(word.find(utf16("Risk Survey Report")) != std::string::npos); // textutil writes UTF-16LE
        CHECK(word.find(utf16("The end.")) != std::string::npos);           // in the stream's last sectors
    }

    SECTION("Storages: an Outlook message's (sc-mime's make_msg.py wrote it), a stream by its path");
    {
        const sc::archive::compound_file msg{resource / "storages.msg"};
        const auto streams = msg.streams();
        CHECK(has(streams, "__properties_version1.0"));
        CHECK(has(streams, "__attach_version1.0_#00000000/__properties_version1.0"));
        CHECK(msg.contains("__attach_version1.0_#00000000/__properties_version1.0"));
        CHECK(msg.contains("__ATTACH_version1.0_#00000000/__properties_version1.0")); // case aside
        CHECK(!msg.contains("__attach_version1.0_#00000000")); // a storage, not a stream
        CHECK(!msg.contains("__properties_version1.0/x"));    // a stream holds nothing
        // The 5000-byte attachment, in sectors of its own, beside the small ones in the mini stream
        bool large = false;
        for (const auto &path: streams)
            if (path.find("__substg1.0_37010102") != std::string::npos && msg.read(path).size() == 5000) large = true;
        CHECK(large);
        const sc::archive::compound_file doc{resource / "small.doc"};
        CHECK(!doc.contains("WordDocument/x"));
    }

    SECTION("Errors: not a compound file, cut short");
    {
        CHECK_THROWS_AS((void) sc::archive::compound_file::from_bytes("not a compound file at all"), std::runtime_error);
        auto cut = bytes_of(resource / "large.doc");
        cut.resize(1024);
        CHECK_THROWS_AS((void) sc::archive::compound_file::from_bytes(cut), std::runtime_error);
        CHECK_THROWS_AS((void) sc::archive::compound_file{resource / "missing.doc"}, std::runtime_error);
    }

    TEST_SUMMARY();
}
