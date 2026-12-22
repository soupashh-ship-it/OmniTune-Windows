// Type-safe nlohmann::json field getters that never throw type_error when a key exists with an unexpected type.
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace ot::core {

inline std::string jsonStr(const nlohmann::json& obj, const char* key, std::string_view def = {}) {
    if (!obj.is_object() || !key) return std::string(def);
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_string()) ? it->get<std::string>() : std::string(def);
}

inline int jsonInt(const nlohmann::json& obj, const char* key, int def = 0) {
    if (!obj.is_object() || !key) return def;
    const auto it = obj.find(key);
    if (it == obj.end()) return def;
    if (it->is_number_integer() || it->is_number_unsigned()) return it->get<int>();
    return def;
}

inline int64_t jsonInt64(const nlohmann::json& obj, const char* key, int64_t def = 0) {
    if (!obj.is_object() || !key) return def;
    const auto it = obj.find(key);
    if (it == obj.end()) return def;
    if (it->is_number_integer() || it->is_number_unsigned()) return it->get<int64_t>();
    return def;
}

inline uint64_t jsonUint64(const nlohmann::json& obj, const char* key, uint64_t def = 0) {
    if (!obj.is_object() || !key) return def;
    const auto it = obj.find(key);
    if (it == obj.end()) return def;
    if (it->is_number_unsigned()) return it->get<uint64_t>();
    if (it->is_number_integer()) {
        const int64_t v = it->get<int64_t>();
        return v >= 0 ? static_cast<uint64_t>(v) : def;
    }
    return def;
}

inline double jsonDouble(const nlohmann::json& obj, const char* key, double def = 0.0) {
    if (!obj.is_object() || !key) return def;
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_number()) ? it->get<double>() : def;
}

inline float jsonFloat(const nlohmann::json& obj, const char* key, float def = 0.0f) {
    if (!obj.is_object() || !key) return def;
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_number()) ? static_cast<float>(it->get<double>()) : def;
}

inline bool jsonBool(const nlohmann::json& obj, const char* key, bool def = false) {
    if (!obj.is_object() || !key) return def;
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_boolean()) ? it->get<bool>() : def;
}

} // namespace ot::core
