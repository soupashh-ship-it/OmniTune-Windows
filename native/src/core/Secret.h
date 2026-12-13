// DPAPI secret storage: identical container to v0.2.1 SafeStorage.WriteProtected / ReadProtected
// (CryptProtectData with CurrentUser scope, UTF-8 plaintext), so existing .dat files decrypt unchanged.
#pragma once

#include "core/AppPaths.h"

#include <optional>
#include <string>
#include <string_view>

namespace ot::core {

class Secret {
public:
    // Encrypts and writes atomically (no BOM: the payload is binary).
    static bool write(const fs::path& path, std::string_view plainTextUtf8);

    // Returns nullopt when the file is missing or DPAPI refuses it (different user/machine) - never throws.
    static std::optional<std::string> read(const fs::path& path);

    // Removes a secret file if present (used when clearing saved credentials).
    static bool remove(const fs::path& path);

    // In-memory helpers (used by tests and by the fixture generator).
    static std::optional<std::string> protect(std::string_view plainTextUtf8);
    static std::optional<std::string> unprotect(std::string_view blob);
};

} // namespace ot::core
