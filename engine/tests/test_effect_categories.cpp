#include "TestFramework.hpp"

#include "aurea/project/EffectCategories.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/project/Presets.hpp"

#include <chrono>
#include <filesystem>
#include <initializer_list>
#include <string>

using namespace aurea;

namespace {

struct CategoriesRig {
    std::filesystem::path directory;
    std::string directoryUtf8;
    std::string file;

    CategoriesRig() {
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        directory = std::filesystem::temp_directory_path() / ("aurea-effect-categories-" + std::to_string(now));
        AUREA_CHECK(std::filesystem::create_directory(directory));
        const auto utf8 = directory.u8string();
        directoryUtf8.assign(utf8.begin(), utf8.end());
        file = directoryUtf8 + '/' + std::string(effect_categories::kFileName);
    }

    ~CategoriesRig() {
        std::error_code ignored;
        std::filesystem::remove(directory / fileio::temp_path(effect_categories::kFileName), ignored);
        std::filesystem::remove(directory / effect_categories::kFileName, ignored);
        std::filesystem::remove(directory, ignored);
    }

    std::string call(std::string_view request = R"({"op":"list"})") const {
        return effect_categories::handle(directoryUtf8, request);
    }

    std::string items(std::string_view operation, std::string_view id, std::initializer_list<u32> values) const {
        json::Writer request;
        request.begin_object().key("op").value(operation).key("id").value(id).key("items").begin_array();
        for (u32 value : values) request.value(value);
        return call(request.end_array().end_object().str());
    }
};

json::Value parse(std::string_view text) {
    json::Value result;
    AUREA_CHECK(json::parse(text, result));
    return result;
}

std::string field(const json::Value& value, const char* key) {
    const auto* item = value.get(key);
    return item && item->is_string() ? item->string : std::string{};
}

void check_error(std::string_view response, const char* expected) {
    const auto data = parse(response);
    const auto* ok = data.get("ok");
    AUREA_CHECK(ok && ok->type == json::Value::Type::Bool && !ok->boolean);
    AUREA_CHECK(field(data, "error") == expected);
}

} // namespace

AUREA_TEST(EffectCategories, PersistsUnicodeNamesAndTrimsOutsideWhitespace) {
    CategoriesRig rig;
    AUREA_CHECK(rig.call() == R"({"ok":true,"categories":[]})");
    AUREA_CHECK(!std::filesystem::exists(rig.directory / effect_categories::kFileName));
    auto created = parse(rig.call(R"({"op":"create","name":"\u3000Luz \uD83C\uDF1F\n"})"));
    AUREA_CHECK(!field(created, "id").empty());
    AUREA_CHECK(rig.call().find("Luz \xf0\x9f\x8c\x9f") != std::string::npos);
    const auto saved = rig.call();
    check_error(rig.call(R"({"op":"create","name":"LUZ \uD83C\uDF1F"})"), "duplicate_name");
    check_error(rig.call(R"({"op":"create","name":" \u3000"})"), "invalid_name");
    check_error(rig.call(R"({"op":"create","name":"Luz\u2028Nova"})"), "invalid_name");
    AUREA_CHECK(rig.call() == saved);
    AUREA_CHECK(std::filesystem::is_regular_file(rig.directory / effect_categories::kFileName));
}

AUREA_TEST(EffectCategories, ReordersUniqueNativeAndPluginIdsWithoutChangingMembership) {
    CategoriesRig rig;
    const auto first = field(parse(rig.call(R"({"op":"create","name":"First"})")), "id");
    const auto other = field(parse(rig.call(R"({"op":"create","name":"Other"})")), "id");
    AUREA_CHECK(!first.empty() && !other.empty() && first != other);
    AUREA_CHECK(rig.items("add", first, {10, 4294967295u, 10, 30}).find("[10,4294967295,30]") != std::string::npos);
    AUREA_CHECK(rig.items("add", other, {4294967295u}).find("[4294967295]") != std::string::npos);
    const auto saved = rig.call();
    check_error(rig.items("reorder", first, {10, 4294967295u}), "invalid_order");
    check_error(rig.items("reorder", first, {10, 10, 30}), "invalid_order");
    check_error(rig.items("reorder", first, {10, 20, 30}), "invalid_order");
    check_error(rig.items("add", first, {0}), "invalid");
    AUREA_CHECK(rig.call() == saved);
    AUREA_CHECK(rig.items("reorder", first, {30, 4294967295u, 10}).find("[30,4294967295,10]") != std::string::npos);
    AUREA_CHECK(rig.items("remove", first, {4294967295u, 40}).find("[30,10]") != std::string::npos);
    AUREA_CHECK(rig.call().find("[4294967295]") != std::string::npos);
}

AUREA_TEST(EffectCategories, KeepsPriorCategoriesWhenAtomicCommitFails) {
    CategoriesRig rig;
    const auto id = field(parse(rig.call(R"({"op":"create","name":"Saved"})")), "id");
    rig.items("add", id, {12});
    const auto saved = rig.call();
    fileio::set_fault_injection({fileio::Fault::RenameFails, 0, std::string(effect_categories::kFileName)});
    const auto failed = rig.items("remove", id, {12});
    const auto injected = fileio::injected_failures();
    fileio::clear_fault_injection();
    check_error(failed, "storage");
    AUREA_CHECK(failed.find("[12]") != std::string::npos);
    AUREA_CHECK(injected == 1u);
    AUREA_CHECK(rig.call() == saved);
}

AUREA_TEST(EffectCategories, KeepsIncompatibleStorageIntact) {
    CategoriesRig rig;
    constexpr std::string_view newer = R"({"version":99,"categories":[]})";
    AUREA_CHECK(fileio::write_atomic(rig.file, newer.data(), newer.size()).ok());
    check_error(rig.call(), "storage");
    check_error(rig.call(R"({"op":"create","name":"New"})"), "storage");
    std::vector<u8> contents;
    AUREA_CHECK(fileio::read_all(rig.file, contents, 1024));
    AUREA_CHECK(std::string(contents.begin(), contents.end()) == newer);
}
