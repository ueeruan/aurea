// =============================================================================
//  Aurea / project / ProjectTrash.cpp — ver ProjectTrash.hpp.
// =============================================================================
#include "aurea/project/ProjectTrash.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace aurea::storage::trash {
namespace {

namespace fs = std::filesystem;

std::string utf8(const fs::path& p) {
    const auto s = p.generic_u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

fs::path path_of(const std::string& s) { return fs::u8path(s); }

/// Id seguro: um nome de pasta só (sem barra, sem "." / "..").
bool safe_id(const std::string& id) {
    return !id.empty() && id != "." && id != ".." && id.find('/') == std::string::npos && id.find('\\') == std::string::npos
        && id.find('\0') == std::string::npos;
}

/// Move um arquivo; outro volume = copia e apaga (o rename não atravessa).
bool move_file(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::rename(from, to, ec);
    if (!ec) return true;
    ec.clear();
    if (!fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec) || ec) {
        fs::remove(to, ec);
        return false;
    }
    fs::remove(from, ec);
    return true;
}

/// Os irmãos do `.aurea` que andam com ele: `<nome>.aurea.*` (cópias de
/// recuperação do motor e o sidecar `.meta.json`), só arquivos comuns.
std::vector<fs::path> family(const fs::path& project) {
    std::vector<fs::path> out;
    const std::string prefix = utf8(project.filename()) + ".";
    std::error_code ec;
    for (fs::directory_iterator it(project.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e;
        if (!it->is_regular_file(e) || e) continue;
        const std::string name = utf8(it->path().filename());
        if (name.size() > prefix.size() && name.compare(0, prefix.size(), prefix) == 0) out.push_back(it->path());
    }
    return out;
}

u64 bytes_of(const fs::path& dir) {
    u64 total = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
        std::error_code e;
        if (it->is_regular_file(e) && !e) total += static_cast<u64>(it->file_size(e));
    }
    return total;
}

bool write_info(const fs::path& file, i64 deletedAt, const std::string& origin) {
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << "apagado=" << deletedAt << "\n" << "origem=" << origin << "\n";
    f.flush();
    return static_cast<bool>(f);
}

bool read_info(const fs::path& file, i64& deletedAt, std::string& origin) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return false;
    std::string line;
    bool haveTime = false, haveOrigin = false;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("apagado=", 0) == 0) {
            const std::string v = line.substr(8);
            char* end = nullptr;
            const long long n = std::strtoll(v.c_str(), &end, 10);
            if (end && end != v.c_str()) { deletedAt = static_cast<i64>(n); haveTime = true; }
        } else if (line.rfind("origem=", 0) == 0) {
            origin = line.substr(7);
            haveOrigin = !origin.empty();
        }
    }
    return haveTime && haveOrigin;
}

/// Lê uma entrada (pasta filha da lixeira). false = não é entrada.
bool read_entry(const fs::path& dir, Entry& e) {
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(dir, ec)) || ec) return false;
    if (!read_info(dir / kInfo, e.deletedAt, e.originalPath)) return false;
    const fs::path original = path_of(e.originalPath);
    const fs::path project = dir / original.filename();
    if (!fs::is_regular_file(project, ec) || ec) return false;
    e.id = utf8(dir.filename());
    e.directory = utf8(dir);
    e.projectFile = utf8(project);
    const fs::path meta = dir / (utf8(original.filename()) + ".meta.json");
    e.metaFile = fs::is_regular_file(meta, ec) && !ec ? utf8(meta) : std::string{};
    ec.clear();
    const fs::path thumb = dir / (utf8(original.stem()) + ".jpg");
    e.thumbnail = fs::is_regular_file(thumb, ec) && !ec ? utf8(thumb) : std::string{};
    e.expiresAt = e.deletedAt + kKeepDays * 24 * 3600;
    e.bytes = bytes_of(dir);
    return true;
}

} // namespace

std::string folder_for(const std::string& projectsDirectory) noexcept {
    return utf8(path_of(projectsDirectory) / kFolder);
}

Status move_to_trash(const std::string& projectFile, const std::string& thumbsDirectory, const std::string& trashDirectory,
                     i64 nowSeconds, Entry& out) noexcept {
    out = Entry{};
    if (projectFile.empty() || trashDirectory.empty()) return Status{Errc::InvalidArgument};
    std::error_code ec;
    const fs::path project = fs::absolute(path_of(projectFile), ec);
    if (ec || !fs::is_regular_file(fs::symlink_status(project, ec)) || ec) return Status{Errc::NotFound, "projeto"};
    const fs::path root = path_of(trashDirectory);
    fs::create_directories(root, ec);
    if (ec) return Status{Errc::IoError, "pasta da lixeira"};
    // Id: <segundos>-<nome>; se já existe (dois apagados no mesmo segundo), -2, -3…
    const std::string stem = utf8(project.stem());
    const std::string base = std::to_string(nowSeconds) + "-" + stem;
    fs::path dir = root / base;
    for (int n = 2; fs::exists(dir, ec) && n < 10000; ++n) dir = root / (base + "-" + std::to_string(n));
    ec.clear();
    if (!fs::create_directory(dir, ec) || ec) return Status{Errc::IoError, "entrada da lixeira"};
    // A informação primeiro: uma queda no meio deixa uma entrada legível (o
    // `.aurea` só conta quando já está lá dentro).
    if (!write_info(dir / kInfo, nowSeconds, utf8(project))) {
        fs::remove_all(dir, ec);
        return Status{Errc::IoError, "lixeira.info"};
    }
    const std::vector<fs::path> siblings = family(project);
    if (!move_file(project, dir / project.filename())) {
        fs::remove_all(dir, ec);
        return Status{Errc::IoError, "mover o projeto"};
    }
    for (const fs::path& s : siblings) (void)move_file(s, dir / s.filename());
    if (!thumbsDirectory.empty()) {
        const fs::path thumb = path_of(thumbsDirectory) / (stem + ".jpg");
        if (fs::is_regular_file(thumb, ec) && !ec) (void)move_file(thumb, dir / thumb.filename());
        ec.clear();
    }
    if (!read_entry(dir, out)) return Status{Errc::IoError, "entrada da lixeira"};
    return OkStatus;
}

Status list(const std::string& trashDirectory, std::vector<Entry>& out) noexcept {
    out.clear();
    if (trashDirectory.empty()) return Status{Errc::InvalidArgument};
    std::error_code ec;
    const fs::path root = path_of(trashDirectory);
    if (!fs::exists(root, ec)) return OkStatus;   // lixeira vazia (nunca usada)
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        Entry e;
        if (read_entry(it->path(), e)) out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) {
        return a.deletedAt != b.deletedAt ? a.deletedAt > b.deletedAt : a.id > b.id;
    });
    return ec ? Status{Errc::IoError, "lixeira ilegivel"} : OkStatus;
}

Status restore(const std::string& trashDirectory, const std::string& id, const std::string& thumbsDirectory,
               std::string& restoredPath) noexcept {
    restoredPath.clear();
    if (!safe_id(id)) return Status{Errc::InvalidArgument};
    const fs::path dir = path_of(trashDirectory) / path_of(id);
    Entry e;
    if (!read_entry(dir, e)) return Status{Errc::NotFound, "entrada da lixeira"};
    const fs::path original = path_of(e.originalPath);
    // Volta para a pasta de projetos DONA desta lixeira (a mãe dela), não para o
    // caminho gravado: no iOS o contêiner do app muda de caminho numa
    // atualização, e o caminho antigo nem existe mais. Do original só o nome.
    std::error_code ec;
    fs::path trashRoot = fs::absolute(path_of(trashDirectory), ec).lexically_normal();
    if (trashRoot.filename().empty()) trashRoot = trashRoot.parent_path();   // "…/lixeira/"
    const fs::path folder = trashRoot.parent_path();
    fs::create_directories(folder, ec);
    ec.clear();
    // Nome livre: o original, ou "<nome> (2)", "(3)"… (outro projeto já pode ter o nome).
    const std::string oldName = utf8(original.filename());
    const std::string oldStem = utf8(original.stem());
    const std::string ext = utf8(original.extension());
    std::string stem = oldStem;
    for (int n = 2; fs::exists(folder / (stem + ext), ec) && n < 10000; ++n) stem = oldStem + " (" + std::to_string(n) + ")";
    ec.clear();
    const fs::path target = folder / (stem + ext);
    const std::string newName = utf8(target.filename());
    if (!move_file(path_of(e.projectFile), target)) return Status{Errc::IoError, "restaurar o projeto"};
    // Cópias e sidecar: `<nome>.aurea.x` → `<nome novo>.aurea.x`; a miniatura segue o nome.
    std::vector<fs::path> rest;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) rest.push_back(it->path());
    ec.clear();
    for (const fs::path& p : rest) {
        const std::string name = utf8(p.filename());
        if (name == kInfo) continue;
        if (name.size() > oldName.size() && name.compare(0, oldName.size() + 1, oldName + ".") == 0) {
            (void)move_file(p, folder / (newName + name.substr(oldName.size())));
        } else if (name == oldStem + ".jpg" && !thumbsDirectory.empty()) {
            const fs::path thumbs = path_of(thumbsDirectory);
            fs::create_directories(thumbs, ec);
            ec.clear();
            fs::remove(thumbs / (stem + ".jpg"), ec);
            ec.clear();
            (void)move_file(p, thumbs / (stem + ".jpg"));
        }
    }
    fs::remove_all(dir, ec);
    restoredPath = utf8(target);
    return OkStatus;
}

Status remove(const std::string& trashDirectory, const std::string& id, u64* freedBytes) noexcept {
    if (freedBytes) *freedBytes = 0;
    if (!safe_id(id)) return Status{Errc::InvalidArgument};
    const fs::path dir = path_of(trashDirectory) / path_of(id);
    std::error_code ec;
    // Só entrada de verdade: pasta comum (não link) com o lixeira.info.
    if (!fs::is_directory(fs::symlink_status(dir, ec)) || ec) return Status{Errc::NotFound, "entrada da lixeira"};
    if (!fs::is_regular_file(dir / kInfo, ec) || ec) return Status{Errc::NotFound, "entrada da lixeira"};
    const u64 bytes = bytes_of(dir);
    fs::remove_all(dir, ec);
    if (ec) return Status{Errc::IoError, "apagar da lixeira"};
    if (freedBytes) *freedBytes = bytes;
    return OkStatus;
}

std::vector<Entry> expired(const std::vector<Entry>& entries, i64 nowSeconds, i64 keepDays) noexcept {
    std::vector<Entry> out;
    const i64 limit = keepDays * 24 * 3600;
    for (const Entry& e : entries)
        if (nowSeconds - e.deletedAt >= limit) out.push_back(e);
    return out;
}

} // namespace aurea::storage::trash
