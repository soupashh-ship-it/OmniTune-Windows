#include "core/HomeLayout.h"

#include "core/Util.h"

#include <windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>

namespace ot::core {

using nlohmann::json;

namespace {

bool atomicWriteFile(const std::filesystem::path& path, const std::string& content) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    const std::filesystem::path tmp = path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) return false;
    }
    return ::MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

} // namespace

std::vector<std::string> HomeLayoutConfig::defaultShelfOrder() {
    return {"pins", "daylist", "coming-soon", "recent", "discover", "playlists"};
}

void HomeLayoutConfig::normalizeOrder() {
    const auto defs = defaultShelfOrder();
    if (shelfOrder.empty()) {
        shelfOrder = defs;
        return;
    }
    for (const auto& d : defs) {
        if (std::find(shelfOrder.begin(), shelfOrder.end(), d) == shelfOrder.end()) {
            shelfOrder.push_back(d);
        }
    }
}

bool HomeLayoutConfig::isShelfVisible(std::string_view id) const {
    return std::find(hiddenShelves.begin(), hiddenShelves.end(), id) == hiddenShelves.end();
}

void HomeLayoutConfig::setShelfVisible(std::string_view id, bool visible) {
    if (visible) {
        hiddenShelves.erase(std::remove(hiddenShelves.begin(), hiddenShelves.end(), id), hiddenShelves.end());
    } else if (isShelfVisible(id)) {
        hiddenShelves.emplace_back(id);
    }
}

void HomeLayoutConfig::moveShelf(std::string_view id, int delta) {
    normalizeOrder();
    auto it = std::find(shelfOrder.begin(), shelfOrder.end(), id);
    if (it == shelfOrder.end()) return;
    const int idx = static_cast<int>(it - shelfOrder.begin());
    const int target = std::clamp(idx + delta, 0, static_cast<int>(shelfOrder.size()) - 1);
    if (idx == target) return;
    std::string val = std::move(shelfOrder[static_cast<std::size_t>(idx)]);
    shelfOrder.erase(shelfOrder.begin() + idx);
    shelfOrder.insert(shelfOrder.begin() + target, std::move(val));
}

bool HomeLayoutConfig::isPinned(std::string_view kind, std::string_view id) const {
    return std::any_of(pins.begin(), pins.end(), [&](const HomePin& p) { return p.kind == kind && p.id == id; });
}

bool HomeLayoutConfig::togglePin(HomePin pin) {
    auto it = std::find_if(pins.begin(), pins.end(), [&](const HomePin& p) {
        return p.kind == pin.kind && p.id == pin.id;
    });
    if (it != pins.end()) {
        pins.erase(it);
        return false;
    }
    pins.insert(pins.begin(), std::move(pin));
    return true;
}

bool HomeLayoutConfig::load(const std::filesystem::path& file) {
    shelfOrder = defaultShelfOrder();
    hiddenShelves.clear();
    pins.clear();
    const auto text = readFileUtf8(file);
    if (!text) return false;
    const json doc = json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;
    if (doc.contains("shelfOrder") && doc["shelfOrder"].is_array()) {
        shelfOrder.clear();
        for (const auto& s : doc["shelfOrder"])
            if (s.is_string()) shelfOrder.push_back(s.get<std::string>());
    }
    if (doc.contains("hiddenShelves") && doc["hiddenShelves"].is_array()) {
        for (const auto& s : doc["hiddenShelves"])
            if (s.is_string()) hiddenShelves.push_back(s.get<std::string>());
    }
    if (doc.contains("pins") && doc["pins"].is_array()) {
        for (const auto& j : doc["pins"]) {
            if (!j.is_object()) continue;
            HomePin p;
            p.kind = j.value("kind", std::string());
            p.id = j.value("id", std::string());
            p.title = j.value("title", std::string());
            p.subtitle = j.value("subtitle", std::string());
            p.cover = j.value("cover", std::string());
            if (!p.kind.empty() && !p.id.empty()) pins.push_back(std::move(p));
        }
    }
    normalizeOrder();
    return true;
}

bool HomeLayoutConfig::save(const std::filesystem::path& file) const {
    json pinArr = json::array();
    for (const auto& p : pins) {
        pinArr.push_back({{"kind", p.kind}, {"id", p.id}, {"title", p.title},
                          {"subtitle", p.subtitle}, {"cover", p.cover}});
    }
    json doc{
        {"version", 1},
        {"shelfOrder", shelfOrder},
        {"hiddenShelves", hiddenShelves},
        {"pins", std::move(pinArr)}
    };
    return atomicWriteFile(file, doc.dump(2));
}

} // namespace ot::core
