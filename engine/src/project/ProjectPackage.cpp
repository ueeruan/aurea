// =============================================================================
//  Aurea / project / ProjectPackage.cpp — ver ProjectPackage.hpp.
//
//  ZIP mínimo, só "stored" (método 0): cabeçalho local com CRC/tamanho
//  corrigidos depois do dado (seek para trás), diretório central e EOCD.
//  Sem ZIP64: um pacote passa de 4 GiB → erro claro, nunca um arquivo que
//  outro descompactador leria errado.
// =============================================================================
#include "aurea/project/ProjectPackage.hpp"

#include "aurea/project/FileIO.hpp"
#include "aurea/media/ImageSequence.hpp"
#include "aurea/platform/AddressSpace.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/Presets.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/scene3d/Shape3D.hpp"
#include "aurea/scene3d/Text3D.hpp"
#include "aurea/scene3d/Image3D.hpp"
#include "aurea/scene3d/Terrain.hpp"
#include "ufbx.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <string_view>

namespace aurea::package {
namespace {

namespace fs = std::filesystem;

constexpr u64 kZipLimit = 0xFFFFFFFFull;
constexpr u32 kSigLocal = 0x04034b50u;
constexpr u32 kSigCentral = 0x02014b50u;
constexpr u32 kSigEnd = 0x06054b50u;
constexpr u16 kFlagUtf8 = 0x0800;
constexpr usize kCopyChunk = 1u << 20;
std::mutex packageWriteMutex;

const std::array<u32, 256>& crc_table() {
    static const std::array<u32, 256> table = [] {
        std::array<u32, 256> t{};
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    return table;
}

u32 crc_update(u32 crc, const u8* data, usize n) {
    const auto& t = crc_table();
    crc = ~crc;
    for (usize i = 0; i < n; ++i) crc = t[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

bool seek(std::FILE* f, u64 pos) {
#if defined(_WIN32)
    return _fseeki64(f, static_cast<long long>(pos), SEEK_SET) == 0;
#else
    // armeabi-v7a: off_t de 32 bits. Um pacote acima de 2 GB falha aqui em vez
    // de o cast truncar e ler/escrever no deslocamento errado.
    if (!address_space::file_offset_fits(pos, static_cast<u32>(sizeof(off_t) * 8))) return false;
    return fseeko(f, static_cast<off_t>(pos), SEEK_SET) == 0;
#endif
}
bool seek_end(std::FILE* f) {
#if defined(_WIN32)
    return _fseeki64(f, 0, SEEK_END) == 0;
#else
    return fseeko(f, 0, SEEK_END) == 0;
#endif
}
u64 tell(std::FILE* f) {
#if defined(_WIN32)
    const long long p = _ftelli64(f);
#else
    const off_t p = ftello(f);
#endif
    return p < 0 ? 0 : static_cast<u64>(p);
}

struct File {
    std::FILE* f = nullptr;
    explicit File(std::FILE* file) : f(file) {}
    ~File() { if (f) std::fclose(f); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    std::FILE* release() { std::FILE* r = f; f = nullptr; return r; }
};

void put16(std::vector<u8>& b, u32 v) { b.push_back(static_cast<u8>(v)); b.push_back(static_cast<u8>(v >> 8)); }
void put32(std::vector<u8>& b, u32 v) { put16(b, v & 0xFFFFu); put16(b, v >> 16); }
u16 get16(const u8* p) { return static_cast<u16>(p[0] | (p[1] << 8)); }
u32 get32(const u8* p) { return static_cast<u32>(get16(p)) | (static_cast<u32>(get16(p + 2)) << 16); }

std::string escape(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default: o += c;
        }
    }
    return o;
}

std::string unescape(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (usize i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) { o += s[i]; continue; }
        const char n = s[++i];
        o += n == 'n' ? '\n' : n == 'r' ? '\r' : n == 't' ? '\t' : n;
    }
    return o;
}

std::string utf8_of(const fs::path& p) {
    const auto s = p.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

bool valid_utf8_path(std::string_view name) noexcept {
    for (usize i = 0; i < name.size();) {
        const auto lead = static_cast<u8>(name[i++]);
        if (lead < 0x80) continue;
        if (lead < 0xC2 || lead > 0xF4) return false;
        const usize remaining = lead < 0xE0 ? 1 : lead < 0xF0 ? 2 : 3;
        if (remaining > name.size() - i) return false;
        const auto next = static_cast<u8>(name[i]);
        if ((lead == 0xE0 && next < 0xA0) || (lead == 0xED && next >= 0xA0)
            || (lead == 0xF0 && next < 0x90) || (lead == 0xF4 && next >= 0x90)) return false;
        for (usize j = 0; j < remaining; ++j)
            if ((static_cast<u8>(name[i++]) & 0xC0) != 0x80) return false;
    }
    return true;
}

/// Nome de arquivo seguro para a entrada e para o disco: só o último pedaço,
/// sem separador, controle, `:` ou ponto na frente; até 100 bytes (a extensão
/// fica — o decodificador escolhe o demuxer por ela).
std::string safe_file_name(std::string name) {
    const usize slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name = name.substr(slash + 1);
    for (char& c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
    }
    while (!name.empty() && (name.front() == '.' || name.front() == ' ')) name.erase(name.begin());
    if (name.size() > 100) {
        const usize dot = name.find_last_of('.');
        const std::string ext = dot != std::string::npos && name.size() - dot <= 10 ? name.substr(dot) : std::string{};
        usize keep = 100 - ext.size();
        while (keep > 0 && (static_cast<unsigned char>(name[keep]) & 0xC0) == 0x80) --keep;   // não parte UTF-8
        name = name.substr(0, keep) + ext;
    }
    return name.empty() ? std::string("media") : name;
}

bool packable(AssetKind k) {
    switch (k) {
        case AssetKind::Video: case AssetKind::Audio: case AssetKind::Image: case AssetKind::Font:
        case AssetKind::Model3D: case AssetKind::Environment: case AssetKind::Lut: case AssetKind::Shape:
            return true;
        default:
            return false;
    }
}

Status load_project(Project& p, const std::string& path) {
    LoadOptions o;
    o.lazyAssets = true;
    o.tolerateCorruptSections = false;
    LoadReport report;
    const Status s = ProjectSerializer::load(p, path, o, &report, nullptr);
    if (!s.ok()) return s;
    if (report.partial) return Status{Errc::CorruptData, "secoes faltando"};
    return OkStatus;
}

// --- Escrita -------------------------------------------------------------------

struct CentralEntry {
    std::string name;
    u32 crc = 0;
    u32 size = 0;
    u32 offset = 0;
};

class ZipWriter {
public:
    explicit ZipWriter(std::FILE* f) : f_(f) {}

    /// Uma entrada inteira a partir de uma fonte que entrega pedaços.
    template <class Reader>
    Status add(const std::string& name, Reader&& read) {
        const u64 start = tell(f_);
        if (start > kZipLimit) return Status{Errc::NotSupported, "pacote maior que 4 GB"};
        std::vector<u8> h;
        put32(h, kSigLocal); put16(h, 20); put16(h, kFlagUtf8); put16(h, 0);
        put16(h, 0); put16(h, 0x21);                 // hora 00:00, data 1980-01-01
        put32(h, 0); put32(h, 0); put32(h, 0);        // crc / tamanhos: corrigidos no fim
        put16(h, static_cast<u32>(name.size())); put16(h, 0);
        h.insert(h.end(), name.begin(), name.end());
        if (std::fwrite(h.data(), 1, h.size(), f_) != h.size()) return write_error();

        u32 crc = 0;
        u64 size = 0;
        if (copyBuffer_.empty()) copyBuffer_.resize(kCopyChunk);
        for (;;) {
            usize n = 0;
            const Status rs = read(copyBuffer_.data(), copyBuffer_.size(), n);
            if (!rs.ok()) return rs;
            if (n == 0) break;
            crc = crc_update(crc, copyBuffer_.data(), n);
            size += n;
            if (start + h.size() + size > kZipLimit) return Status{Errc::NotSupported, "pacote maior que 4 GB"};
            if (std::fwrite(copyBuffer_.data(), 1, n, f_) != n) return write_error();
        }
        const u64 end = tell(f_);
        std::vector<u8> fix;
        put32(fix, crc); put32(fix, static_cast<u32>(size)); put32(fix, static_cast<u32>(size));
        if (!seek(f_, start + 14) || std::fwrite(fix.data(), 1, fix.size(), f_) != fix.size() || !seek(f_, end)) {
            return write_error();
        }
        entries_.push_back({name, crc, static_cast<u32>(size), static_cast<u32>(start)});
        return OkStatus;
    }

    Status add_bytes(const std::string& name, const std::string& bytes) {
        usize pos = 0;
        return add(name, [&](u8* dst, usize cap, usize& n) -> Status {
            n = std::min(cap, bytes.size() - pos);
            std::memcpy(dst, bytes.data() + pos, n);
            pos += n;
            return OkStatus;
        });
    }

    Status add_file(const std::string& name, std::FILE* src) {
        return add(name, [&](u8* dst, usize cap, usize& n) -> Status {
            n = std::fread(dst, 1, cap, src);
            if (n == 0 && std::ferror(src)) return Status{Errc::IoError, "midia ilegivel"};
            return OkStatus;
        });
    }

    Status finish() {
        const u64 cdStart = tell(f_);
        std::vector<u8> cd;
        for (const CentralEntry& e : entries_) {
            put32(cd, kSigCentral); put16(cd, 20); put16(cd, 20); put16(cd, kFlagUtf8); put16(cd, 0);
            put16(cd, 0); put16(cd, 0x21);
            put32(cd, e.crc); put32(cd, e.size); put32(cd, e.size);
            put16(cd, static_cast<u32>(e.name.size())); put16(cd, 0); put16(cd, 0); put16(cd, 0); put16(cd, 0);
            put32(cd, 0); put32(cd, e.offset);
            cd.insert(cd.end(), e.name.begin(), e.name.end());
        }
        if (cdStart + cd.size() > kZipLimit || entries_.size() > 0xFFFF) return Status{Errc::NotSupported, "pacote maior que 4 GB"};
        const usize cdBytes = cd.size();
        put32(cd, kSigEnd); put16(cd, 0); put16(cd, 0);
        put16(cd, static_cast<u32>(entries_.size())); put16(cd, static_cast<u32>(entries_.size()));
        put32(cd, static_cast<u32>(cdBytes)); put32(cd, static_cast<u32>(cdStart)); put16(cd, 0);
        if (std::fwrite(cd.data(), 1, cd.size(), f_) != cd.size()) return write_error();
        if (std::fflush(f_) != 0) return write_error();
        return OkStatus;
    }

private:
    static Status write_error() {
        return errno == ENOSPC ? Status{Errc::StorageFull, "sem espaco"} : Status{Errc::IoError, "falha ao gravar"};
    }
    std::FILE* f_;
    std::vector<CentralEntry> entries_;
    std::vector<u8> copyBuffer_;
};

// --- Leitura -------------------------------------------------------------------

struct ZipEntry {
    std::string name;
    u16 method = 0;
    u32 crc = 0;
    u32 size = 0;
    u32 compressed = 0;
    u32 localOffset = 0;
    u32 dataLimit = 0;
};

Status read_directory(std::FILE* f, std::vector<ZipEntry>& out) {
    if (!seek_end(f)) return Status{Errc::IoError, "arquivo ilegivel"};
    const u64 total = tell(f);
    if (total < 22) return Status{Errc::UnsupportedFormat, "nao e um pacote"};
    const u64 tail = std::min<u64>(total, 22 + 0xFFFF);
    std::vector<u8> b(static_cast<usize>(tail));
    if (!seek(f, total - tail) || std::fread(b.data(), 1, b.size(), f) != b.size()) return Status{Errc::IoError, "arquivo ilegivel"};
    usize eocd = std::string::npos;
    for (usize i = b.size() - 22 + 1; i-- > 0;) {
        if (get32(&b[i]) == kSigEnd && i + 22 + get16(&b[i + 20]) == b.size()) { eocd = i; break; }
    }
    if (eocd == std::string::npos) return Status{Errc::UnsupportedFormat, "nao e um pacote"};
    const u32 count = get16(&b[eocd + 10]);
    u32 cdSize = get32(&b[eocd + 12]);
    const u32 cdOffset = get32(&b[eocd + 16]);
    // A sequência PNG exportada pelo app até a 0.2.7 gravava o tamanho do
    // diretório 10 bytes a menos (StoredZipWriter). Sem ZIP64, o diretório
    // termina onde o EOCD começa: um tamanho declarado MENOR que esse espaço
    // usa o espaço real (cada registro continua conferido abaixo).
    if (const u64 eocdAt = total - tail + eocd; cdOffset <= eocdAt && static_cast<u64>(cdOffset) + cdSize < eocdAt) {
        if (eocdAt - cdOffset > kZipLimit) return Status{Errc::UnsupportedFormat, "diretorio ZIP64"};
        cdSize = static_cast<u32>(eocdAt - cdOffset);
    }
    if (get16(&b[eocd + 4]) || get16(&b[eocd + 6]) || get16(&b[eocd + 8]) != count)
        return Status{Errc::UnsupportedFormat, "pacote em varios volumes"};
    if (static_cast<u64>(cdOffset) + cdSize > total - tail + eocd || count > cdSize / 46)
        return Status{Errc::CorruptData, "pacote cortado"};
    // Stream each record: an untrusted directory length must not allocate GiB.
    u64 p = 0, nameBytes = 0;
    constexpr u64 kNameBudget = 8ull << 20;
    std::set<std::string> names;
    if (!seek(f, cdOffset)) return Status{Errc::CorruptData, "diretorio do pacote"};
    for (u32 i = 0; i < count; ++i) {
        u8 h[46];
        if (p + sizeof h > cdSize || std::fread(h, 1, sizeof h, f) != sizeof h || get32(h) != kSigCentral)
            return Status{Errc::CorruptData, "diretorio do pacote"};
        if ((get16(h + 8) & ~static_cast<u16>(kFlagUtf8 | 8)) || get16(h + 34))
            return Status{Errc::UnsupportedFormat, "entrada nao suportada"};
        ZipEntry e;
        e.method = get16(h + 10);
        e.crc = get32(h + 16);
        e.compressed = get32(h + 20);
        e.size = get32(h + 24);
        const u32 nameLen = get16(h + 28);
        const u32 extraLen = get16(h + 30);
        const u32 commentLen = get16(h + 32);
        e.localOffset = get32(h + 42);
        e.dataLimit = cdOffset;
        if (!nameLen || p + 46 + nameLen + extraLen + commentLen > cdSize || e.localOffset >= cdOffset)
            return Status{Errc::CorruptData, "diretorio do pacote"};
        if (nameLen > 4096 || nameLen > kNameBudget - nameBytes)
            return Status{Errc::BudgetExceeded, "diretorio do pacote muito grande"};
        nameBytes += nameLen;
        e.name.resize(nameLen);
        if (std::fread(e.name.data(), 1, nameLen, f) != nameLen || !names.insert(e.name).second)
            return Status{Errc::CorruptData, "diretorio do pacote"};
        p += 46 + nameLen + extraLen + commentLen;
        if ((extraLen || commentLen) && !seek(f, cdOffset + p))
            return Status{Errc::CorruptData, "diretorio do pacote"};
        out.push_back(std::move(e));
    }
    return p == cdSize ? OkStatus : Status{Errc::CorruptData, "diretorio do pacote"};
}

// Keep central-directory order for legacy packages with a wrapping folder.
// Look up manifest entries through a separate sorted index.
class ZipEntryIndex {
public:
    explicit ZipEntryIndex(const std::vector<ZipEntry>& entries) {
        sorted_.reserve(entries.size());
        for (const ZipEntry& entry : entries) sorted_.push_back(&entry);
        std::sort(sorted_.begin(), sorted_.end(), [](const ZipEntry* a, const ZipEntry* b) { return a->name < b->name; });
    }

    const ZipEntry* find(std::string_view name) const noexcept {
        const auto it = std::lower_bound(sorted_.begin(), sorted_.end(), name,
            [](const ZipEntry* entry, std::string_view key) { return entry->name < key; });
        return it != sorted_.end() && (*it)->name == name ? *it : nullptr;
    }

private:
    std::vector<const ZipEntry*> sorted_;
};

Status seek_entry(std::FILE* f, const ZipEntry& e, bool allowDeflate = false) {
    if ((e.method != 0 && !(allowDeflate && e.method == 8)) || (e.method == 0 && e.compressed != e.size))
        return Status{Errc::UnsupportedFormat, "entrada comprimida"};
    u8 h[30];
    if (!seek(f, e.localOffset) || std::fread(h, 1, 30, f) != 30 || get32(h) != kSigLocal) return Status{Errc::CorruptData, "entrada do pacote"};
    const u64 data = static_cast<u64>(e.localOffset) + 30 + get16(h + 26) + get16(h + 28);
    if (get16(h + 8) != e.method || (get16(h + 6) & ~static_cast<u16>(kFlagUtf8 | 8)) ||
        data + e.compressed > e.dataLimit || get16(h + 26) != e.name.size()) return Status{Errc::CorruptData, "entrada do pacote"};
    std::string name(e.name.size(), '\0');
    if (std::fread(name.data(), 1, name.size(), f) != name.size() || name != e.name || !seek(f, data))
        return Status{Errc::CorruptData, "entrada do pacote"};
    return OkStatus;
}

// Bugs 0.3.4 (importar projeto): o AUREA grava o pacote "stored", mas um
// pacote descompactado e compactado de novo por outro programa (o "Comprimir"
// do app Arquivos, o zip do computador, alguns gerenciadores de arquivos) vem
// em "deflate" — continua sendo o mesmo projeto. A entrada comprimida é lida
// inteira na memória, com o mesmo teto do zip de modelo 3D.
constexpr u64 kInflateScratchLimit = kAddressSpace32 ? 64ull << 20 : 256ull << 20;

Status inflate_entry(std::FILE* f, const ZipEntry& e, std::vector<u8>& out) {
    if (static_cast<u64>(e.size) + e.compressed > kInflateScratchLimit)
        return Status{Errc::BudgetExceeded, "entrada comprimida grande demais"};
    if (const Status s = seek_entry(f, e, true); !s.ok()) return s;
    if (e.compressed == 0) return Status{Errc::CorruptData, "entrada do pacote"};
    std::vector<u8> compressed(e.compressed);
    if (std::fread(compressed.data(), 1, compressed.size(), f) != compressed.size()) return Status{Errc::CorruptData, "pacote cortado"};
    out.assign(std::max<u32>(e.size, 1u), u8{0});
    ufbx_inflate_input source{};
    source.total_size = source.data_size = compressed.size();
    source.data = compressed.data();
    source.no_header = source.no_checksum = true;   // o ZIP traz o CRC, não o envelope zlib
    ufbx_inflate_retain retain{};
    const ptrdiff_t got = ufbx_inflate(out.data(), out.size(), &source, &retain);
    if (got != static_cast<ptrdiff_t>(e.size)) return Status{Errc::CorruptData, "entrada do pacote"};
    out.resize(e.size);
    if (crc_update(0, out.data(), out.size()) != e.crc) return Status{Errc::ChecksumMismatch, "pacote danificado"};
    return OkStatus;
}

/// Copia a entrada para `dest` conferindo o CRC. "stored" em pedaços;
/// "deflate" (pacote recompactado) pela memória, com teto.
Status extract(std::FILE* f, const ZipEntry& e, const std::string& dest, std::vector<u8>& copyBuffer) {
    if (e.method == 8) {
        std::vector<u8> data;
        if (const Status s = inflate_entry(f, e, data); !s.ok()) return s;
        return fileio::write_atomic(dest, data.data(), data.size());
    }
    if (const Status s = seek_entry(f, e); !s.ok()) return s;
    File out(fileio::open_file(dest, "wb"));
    if (!out.f) return Status{Errc::IoError, "destino"};
    if (e.size > copyBuffer.size()) copyBuffer.resize(std::min<usize>(e.size, kCopyChunk));
    u64 left = e.size;
    u32 crc = 0;
    while (left > 0) {
        const usize want = static_cast<usize>(std::min<u64>(left, copyBuffer.size()));
        if (std::fread(copyBuffer.data(), 1, want, f) != want) return Status{Errc::CorruptData, "pacote cortado"};
        crc = crc_update(crc, copyBuffer.data(), want);
        if (std::fwrite(copyBuffer.data(), 1, want, out.f) != want) {
            return errno == ENOSPC ? Status{Errc::StorageFull, "sem espaco"} : Status{Errc::IoError, "falha ao gravar"};
        }
        left -= want;
    }
    if (crc != e.crc) return Status{Errc::ChecksumMismatch, "pacote danificado"};
    std::FILE* raw = out.release();
    const int flushed = std::fflush(raw);
    const int flushError = errno;
    const int closed = std::fclose(raw);
    if (flushed != 0 || closed != 0) {
        return (flushed != 0 ? flushError : errno) == ENOSPC ? Status{Errc::StorageFull, "sem espaco"} : Status{Errc::IoError, "falha ao gravar"};
    }
    return OkStatus;
}

Status read_entry_text(std::FILE* f, const ZipEntry& e, std::string& out) {
    if ((e.method != 0 && e.method != 8) || e.size > (1u << 20)) return Status{Errc::UnsupportedFormat, "manifesto"};
    if (e.method == 8) {   // pacote recompactado (ver inflate_entry)
        std::vector<u8> data;
        if (const Status s = inflate_entry(f, e, data); !s.ok()) return s;
        out.assign(reinterpret_cast<const char*>(data.data()), data.size());
        return OkStatus;
    }
    if (const Status s = seek_entry(f, e); !s.ok()) return s;
    out.resize(e.size);
    if (e.size && std::fread(out.data(), 1, e.size, f) != e.size) return Status{Errc::CorruptData, "manifesto"};
    if (crc_update(0, reinterpret_cast<const u8*>(out.data()), out.size()) != e.crc) return Status{Errc::ChecksumMismatch, "manifesto"};
    return OkStatus;
}

/// Caminho livre em `dir` para `name` ("foto.jpg", "foto-2.jpg", ...).
std::string free_path(const fs::path& dir, const std::string& name) {
    if (!valid_utf8_path(name)) return {};
    const fs::path base = fs::u8path(name);
    const std::string stem = utf8_of(base.stem());
    const std::string ext = utf8_of(base.extension());
    std::error_code ec;
    fs::path candidate = dir / base;
    for (int i = 2; fs::exists(candidate, ec) && i < 10000; ++i) {
        candidate = dir / fs::u8path(stem + "-" + std::to_string(i) + ext);
    }
    if (fs::exists(candidate, ec) || ec) return {};
    return utf8_of(candidate);
}

/// Chave de um quadro de sequência no pacote: a pasta como gravada + o nome
/// (o Engine resolve "docs:…/render_0001.png" como qualquer mídia).
std::string sequence_frame_key(const ImageSequenceSpec& s, i64 number) {
    return s.directory + "/" + s.file_name(number);
}

u32 distinct_media(const std::string& aureaPath) {
    std::vector<MediaRef> refs;
    if (!list_media(aureaPath, refs).ok()) return 0;
    return static_cast<u32>(refs.size());
}

} // namespace

// =============================================================================

Status list_media(const std::string& aureaPath, std::vector<MediaRef>& out) noexcept {
    Project p;
    if (const Status s = load_project(p, aureaPath); !s.ok()) return s;
    collect_media(p, out);
    return OkStatus;
}

void collect_media(const Project& p, std::vector<MediaRef>& out) {
    std::set<std::string> seen;
    const auto add = [&](AssetKind kind, const std::string& path, const std::string& name) {
        if (path.empty() || !seen.insert(path).second) return;
        MediaRef ref;
        ref.kind = kind;
        ref.stored = ref.resolved = path;
        ref.name = name.empty() ? safe_file_name(path) : name;
        out.push_back(std::move(ref));
    };
    p.for_each_asset([&](AssetId, const Asset& a) {
        // Sequência de imagens: a receita não é arquivo; cada quadro presente é.
        if (ImageSequenceSpec sequence; a.kind == AssetKind::Video && decode_image_sequence(a.sourcePath, sequence)) {
            for (i64 n : sequence.present_numbers()) add(AssetKind::Image, sequence_frame_key(sequence, n), sequence.file_name(n));
            return;
        }
        // Procedural 3D source strings are complete recipes stored in the
        // project, not external files. Counting them as missing media made
        // portable projects with many 3D shapes/texts report false losses.
        if (a.kind == AssetKind::Model3D) {
            scene3d::Text3DSpec text;
            if (scene3d::decode_text3d(a.sourcePath, text)) {
                add(AssetKind::Font, text.fontPath, {});
                add(AssetKind::Image, text.texturePath, {});
                return;
            }
            scene3d::Shape3DSpec shape;
            if (scene3d::decode_shape3d(a.sourcePath, shape)) {
                scene3d::visit_shape3d_images(shape, [&](const std::string& path) { add(AssetKind::Image, path, {}); });
                return;
            }
            scene3d::Image3DSpec image3d;
            if (scene3d::decode_image3d(a.sourcePath, image3d)) {
                add(AssetKind::Image, image3d.imagePath, {});
                return;
            }
            scene3d::TerrainSpec terrain;
            if (scene3d::decode_terrain(a.sourcePath, terrain)) {
                // Mapa de altura importado e mapas PBR do usuário viajam no pacote.
                scene3d::visit_terrain_paths(terrain, [&](const std::string& path) { add(AssetKind::Image, path, {}); });
                return;
            }
            if (a.sourcePath.rfind(scene3d::kShape3DScheme, 0) == 0 ||
                scene3d::is_rebuildable_mesh_source(a.sourcePath)) return;
        }
        if (packable(a.kind)) add(a.kind, a.sourcePath, a.originalFilename.empty() ? a.name : a.originalFilename);
    });
    p.timeline().for_each_composition([&](CompositionId, const Composition& composition) {
        composition.layers().for_each([&](LayerId, const Layer& layer) {
            if (layer.kind == LayerKind::Text) add(AssetKind::Font, layer.text.fontPath, {});
        });
    });
}

Status list_plugins(const std::string& aureaPath, std::vector<PluginRef>& out) noexcept {
    out.clear();
    Project p;
    if (const Status s = load_project(p, aureaPath); !s.ok()) return s;
    out = p.plugin_refs();
    return OkStatus;
}

namespace {
/// O plugin instalado de volta num `.aureaplugin`, sem o cache de shaders de
/// quem exportou (depende do aparelho e o instalador recompila).
Status zip_plugin_directory(const std::string& directory, const std::string& outPath) noexcept {
    File out(fileio::open_file(outPath, "wb"));
    if (!out.f) return Status{Errc::IoError, "destino"};
    ZipWriter zip(out.f);
    const fs::path root = fs::u8path(directory);
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, ec), last; !ec && it != last; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string name = utf8_of(fs::relative(it->path(), root, ec));
        std::replace(name.begin(), name.end(), '\\', '/');
        if (ec || name.empty() || name.rfind(".cache/", 0) == 0) continue;
        File src(fileio::open_file(utf8_of(it->path()), "rb"));
        if (!src.f) return Status{Errc::IoError, "arquivo do plugin"};
        if (const Status s = zip.add_file(name, src.f); !s.ok()) return s;
    }
    if (ec) return Status{Errc::IoError, "pasta do plugin"};
    return zip.finish();
}
} // namespace

Status write_package(const std::string& aureaPath, const std::string& outPath, const std::string& title,
                     const std::string& appVersion, const std::vector<MediaFile>& media,
                     ExportResult* result, const std::vector<PluginFile>& plugins,
                     const LibraryInfo* library) noexcept {
    std::lock_guard<std::mutex> writeLock(packageWriteMutex);
    // Projeto que não abre sai assim mesmo, em modo de resgate: sem isto a pessoa
    // não tem como tirar o arquivo do aparelho, e é ele que permite recuperar. Vai
    // marcado no manifesto, com as cópias ao lado. Publicar na comunidade não chega
    // aqui com projeto ruim: a lista de mídia dele falha antes.
    bool damaged = false;
    {
        Project p;
        const Status s = load_project(p, aureaPath);
        if (s.code() == Errc::NotFound) return s;
        damaged = !s.ok();
    }
    File project(fileio::open_file(aureaPath, "rb"));
    if (!project.f) return Status{Errc::IoError, "projeto ilegivel"};

    const std::string tmp = outPath + ".tmp";
    File out(fileio::open_file(tmp, "wb"));
    if (!out.f) return Status{Errc::IoError, "destino"};
    ExportResult r;
    ZipWriter zip(out.f);

    // Mídia primeiro (os nomes das entradas vão no manifesto).
    std::string manifest = "aurea-project " + std::to_string(kPackageVersion) + "\n";
    manifest += "title " + escape(title) + "\n";
    manifest += "app " + escape(appVersion) + "\n";
    if (damaged) manifest += "damaged 1\n";
    // 1.2.0 (F12): a organização na biblioteca acompanha o projeto exportado.
    if (library) {
        if (library->pinned) manifest += "pinned 1\n";
        if (library->favorite) manifest += "favorite 1\n";
        std::set<std::string> tagSeen;
        for (const std::string& t : library->tags)
            if (!t.empty() && tagSeen.insert(t).second) manifest += "tag " + escape(t) + "\n";
    }
    std::vector<std::pair<std::string, const MediaFile*>> entries;
    std::set<std::string> seen;
    for (const MediaFile& m : media) {
        if (m.stored.empty() || !seen.insert(m.stored).second) continue;
        char prefix[8];
        std::snprintf(prefix, sizeof prefix, "%03u-", static_cast<unsigned>(entries.size() + 1));
        entries.emplace_back(std::string("media/") + prefix + safe_file_name(m.name.empty() ? m.readable : m.name), &m);
    }
    Status s = OkStatus;
    for (const auto& [entry, m] : entries) {
        File src(fileio::open_file(m->readable, "rb"));
        if (!src.f) { ++r.skipped; continue; }
        s = zip.add_file(entry, src.f);
        if (!s.ok()) break;
        manifest += "media " + escape(entry) + "\t" + escape(m->stored) + "\n";
        ++r.included;
    }
    for (const PluginFile& plugin : plugins) {
        if (!s.ok()) break;
        const std::string packed = tmp + ".plugin";
        // Um plugin que não empacota não derruba a exportação do projeto.
        if (zip_plugin_directory(plugin.directory, packed).ok()) {
            const std::string entry = "plugins/" + safe_file_name(plugin.id + "-" + plugin.version) + ".aureaplugin";
            File src(fileio::open_file(packed, "rb"));
            if (src.f) {
                s = zip.add_file(entry, src.f);
                if (s.ok()) manifest += "plugin " + escape(entry) + "\t" + escape(plugin.id) + "\t" + escape(plugin.version) + "\n";
            }
        } else {
            ++r.skipped;
        }
        fileio::remove_file(packed);
    }
    if (s.ok()) s = zip.add_file(kProjectEntry, project.f);
    if (s.ok() && damaged) {
        for (const auto& [entry, path] : {std::pair<const char*, std::string>{"recovery/project.aurea.bak", fileio::backup_path(aureaPath)},
                                          std::pair<const char*, std::string>{"recovery/project.aurea.tmp", fileio::temp_path(aureaPath)}}) {
            File copy(fileio::open_file(path, "rb"));
            if (copy.f && s.ok()) s = zip.add_file(entry, copy.f);
        }
    }
    if (s.ok()) s = zip.add_bytes(kManifestEntry, manifest);
    if (s.ok()) s = zip.finish();
    r.bytes = tell(out.f);
    std::FILE* raw = out.release();
    if (std::fclose(raw) != 0 && s.ok()) s = Status{Errc::IoError, "falha ao gravar"};
    if (!s.ok()) {
        fileio::remove_file(tmp);
        return s;
    }
    if (const Status committed = fileio::commit_file(tmp, outPath); !committed.ok()) {
        fileio::remove_file(tmp);
        return committed;
    }
    if (result) *result = r;
    return OkStatus;
}

Status relink_media(const std::string& aureaPath,
                    const std::vector<std::pair<std::string, std::string>>& storedToNew,
                    u32* relinked) noexcept {
    Project p;
    if (const Status s = load_project(p, aureaPath); !s.ok()) return s;
    std::map<std::string, std::string> map(storedToNew.begin(), storedToNew.end());
    u32 n = 0;
    const auto relink = [&](std::string& path) {
        const auto it = map.find(path);
        if (it == map.end()) return false;
        path = it->second;
        ++n;
        return true;
    };
    p.for_each_asset([&](AssetId, Asset& a) {
        bool changed = relink(a.sourcePath);
        if (ImageSequenceSpec sequence; !changed && a.kind == AssetKind::Video && decode_image_sequence(a.sourcePath, sequence)) {
            // Os quadros só religam juntos: mesma pasta nova, mesmos nomes (o
            // padrão do nome é a receita). Senão a sequência fica como estava.
            std::string folder;
            u32 moved = 0;
            bool together = true;
            for (i64 number : sequence.present_numbers()) {
                const auto it = map.find(sequence_frame_key(sequence, number));
                if (it == map.end()) continue;
                const fs::path to = fs::u8path(it->second);
                const std::string parent = utf8_of(to.parent_path());
                if (utf8_of(to.filename()) != sequence.file_name(number) || (!folder.empty() && parent != folder)) {
                    together = false;
                    break;
                }
                folder = parent;
                ++moved;
            }
            if (together && moved) {
                sequence.directory = folder;
                a.sourcePath = encode_image_sequence(sequence);
                n += moved;
                changed = true;
            }
        }
        if (a.kind == AssetKind::Model3D) {
            scene3d::Text3DSpec text;
            scene3d::Shape3DSpec shape;
            if (scene3d::decode_text3d(a.sourcePath, text)) {
                const bool fontChanged = relink(text.fontPath);
                const bool textureChanged = relink(text.texturePath);
                if (fontChanged || textureChanged) {
                    a.sourcePath = scene3d::encode_text3d(text);
                    changed = true;
                }
            } else if (scene3d::decode_shape3d(a.sourcePath, shape)) {
                bool partsChanged = false;
                scene3d::visit_shape3d_images(shape, [&](std::string& path) { partsChanged = relink(path) || partsChanged; });
                if (partsChanged) { a.sourcePath = scene3d::encode_shape3d(shape); changed = true; }
            } else {
                scene3d::Image3DSpec image3d;
                scene3d::TerrainSpec terrain;
                if (scene3d::decode_image3d(a.sourcePath, image3d) && relink(image3d.imagePath)) {
                    a.sourcePath = scene3d::encode_image3d(image3d);
                    changed = true;
                } else if (scene3d::decode_terrain(a.sourcePath, terrain)) {
                    bool pathsChanged = false;
                    scene3d::visit_terrain_paths(terrain, [&](std::string& path) { pathsChanged = relink(path) || pathsChanged; });
                    if (pathsChanged) { a.sourcePath = scene3d::encode_terrain(terrain); changed = true; }
                }
            }
        }
        if (!changed) return;
        // Proxy, miniatura e waveform eram do outro aparelho: refeitos aqui.
        a.proxyPath.clear();
        a.proxyWidth = a.proxyHeight = 0;
        a.thumbnailPath.clear();
        a.waveformPath.clear();
        a.waveformBuckets = 0;
    });
    p.timeline().for_each_composition([&](CompositionId, Composition& composition) {
        composition.layers().for_each([&](LayerId, Layer& layer) {
            if (layer.kind == LayerKind::Text) (void)relink(layer.text.fontPath);
        });
    });
    if (n > 0) {
        SaveOptions o;
        o.keepBackup = false;
        if (const Status s = ProjectSerializer::save(p, aureaPath, o); !s.ok()) return s;
    }
    if (relinked) *relinked = n;
    return OkStatus;
}

Status read_package(const std::string& packagePath, const std::string& projectOut, const std::string& mediaDir,
                    ImportResult& out) noexcept {
    std::error_code ec;
    if (fs::exists(fs::u8path(projectOut), ec)) return Status{Errc::AlreadyExists, "o projeto ja existe"};
    out = ImportResult{};

    // Um `.aurea` solto: o próprio projeto, sem mídia.
    {
        FileHeader header;
        std::vector<SectionHeader> sections;
        if (ProjectSerializer::peek(packagePath, header, sections).ok()) {
            if (const Status c = fileio::copy_file(packagePath, projectOut); !c.ok()) return c;
            Project p;
            if (const Status s = load_project(p, projectOut); !s.ok()) {
                fileio::remove_file(projectOut);
                return s.code() == Errc::UnsupportedVersion ? s : Status{Errc::CorruptData, "projeto ilegivel"};
            }
            out.missing = distinct_media(projectOut);
            return OkStatus;
        }
    }

    File f(fileio::open_file(packagePath, "rb"));
    if (!f.f) return Status{Errc::IoError, "arquivo ilegivel"};
    u8 sig[4] = {};
    if (std::fread(sig, 1, 4, f.f) != 4 || get32(sig) != kSigLocal) return Status{Errc::UnsupportedFormat, "nao e um projeto do Aurea"};
    std::vector<ZipEntry> entries;
    if (const Status s = read_directory(f.f, entries); !s.ok()) return s;
    const ZipEntryIndex index(entries);
    const ZipEntry* manifestEntry = index.find(kManifestEntry);
    const ZipEntry* projectEntry = index.find(kProjectEntry);
    // Bugs 0.3.4 (importar projeto): o pacote descompactado e compactado de
    // novo ganha uma pasta por cima ("Meu projeto/manifest.txt"). É o mesmo
    // pacote: as entradas valem a partir dessa pasta (`root`).
    std::string root;
    if (!manifestEntry || !projectEntry) {
        manifestEntry = projectEntry = nullptr;
        const std::string tail = std::string("/") + kManifestEntry;
        for (const ZipEntry& e : entries) {
            const std::string& n = e.name;
            if (n.size() <= tail.size() || n.compare(n.size() - tail.size(), tail.size(), tail) != 0) continue;
            const std::string prefix = n.substr(0, n.size() - std::strlen(kManifestEntry));
            if (prefix.find('/') != prefix.size() - 1 || prefix.rfind("__MACOSX/", 0) == 0 || prefix.rfind("._", 0) == 0) continue;
            if (const ZipEntry* p = index.find(prefix + kProjectEntry)) {
                root = prefix;
                manifestEntry = &e;
                projectEntry = p;
                break;
            }
        }
    }
    // Um `.aurea` compactado sozinho (sem manifesto): o próprio projeto, sem mídia.
    if (!projectEntry) {
        u32 candidates = 0;
        for (const ZipEntry& e : entries) {
            const std::string& n = e.name;
            const usize slash = n.find_last_of('/');
            const std::string base = slash == std::string::npos ? n : n.substr(slash + 1);
            if (n.rfind("__MACOSX/", 0) == 0 || base.rfind("._", 0) == 0 || base.size() <= 6) continue;
            std::string ext = base.substr(base.size() - 6);
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext != ".aurea") continue;
            projectEntry = &e;
            ++candidates;
        }
        if (candidates != 1) return Status{Errc::UnsupportedFormat, "nao e um projeto do Aurea"};
    }
    std::string manifest = "aurea-project 1";   // sem manifesto: pacote da versão 1, sem mídia
    if (manifestEntry) {
        if (const Status s = read_entry_text(f.f, *manifestEntry, manifest); !s.ok()) return s;
    }

    // Primeira linha: "aurea-project <versão>".
    std::vector<std::pair<std::string, std::string>> mediaLines;   // entrada → caminho gravado
    struct PluginLine { std::string entry, id, version; };
    std::vector<PluginLine> pluginLines;
    {
        usize pos = 0;
        bool first = true;
        while (pos <= manifest.size()) {
            usize nl = manifest.find('\n', pos);
            if (nl == std::string::npos) nl = manifest.size();
            std::string line = manifest.substr(pos, nl - pos);
            pos = nl + 1;
            // Manifesto que passou por um editor/conversor de texto ("\r\n"): mesma linha.
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (first) {
                first = false;
                constexpr const char* kHead = "aurea-project ";
                if (line.rfind(kHead, 0) != 0) return Status{Errc::UnsupportedFormat, "nao e um projeto do Aurea"};
                const long v = std::strtol(line.c_str() + std::strlen(kHead), nullptr, 10);
                if (v <= 0) return Status{Errc::UnsupportedFormat, "nao e um projeto do Aurea"};
                if (static_cast<u64>(v) > kPackageVersion) return Status{Errc::UnsupportedVersion, "feito por uma versao mais nova"};
                continue;
            }
            if (line.rfind("title ", 0) == 0) out.title = unescape(line.substr(6));
            else if (line.rfind("app ", 0) == 0) out.appVersion = unescape(line.substr(4));
            else if (line == "pinned 1") out.library.pinned = true;
            else if (line == "favorite 1") out.library.favorite = true;
            else if (line.rfind("tag ", 0) == 0) {
                std::string t = unescape(line.substr(4));
                if (!t.empty() && t.size() <= 64 && out.library.tags.size() < 64 &&
                    std::find(out.library.tags.begin(), out.library.tags.end(), t) == out.library.tags.end())
                    out.library.tags.push_back(std::move(t));
            }
            else if (line.rfind("media ", 0) == 0) {
                const usize tab = line.find('\t', 6);
                if (tab != std::string::npos) mediaLines.emplace_back(unescape(line.substr(6, tab - 6)), unescape(line.substr(tab + 1)));
            } else if (line.rfind("plugin ", 0) == 0) {
                const usize first = line.find('\t', 7);
                const usize second = first == std::string::npos ? first : line.find('\t', first + 1);
                if (second != std::string::npos)
                    pluginLines.push_back({unescape(line.substr(7, first - 7)), unescape(line.substr(first + 1, second - first - 1)), unescape(line.substr(second + 1))});
            }
        }
    }

    std::vector<std::string> written;
    std::vector<std::string> createdSequenceDirs;
    const auto rollback = [&] {
        for (const std::string& w : written) fileio::remove_file(w);
        fileio::remove_file(projectOut);
        std::error_code e2;
        for (const std::string& d : createdSequenceDirs) if (fs::is_empty(fs::u8path(d), e2)) fs::remove(fs::u8path(d), e2);
        if (fs::is_empty(fs::u8path(mediaDir) / "plugins", e2)) fs::remove(fs::u8path(mediaDir) / "plugins", e2);
        if (fs::is_empty(fs::u8path(mediaDir), e2)) fs::remove(fs::u8path(mediaDir), e2);
    };

    std::vector<u8> copyBuffer;
    if (const Status s = extract(f.f, *projectEntry, projectOut, copyBuffer); !s.ok()) {
        fileio::remove_file(projectOut);
        return s;
    }
    // Quadros de sequência de imagens: cada sequência numa pasta própria, com
    // os nomes originais (o nome é o padrão da receita; "render_0001-2.png"
    // por colisão quebraria a sequência).
    std::map<std::string, std::pair<usize, std::string>> sequenceFrames;   // chave → (sequência, nome)
    std::vector<std::string> sequenceNames;
    {
        Project p;
        if (const Status s = load_project(p, projectOut); !s.ok()) {
            fileio::remove_file(projectOut);
            return s.code() == Errc::UnsupportedVersion ? s : Status{Errc::CorruptData, "projeto ilegivel"};
        }
        p.for_each_asset([&](AssetId, const Asset& a) {
            ImageSequenceSpec sequence;
            if (a.kind != AssetKind::Video || !decode_image_sequence(a.sourcePath, sequence)) return;
            const usize index = sequenceNames.size();
            std::string folder = safe_file_name(sequence.prefix.empty() ? std::string("sequencia") : sequence.prefix + "sequencia");
            sequenceNames.push_back(std::move(folder));
            for (i64 number : sequence.present_numbers())
                sequenceFrames.emplace(sequence_frame_key(sequence, number), std::make_pair(index, sequence.file_name(number)));
        });
    }
    std::vector<std::string> sequenceDirs(sequenceNames.size());

    std::vector<std::pair<std::string, std::string>> relink;
    if (!mediaLines.empty()) {
        fs::create_directories(fs::u8path(mediaDir), ec);
        if (ec) { rollback(); return Status{Errc::IoError, "pasta de midia"}; }
    }
    for (const auto& [entryName, stored] : mediaLines) {
        const ZipEntry* e = index.find(root + entryName);   // `root`: pasta por cima (pacote recompactado)
        if (!e || entryName.rfind("media/", 0) != 0) continue;
        std::string name = safe_file_name(entryName.substr(6));
        // "NNN-" do pacote sai: o arquivo volta com o nome que a pessoa conhece.
        if (name.size() > 4 && std::all_of(name.begin(), name.begin() + 3, [](char c) { return c >= '0' && c <= '9'; }) && name[3] == '-') {
            name = name.substr(4);
            if (name.empty()) name = "media";
        }
        std::string dest;
        if (const auto frame = sequenceFrames.find(stored); frame != sequenceFrames.end()) {
            std::string& folder = sequenceDirs[frame->second.first];
            if (folder.empty()) {
                folder = free_path(fs::u8path(mediaDir), sequenceNames[frame->second.first]);
                if (folder.empty() || !fs::create_directories(fs::u8path(folder), ec) || ec) {
                    rollback();
                    return Status{Errc::IoError, "pasta da sequencia"};
                }
                createdSequenceDirs.push_back(folder);
            }
            dest = free_path(fs::u8path(folder), frame->second.second);
        } else {
            dest = free_path(fs::u8path(mediaDir), name);
        }
        if (dest.empty()) { rollback(); return Status{Errc::AlreadyExists, "nenhum nome de midia disponivel"}; }
        if (const Status s = extract(f.f, *e, dest, copyBuffer); !s.ok()) {
            fileio::remove_file(dest);
            // Mídia comprimida grande demais para a memória (pacote recompactado):
            // fica de fora e conta como ausente ("Substituir mídia" depois).
            if (s.code() == Errc::BudgetExceeded && e->method == 8) continue;
            rollback();
            return s;
        }
        written.push_back(dest);
        relink.emplace_back(stored, dest);
    }
    for (const PluginLine& line : pluginLines) {
        const ZipEntry* e = index.find(root + line.entry);
        if (!e || line.entry.rfind("plugins/", 0) != 0) continue;
        const fs::path dir = fs::u8path(mediaDir) / "plugins";
        fs::create_directories(dir, ec);
        const std::string dest = ec ? std::string{} : free_path(dir, safe_file_name(line.entry.substr(8)));
        if (dest.empty()) continue;
        // Plugin ilegível não impede abrir o projeto: o efeito só fica indisponível.
        if (!extract(f.f, *e, dest, copyBuffer).ok()) { fileio::remove_file(dest); continue; }
        written.push_back(dest);
        out.plugins.push_back({line.id, line.version, dest});
    }
    u32 relinked = 0;
    if (!relink.empty()) {
        if (const Status s = relink_media(projectOut, relink, &relinked); !s.ok()) { rollback(); return s; }
    }
    out.relinked = relinked;
    const u32 total = distinct_media(projectOut);
    out.missing = total > static_cast<u32>(relink.size()) ? total - static_cast<u32>(relink.size()) : 0;
    return OkStatus;
}

namespace {

constexpr std::array<u8, 8> kBackupMagic{'A', 'U', 'R', 'E', 'A', 'B', 'A', 'K'};
constexpr u32 kBackupVersion = 1;
constexpr u32 kBackupMaxProjects = 10000;

Status copy_backup_record(std::FILE* in, std::FILE* out, u64 bytes, std::vector<u8>& buffer, u32& crc) {
    while (bytes > 0) {
        const usize size = static_cast<usize>(std::min<u64>(bytes, buffer.size()));
        if (std::fread(buffer.data(), 1, size, in) != size) return Errc::CorruptData;
        if (std::fwrite(buffer.data(), 1, size, out) != size) return errno == ENOSPC ? Errc::StorageFull : Errc::IoError;
        crc = crc_update(crc, buffer.data(), size);
        bytes -= size;
    }
    return OkStatus;
}

} // namespace

Status append_backup_project(const std::string& backupPath, const std::string& packagePath,
                             u32 index, u32 count) noexcept {
    if (backupPath == packagePath || count == 0 || count > kBackupMaxProjects || index >= count) return Errc::InvalidArgument;
    std::error_code ec;
    const u64 size = fs::file_size(fs::u8path(packagePath), ec);
    if (ec || size == 0) return Errc::IoError;
    if (size >= kZipLimit) return Errc::BudgetExceeded;
    File src(fileio::open_file(packagePath, "rb"));
    File out(fileio::open_file(backupPath, index == 0 ? "wb" : "ab"));
    if (!src.f || !out.f) return Errc::IoError;
    std::vector<u8> fields;
    if (index == 0) {
        fields.assign(kBackupMagic.begin(), kBackupMagic.end());
        put32(fields, kBackupVersion);
        put32(fields, count);
    }
    put32(fields, index);
    put32(fields, static_cast<u32>(size));
    if (std::fwrite(fields.data(), 1, fields.size(), out.f) != fields.size()) return Errc::IoError;
    std::vector<u8> buffer(kCopyChunk);
    u32 crc = 0;
    if (const Status s = copy_backup_record(src.f, out.f, size, buffer, crc); !s.ok()) return s;
    fields.clear();
    put32(fields, crc);
    if (std::fwrite(fields.data(), 1, fields.size(), out.f) != fields.size()) return Errc::IoError;
    return std::fclose(out.release()) == 0 ? OkStatus : Status{Errc::IoError};
}

Status restore_backup(const std::string& backupPath, const std::string& projectsDir, const std::string& mediaRoot,
                      const std::string& batchId, BackupRestoreResult& out) noexcept {
    out = {};
    if (batchId.empty() || batchId.size() > 64 || batchId.find_first_not_of("0123456789abcdefABCDEF-") != std::string::npos)
        return Errc::InvalidArgument;
    File input(fileio::open_file(backupPath, "rb"));
    if (!input.f) return Errc::IoError;
    u8 header[16];
    if (std::fread(header, 1, sizeof(header), input.f) != sizeof(header) ||
        !std::equal(kBackupMagic.begin(), kBackupMagic.end(), header)) return Errc::UnsupportedFormat;
    if (get32(header + 8) != kBackupVersion) return Errc::UnsupportedVersion;
    const u32 count = get32(header + 12);
    if (count == 0 || count > kBackupMaxProjects) return Errc::CorruptData;

    const fs::path projects = fs::u8path(projectsDir);
    const fs::path staging = projects / (".restore-" + batchId);
    const fs::path media = fs::u8path(mediaRoot) / ("backup-" + batchId);
    std::error_code ec;
    if (!fs::create_directory(staging, ec) || ec) return Errc::IoError;
    if (!fs::create_directories(media.parent_path(), ec) && ec) {
        fs::remove(staging, ec);
        return Errc::IoError;
    }
    if (!fs::create_directory(media, ec) || ec) {
        fs::remove(staging, ec);
        return Errc::IoError;
    }
    std::vector<fs::path> published;
    auto fail = [&](Status status) {
        std::error_code ignored;
        for (const auto& file : published) fs::remove(file, ignored);
        fs::remove_all(staging, ignored);
        fs::remove_all(media, ignored);
        return status;
    };
    std::vector<fs::path> ready;
    std::vector<u8> buffer(kCopyChunk);
    BackupRestoreResult result;
    const std::string package = utf8_of(staging / "project.aureaproj");
    for (u32 index = 0; index < count; ++index) {
        u8 record[8];
        if (std::fread(record, 1, sizeof(record), input.f) != sizeof(record) || get32(record) != index) return fail(Errc::CorruptData);
        const u32 bytes = get32(record + 4);
        if (bytes == 0 || bytes == kZipLimit) return fail(Errc::CorruptData);
        u32 crc = 0;
        {
            File part(fileio::open_file(package, "wb"));
            if (!part.f) return fail(Errc::IoError);
            const Status copied = copy_backup_record(input.f, part.f, bytes, buffer, crc);
            const int closed = std::fclose(part.release());
            if (!copied.ok()) return fail(copied);
            if (closed != 0) return fail(Errc::IoError);
        }
        if (std::fread(record, 1, 4, input.f) != 4 || get32(record) != crc) return fail(Errc::ChecksumMismatch);
        const std::string name = "restored-" + batchId + "-" + std::to_string(index + 1) + ".aurea";
        const fs::path stageProject = staging / name;
        ImportResult project;
        const Status unpacked = read_package(package, utf8_of(stageProject), utf8_of(media / std::to_string(index + 1)), project);
        if (!unpacked.ok()) return fail(unpacked);
        if (project.missing != 0) return fail(Errc::MediaSourceMissing);
        json::Writer meta;
        meta.begin_object().key("title").value(project.title.empty() ? std::string("Aurea ") + std::to_string(index + 1) : project.title).end_object();
        const fs::path sidecar = staging / (name + ".meta.json");
        if (const Status s = fileio::write_atomic(utf8_of(sidecar), meta.str().data(), meta.str().size()); !s.ok()) return fail(s);
        ready.push_back(sidecar);
        ready.push_back(stageProject);
        for (auto& plugin : project.plugins) result.plugins.push_back(std::move(plugin));
    }
    if (std::fgetc(input.f) != EOF || std::ferror(input.f)) return fail(Errc::CorruptData);
    for (const auto& staged : ready) {
        const fs::path final = projects / staged.filename();
        if (fs::exists(final, ec) || ec) return fail(Errc::AlreadyExists);
        fs::rename(staged, final, ec);
        if (ec) return fail(Errc::IoError);
        published.push_back(final);
    }
    fs::remove_all(staging, ec);
    result.projects = count;
    out = std::move(result);
    return OkStatus;
}

Status extract_model_archive(const std::string& archivePath, const std::string& directory,
                             std::vector<std::string>& files, u64 diskLimit) noexcept {
    files.clear();
    if (directory.empty()) return Errc::InvalidArgument;
    const fs::path root = fs::u8path(directory);
    std::error_code ec;
    if (fs::exists(root, ec) || ec) return Errc::AlreadyExists;
    File input(fileio::open_file(archivePath, "rb"));
    if (!input.f) return Errc::IoError;
    std::vector<ZipEntry> entries;
    if (const Status s = read_directory(input.f, entries); !s.ok()) return s;
    // Plan all names and costs before creating anything. Extract one file at a
    // time; stored entries stream, compressed entries have a bounded scratch peak.
    constexpr u64 scratchLimit = kAddressSpace32 ? 64ull << 20 : 256ull << 20;
    u64 total = 0;
    std::vector<std::pair<const ZipEntry*, fs::path>> plan;
    std::set<std::string> destinations;
    for (const ZipEntry& entry : entries) {
        std::string name = entry.name;
        std::replace(name.begin(), name.end(), '\\', '/');
        if (name.empty() || name.front() == '/' || name.find('\0') != std::string::npos || !valid_utf8_path(name))
            return Errc::CorruptData;
        if (name.back() == '/') continue;
        if (name.starts_with("__MACOSX/") || name.find("/._") != std::string::npos || name.starts_with("._")) continue;
        usize start = 0;
        while (start < name.size()) {
            const usize end = name.find('/', start);
            const std::string_view part(name.data() + start, (end == std::string::npos ? name.size() : end) - start);
            if (part.empty() || part == "." || part == ".." || part.find_first_of(":*?\"<>|") != std::string_view::npos)
                return Errc::CorruptData;
            start = end == std::string::npos ? name.size() : end + 1;
        }
        std::string key = name;
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return c < 128 ? char(std::tolower(c)) : char(c); });
        if (!destinations.insert(key).second) return Errc::CorruptData;
        if (entry.method != 0 && entry.method != 8) return Errc::UnsupportedFormat;
        if (entry.size > diskLimit - total || (entry.method == 8 && u64(entry.size) + entry.compressed > scratchLimit))
            return Errc::BudgetExceeded;
        total += entry.size;
        plan.emplace_back(&entry, root / fs::u8path(name));
    }
    if (plan.empty()) return Errc::UnsupportedFormat;
    const bool created = fs::create_directories(root, ec);
    if (ec) return Errc::IoError;
    if (!created) return Errc::AlreadyExists;
    const auto fail = [&](Status status) {
        std::error_code cleanup;
        fs::remove_all(root, cleanup); // Only the fresh directory owned by this call.
        files.clear();
        return status;
    };
    std::vector<u8> copyBuffer;
    for (const auto& item : plan) {
        const ZipEntry& entry = *item.first;
        fs::create_directories(item.second.parent_path(), ec);
        if (ec) return fail(Errc::IoError);
        const std::string path = utf8_of(item.second);
        if (entry.method == 0) {
            if (const Status s = extract(input.f, entry, path, copyBuffer); !s.ok()) return fail(s);
        } else {
            if (const Status s = seek_entry(input.f, entry, true); !s.ok()) return fail(s);
            std::vector<u8> compressed(entry.compressed), decoded(std::max(entry.size, 1u));
            if (std::fread(compressed.data(), 1, compressed.size(), input.f) != compressed.size()) return fail(Errc::CorruptData);
            ufbx_inflate_input source{};
            source.total_size = source.data_size = compressed.size();
            source.data = compressed.data();
            source.no_header = source.no_checksum = true; // ZIP carries CRC instead of a zlib wrapper.
            ufbx_inflate_retain retain{};
            const ptrdiff_t got = ufbx_inflate(decoded.data(), decoded.size(), &source, &retain);
            if (got != static_cast<ptrdiff_t>(entry.size) || crc_update(0, decoded.data(), entry.size) != entry.crc)
                return fail(Errc::CorruptData);
            if (const Status s = fileio::write_atomic(path, decoded.data(), entry.size); !s.ok()) return fail(s);
        }
        files.push_back(path);
    }
    return OkStatus;
}

} // namespace aurea::package
