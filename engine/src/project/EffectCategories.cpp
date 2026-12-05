#include "aurea/project/EffectCategories.hpp"

#include "aurea/project/FileIO.hpp"
#include "aurea/project/Presets.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace aurea::effect_categories {
namespace {

constexpr usize kMaxCategories = 64;
constexpr usize kMaxItems = 1024;
constexpr usize kMaxNameCharacters = 64;
constexpr usize kMaxRequestBytes = 16 * 1024;
constexpr usize kMaxFileBytes = 1024 * 1024;
constexpr std::string_view kIdPrefix = "custom-";
constexpr u32 kFileVersion = 1;

struct Category {
    std::string id;
    std::string name;
    std::vector<u32> items;
};

using Categories = std::vector<Category>;
std::mutex g_categoriesMutex;

std::string_view string_field(const json::Value& object, std::string_view key) {
    const auto* value = object.get(key);
    return value && value->is_string() ? std::string_view(value->string) : std::string_view{};
}

bool read_codepoint(std::string_view text, usize& offset, u32& codepoint) noexcept {
    const u8 head = static_cast<u8>(text[offset++]);
    codepoint = head;
    if (head < 0x80) return true;
    if (head < 0xc2 || head > 0xf4) return false;
    const usize tails = head < 0xe0 ? 1 : head < 0xf0 ? 2 : 3;
    if (tails > text.size() - offset) return false;
    codepoint &= 0x7fu >> (tails + 1);
    for (usize i = 0; i < tails; ++i) {
        const u8 tail = static_cast<u8>(text[offset++]);
        if ((tail & 0xc0) != 0x80) return false;
        codepoint = (codepoint << 6) | (tail & 0x3f);
    }
    return codepoint >= (tails == 1 ? 0x80u : tails == 2 ? 0x800u : 0x10000u) &&
           codepoint <= 0x10ffff && (codepoint < 0xd800 || codepoint > 0xdfff);
}

bool is_space(u32 codepoint) noexcept {
    return codepoint == ' ' || (codepoint >= 0x09 && codepoint <= 0x0d) ||
           codepoint == 0x85 || codepoint == 0xa0 || codepoint == 0x1680 ||
           (codepoint >= 0x2000 && codepoint <= 0x200a) ||
           codepoint == 0x2028 || codepoint == 0x2029 || codepoint == 0x202f ||
           codepoint == 0x205f || codepoint == 0x3000;
}

std::string_view normalized_name(std::string_view text) noexcept {
    if (text.size() > kMaxRequestBytes) return {};
    usize first = text.size();
    usize last = 0;
    usize count = 0;
    usize length = 0;
    bool lineBreak = false;
    for (usize offset = 0; offset < text.size(); ) {
        const usize start = offset;
        u32 codepoint = 0;
        if (!read_codepoint(text, offset, codepoint)) return {};
        const bool space = is_space(codepoint);
        if (!space && (codepoint < 0x20 || (codepoint >= 0x7f && codepoint <= 0x9f))) return {};
        if (space && first == text.size()) continue;
        if (first == text.size()) first = start;
        ++count;
        if (space && (codepoint < 0x20 || codepoint == 0x85 || codepoint == 0x2028 || codepoint == 0x2029))
            lineBreak = true;
        if (!space) {
            if (lineBreak) return {};
            last = offset;
            length = count;
        }
    }
    if (last == 0 || length > kMaxNameCharacters) return {};
    return text.substr(first, last - first);
}

bool same_name(std::string_view a, std::string_view b) noexcept {
    const auto fold_ascii = [](char byte) { return byte >= 'A' && byte <= 'Z' ? byte + ('a' - 'A') : byte; };
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [&](char x, char y) { return fold_ascii(x) == fold_ascii(y); });
}

bool read_items(const json::Value* list, std::vector<u32>& items) {
    if (!list || !list->is_array() || list->array.size() > kMaxItems) return false;
    items.reserve(list->array.size());
    for (const auto& number : list->array) {
        if (!number.is_number() || !std::isfinite(number.number) || number.number < 1 ||
            number.number > std::numeric_limits<u32>::max() || number.number != std::floor(number.number)) return false;
        items.push_back(static_cast<u32>(number.number));
    }
    return true;
}

bool valid_id(std::string_view value) noexcept {
    if (!value.starts_with(kIdPrefix)) return false;
    value.remove_prefix(kIdPrefix.size());
    return !value.empty() && value.size() <= 10 && value.front() != '0' &&
           std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool read_file(const std::string& path, Categories& categories) {
    if (path.empty()) return false;
    std::error_code error;
    const auto stat = std::filesystem::symlink_status(std::filesystem::path(std::u8string(path.begin(), path.end())), error);
    if (error == std::errc::no_such_file_or_directory || (!error && !std::filesystem::exists(stat))) return true;
    if (error || !std::filesystem::is_regular_file(stat)) return false;
    std::vector<u8> bytes;
    if (!fileio::read_all(path, bytes, kMaxFileBytes) || bytes.empty()) return false;

    json::Value root;
    if (!json::parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), root) ||
        !root.is_object()) return false;
    const auto* version = root.get("version");
    const auto* array = root.get("categories");
    if (!version || !version->is_number() || version->number != kFileVersion ||
        !array || !array->is_array() || array->array.size() > kMaxCategories) return false;

    Categories parsed;
    for (const auto& item : array->array) {
        if (!item.is_object()) return false;
        const auto id = string_field(item, "id");
        const auto name = normalized_name(string_field(item, "name"));
        if (!valid_id(id) || name.empty() || std::any_of(parsed.begin(), parsed.end(), [&](const Category& old) {
                return old.id == id || same_name(old.name, name);
            })) return false;
        Category category{std::string(id), std::string(name), {}};
        if (!read_items(item.get("items"), category.items)) return false;
        const std::unordered_set<u32> unique(category.items.begin(), category.items.end());
        if (unique.size() != category.items.size()) return false;
        parsed.push_back(std::move(category));
    }
    categories = std::move(parsed);
    return true;
}

void write_categories(json::Writer& output, const Categories& categories) {
    output.key("categories").begin_array();
    for (const auto& category : categories) {
        output.begin_object().key("id").value(category.id).key("name").value(category.name).key("items").begin_array();
        for (u32 item : category.items) output.value(item);
        output.end_array().end_object();
    }
    output.end_array();
}

std::string reply(const Categories& categories, const char* error = nullptr, std::string_view created = {}) {
    json::Writer output;
    output.begin_object().key("ok").value(error == nullptr);
    if (error) output.key("error").value(error);
    if (!created.empty()) output.key("id").value(created);
    write_categories(output, categories);
    return output.end_object().str();
}

bool write_file(const std::string& path, const Categories& categories) {
    json::Writer output;
    output.begin_object().key("version").value(kFileVersion);
    write_categories(output, categories);
    const auto& serialized = output.end_object().str();
    return serialized.size() <= kMaxFileBytes && fileio::write_atomic(path, serialized.data(), serialized.size()).ok();
}

} // namespace

std::string handle(const std::string& documentsDirectory, std::string_view request) {
    std::lock_guard lock(g_categoriesMutex);
    std::string path = documentsDirectory;
    if (!path.empty()) {
        if (path.back() != '/' && path.back() != '\\') path += '/';
        path += kFileName;
    }
    Categories categories;
    if (!read_file(path, categories)) return reply(categories, "storage");

    json::Value command;
    if (request.size() > kMaxRequestBytes || !json::parse(request, command) || !command.is_object())
        return reply(categories, "invalid");
    const auto operation = string_field(command, "op");
    if (operation == "list") return reply(categories);

    if (operation == "create") {
        const auto name = normalized_name(string_field(command, "name"));
        if (name.empty()) return reply(categories, "invalid_name");
        if (std::any_of(categories.begin(), categories.end(), [&](const Category& category) {
                return same_name(category.name, name);
            })) return reply(categories, "duplicate_name");
        if (categories.size() >= kMaxCategories) return reply(categories, "limit");

        // Choose a free ID while holding the same lock as the atomic write.
        auto next = categories.size() + 1;
        std::string id;
        do { id = std::string(kIdPrefix) + std::to_string(next++); }
        while (std::any_of(categories.begin(), categories.end(), [&](const Category& category) { return category.id == id; }));
        categories.push_back({id, std::string(name), {}});
        if (write_file(path, categories)) return reply(categories, nullptr, id);
        categories.pop_back();
        return reply(categories, "storage");
    }

    const bool add = operation == "add";
    const bool remove = operation == "remove";
    const bool reorder = operation == "reorder";
    if (!add && !remove && !reorder) return reply(categories, "invalid");
    const auto id = string_field(command, "id");
    const auto category = std::find_if(categories.begin(), categories.end(), [&](const Category& entry) { return entry.id == id; });
    if (category == categories.end()) return reply(categories, "not_found");

    std::vector<u32> items;
    if (!read_items(command.get("items"), items)) return reply(categories, reorder ? "invalid_order" : "invalid");
    std::vector<u32> next = category->items;
    if (reorder) {
        if (items.size() != next.size() || !std::is_permutation(items.begin(), items.end(), next.begin()))
            return reply(categories, "invalid_order");
        next.swap(items);
    } else if (add) {
        std::unordered_set<u32> seen(next.begin(), next.end());
        for (u32 item : items) if (seen.insert(item).second) next.push_back(item);
        if (next.size() > kMaxItems) return reply(categories, "limit");
    } else {
        const std::unordered_set<u32> removed(items.begin(), items.end());
        std::erase_if(next, [&](u32 item) { return removed.contains(item); });
    }
    if (next == category->items) return reply(categories);

    category->items.swap(next);
    if (write_file(path, categories)) return reply(categories);
    category->items.swap(next);
    return reply(categories, "storage");
}

} // namespace aurea::effect_categories
