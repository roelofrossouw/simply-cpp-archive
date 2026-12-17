// Compound files ([MS-CFB]): the header, the FAT (its sectors listed in the header and the DIFAT
// chain), the directory (a red-black tree of entries per storage, walked as a plain tree), the mini
// stream for streams smaller than the cutoff.

#include <sc/archive/archive_compound.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace sc::archive {
    namespace {
        constexpr std::array<unsigned char, 8> magic{0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
        constexpr std::uint32_t end_of_chain = 0xFFFFFFFE, free_sector = 0xFFFFFFFF, no_stream = 0xFFFFFFFF;

        std::uint16_t u16(const std::string_view bytes, const std::size_t at) {
            if (at + 2 > bytes.size()) throw std::runtime_error("sc::archive: the compound file is cut short");
            return static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[at]) | static_cast<unsigned char>(bytes[at + 1]) << 8);
        }

        std::uint32_t u32(const std::string_view bytes, const std::size_t at) {
            if (at + 4 > bytes.size()) throw std::runtime_error("sc::archive: the compound file is cut short");
            std::uint32_t value = 0;
            for (int i = 3; i >= 0; --i) value = value << 8 | static_cast<unsigned char>(bytes[at + i]);
            return value;
        }

        // A directory entry's name (UTF-16LE): as UTF-8, a character outside the BMP's first page kept
        // as its UTF-8 bytes
        std::string name_of(const std::string_view bytes) {
            std::string out;
            for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
                const std::uint32_t c = u16(bytes, i);
                if (c == 0) break;
                if (c < 0x80) {
                    out += static_cast<char>(c);
                } else if (c < 0x800) {
                    out += static_cast<char>(0xC0 | c >> 6);
                    out += static_cast<char>(0x80 | (c & 0x3F));
                } else {
                    out += static_cast<char>(0xE0 | c >> 12);
                    out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
                    out += static_cast<char>(0x80 | (c & 0x3F));
                }
            }
            return out;
        }

        bool same_name(const std::string_view a, const std::string_view b) {
            return a.size() == b.size() && std::ranges::equal(a, b, [](const unsigned char x, const unsigned char y) {
                       return std::toupper(x) == std::toupper(y);
                   });
        }
    }

    bool is_compound(const std::string_view bytes) {
        return bytes.size() >= magic.size() && std::equal(magic.begin(), magic.end(), reinterpret_cast<const unsigned char *>(bytes.data()));
    }

    compound_file::compound_file(const std::filesystem::path &file) {
        std::ifstream in{file, std::ios::binary};
        if (!in) throw std::runtime_error("sc::archive: can't read " + file.string());
        std::ostringstream bytes;
        bytes << in.rdbuf();
        bytes_ = std::move(bytes).str();
        load();
    }

    compound_file compound_file::from_bytes(std::string bytes) {
        compound_file out;
        out.bytes_ = std::move(bytes);
        out.load();
        return out;
    }

    void compound_file::load() {
        const std::string_view bytes = bytes_;
        if (bytes.size() < 512 || !is_compound(bytes)) throw std::runtime_error("sc::archive: not a compound file");
        const auto shift = u16(bytes, 0x1E), mini_shift = u16(bytes, 0x20);
        if (shift != 9 && shift != 12) throw std::runtime_error("sc::archive: the compound file's sector size isn't 512 or 4096");
        if (mini_shift > 12) throw std::runtime_error("sc::archive: the compound file's mini sector size is wrong");
        sector_size_ = std::size_t{1} << shift;
        mini_size_ = std::size_t{1} << mini_shift;
        mini_cutoff_ = u32(bytes, 0x38);

        // The FAT's sectors: 109 in the header, the rest in the DIFAT chain
        std::vector<std::uint32_t> fat_sectors;
        for (std::size_t i = 0; i < 109; ++i) {
            const auto sector = u32(bytes, 0x4C + i * 4);
            if (sector != free_sector) fat_sectors.push_back(sector);
        }
        auto difat = u32(bytes, 0x44);
        for (std::size_t guard = 0; difat != end_of_chain && difat != free_sector && guard < 100000; ++guard) {
            const auto at = offset(difat);
            const auto per = sector_size_ / 4 - 1;
            for (std::size_t i = 0; i < per; ++i) {
                const auto sector = u32(bytes, at + i * 4);
                if (sector != free_sector) fat_sectors.push_back(sector);
            }
            difat = u32(bytes, at + per * 4);
        }
        for (const auto sector: fat_sectors) {
            const auto at = offset(sector);
            for (std::size_t i = 0; i < sector_size_ / 4; ++i) fat_.push_back(u32(bytes, at + i * 4));
        }

        const auto directory = chain(u32(bytes, 0x30), 0, false);
        for (std::size_t at = 0; at + 128 <= directory.size(); at += 128) {
            entry each;
            const auto name_bytes = std::min<std::size_t>(u16(directory, at + 0x40), 64);
            each.name = name_of(std::string_view{directory}.substr(at, name_bytes));
            each.type = static_cast<unsigned char>(directory[at + 0x42]);
            each.left = u32(directory, at + 0x44);
            each.right = u32(directory, at + 0x48);
            each.child = u32(directory, at + 0x4C);
            each.start = u32(directory, at + 0x74);
            each.size = static_cast<std::uint64_t>(u32(directory, at + 0x78)) | static_cast<std::uint64_t>(u32(directory, at + 0x7C)) << 32;
            if (sector_size_ == 512) each.size &= 0xFFFFFFFF; // version 3: the high half may be junk
            entries_.push_back(std::move(each));
        }
        if (entries_.empty() || entries_[0].type != 5) throw std::runtime_error("sc::archive: the compound file has no root storage");
        mini_stream_ = chain(entries_[0].start, entries_[0].size, true);
        const auto mini_fat_bytes = chain(u32(bytes, 0x3C), 0, false);
        for (std::size_t at = 0; at + 4 <= mini_fat_bytes.size(); at += 4) mini_fat_.push_back(u32(mini_fat_bytes, at));
    }

    std::size_t compound_file::offset(const std::uint32_t sector) const {
        const auto at = (static_cast<std::size_t>(sector) + 1) * sector_size_;
        if (at + sector_size_ > bytes_.size()) throw std::runtime_error("sc::archive: the compound file is cut short");
        return at;
    }

    std::string compound_file::chain(std::uint32_t sector, const std::uint64_t size, const bool sized) const {
        std::string out;
        for (std::size_t guard = 0; sector != end_of_chain && sector != free_sector && guard < fat_.size() + 1; ++guard) {
            if (sized && out.size() >= size) break;
            out.append(std::string_view{bytes_}.substr(offset(sector), sector_size_));
            sector = sector < fat_.size() ? fat_[sector] : end_of_chain;
        }
        if (sized) out.resize(std::min<std::size_t>(out.size(), size));
        return out;
    }

    std::vector<std::uint32_t> compound_file::children(const std::uint32_t index) const {
        std::vector<std::uint32_t> out;
        std::vector<std::uint32_t> pending{entries_.at(index).child};
        for (std::size_t guard = 0; !pending.empty() && guard < entries_.size() * 2 + 16; ++guard) {
            const auto at = pending.back();
            pending.pop_back();
            if (at == no_stream || at >= entries_.size() || std::ranges::find(out, at) != out.end()) continue;
            out.push_back(at);
            pending.push_back(entries_[at].left);
            pending.push_back(entries_[at].right);
        }
        return out;
    }

    std::uint32_t compound_file::find(const std::string_view path) const {
        std::uint32_t at = 0;
        std::size_t from = 0;
        while (from <= path.size()) {
            const auto slash = path.find('/', from);
            const auto name = path.substr(from, slash == std::string_view::npos ? std::string_view::npos : slash - from);
            std::uint32_t found = no_stream;
            for (const auto child: children(at))
                if (same_name(entries_[child].name, name)) {
                    found = child;
                    break;
                }
            if (found == no_stream) return no_stream;
            at = found;
            if (slash == std::string_view::npos) return at;
            if (entries_[at].type != 1) return no_stream;
            from = slash + 1;
        }
        return no_stream;
    }

    std::vector<std::string> compound_file::streams() const {
        std::vector<std::string> out;
        std::vector<std::pair<std::uint32_t, std::string>> pending{{0, ""}};
        for (std::size_t guard = 0; !pending.empty() && guard < entries_.size() + 16; ++guard) {
            const auto [storage, prefix] = pending.back();
            pending.pop_back();
            for (const auto child: children(storage)) {
                const auto path = prefix + entries_[child].name;
                if (entries_[child].type == 2) out.push_back(path);
                else if (entries_[child].type == 1) pending.emplace_back(child, path + "/");
            }
        }
        return out;
    }

    bool compound_file::contains(const std::string_view path) const {
        const auto at = find(path);
        return at != no_stream && entries_[at].type == 2;
    }

    std::string compound_file::read(const std::string_view path) const {
        const auto at = find(path);
        if (at == no_stream || entries_[at].type != 2) throw std::out_of_range("sc::archive: no stream " + std::string{path});
        const auto &each = entries_[at];
        if (each.size < mini_cutoff_) {
            std::string out;
            auto sector = each.start;
            for (std::size_t guard = 0; out.size() < each.size && sector != end_of_chain && guard < mini_fat_.size() + 1; ++guard) {
                const auto from = static_cast<std::size_t>(sector) * mini_size_;
                if (from + mini_size_ > mini_stream_.size()) throw std::runtime_error("sc::archive: the compound file's mini stream is cut short");
                out.append(mini_stream_, from, mini_size_);
                sector = sector < mini_fat_.size() ? mini_fat_[sector] : end_of_chain;
            }
            out.resize(std::min<std::size_t>(out.size(), each.size));
            return out;
        }
        return chain(each.start, each.size, true);
    }
}
