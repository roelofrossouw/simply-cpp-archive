#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Compound files ([MS-CFB], "OLE2"): the container of the older Office files (.doc, .xls, .ppt) and
// of Outlook's .msg files, a small file system of storages (folders) and streams (files) in one
// file. Read only.
//
//     const sc::archive::compound_file doc{"letter.doc"};
//     if (doc.contains("WordDocument")) parse(doc.read("WordDocument"), doc.read("1Table"));
//     for (const auto &path: doc.streams()) path; // "__attach_version1.0_#00000000/__substg1.0_3701000D"
namespace sc::archive {
    // Whether bytes start a compound file (D0 CF 11 E0 A1 B1 1A E1).
    [[nodiscard]] bool is_compound(std::string_view bytes);

    // A compound file's storages and streams by path: names joined with '/', from the root storage
    // (which isn't named). Names are matched as the format says, case aside. Copies share nothing;
    // one may be used from several threads.
    class compound_file {
    public:
        // Reads a compound file; throws std::runtime_error when it isn't one, or it's cut short.
        explicit compound_file(const std::filesystem::path &file);

        // The same, for one held in memory.
        static compound_file from_bytes(std::string bytes);

        // Every stream's path, storages' streams after their own storage's name, in no set order.
        [[nodiscard]] std::vector<std::string> streams() const;

        // Whether there's a stream at path.
        [[nodiscard]] bool contains(std::string_view path) const;

        // A stream's bytes; throws std::out_of_range when there's no stream at path, and
        // std::runtime_error when the file is cut short.
        [[nodiscard]] std::string read(std::string_view path) const;

    private:
        struct entry {
            std::string name;
            unsigned type = 0; // 1 storage, 2 stream, 5 root
            std::uint32_t left = 0xFFFFFFFF, right = 0xFFFFFFFF, child = 0xFFFFFFFF, start = 0xFFFFFFFE;
            std::uint64_t size = 0;
        };

        compound_file() = default;
        void load();
        [[nodiscard]] std::size_t offset(std::uint32_t sector) const;
        [[nodiscard]] std::string chain(std::uint32_t sector, std::uint64_t size, bool sized) const;
        [[nodiscard]] std::vector<std::uint32_t> children(std::uint32_t index) const;
        [[nodiscard]] std::uint32_t find(std::string_view path) const;

        std::string bytes_;
        std::size_t sector_size_ = 512, mini_size_ = 64;
        std::uint64_t mini_cutoff_ = 4096;
        std::vector<std::uint32_t> fat_, mini_fat_;
        std::vector<entry> entries_;
        std::string mini_stream_;
    };
}
