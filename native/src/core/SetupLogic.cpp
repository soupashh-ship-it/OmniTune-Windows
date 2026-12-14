#include "core/SetupLogic.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace ot::core {

namespace {

std::string upper(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return out;
}

bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) {
    if (text.size() < prefix.size()) return false;
    return upper(text.substr(0, prefix.size())) == upper(prefix);
}

std::string trimQuotes(std::string value) {
    while (!value.empty() && (value.front() == '"' || value.front() == ' ')) value.erase(value.begin());
    while (!value.empty() && (value.back() == '"' || value.back() == ' ')) value.pop_back();
    return value;
}

std::vector<long long> versionParts(std::string_view version) {
    // Drop leading v/V, then metadata (+) and pre-release (-) suffixes.
    std::string text(version);
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) text.erase(0, 1);
    if (const auto plus = text.find('+'); plus != std::string::npos) text.erase(plus);
    if (const auto dash = text.find('-'); dash != std::string::npos) text.erase(dash);

    std::vector<long long> parts;
    std::stringstream stream(text);
    std::string segment;
    while (std::getline(stream, segment, '.')) {
        long long value = 0;
        try {
            value = std::stoll(segment);
        } catch (...) {
            value = 0;
        }
        parts.push_back(value);
    }
    return parts;
}

} // namespace

SetupParseResult parseSetupArgs(const std::vector<std::string>& rawArgs) {
    SetupParseResult result;
    SetupArgs& args = result.args;

    for (std::size_t i = 0; i < rawArgs.size(); ++i) {
        const std::string& arg = rawArgs[i];
        if (arg.empty()) continue;

        if (startsWithIgnoreCase(arg, "/D=") || startsWithIgnoreCase(arg, "-D=")) {
            // /D= consumes the rest of the command line, exactly like v0.2.1.
            std::string joined;
            for (std::size_t j = i; j < rawArgs.size(); ++j) {
                if (!joined.empty()) joined.push_back(' ');
                joined += rawArgs[j];
            }
            const std::string value = trimQuotes(joined.substr(3));
            if (value.empty()) {
                result.error = "/D=";
                return result;
            }
            args.dir = value;
            break;
        }

        if (startsWithIgnoreCase(arg, "/LANG=") || startsWithIgnoreCase(arg, "--LANG=")) {
            args.lang = trimQuotes(arg.substr(arg.find('=') + 1));
            continue;
        }

        if (upper(arg) == "--SCREENSHOT") {
            if (i + 1 >= rawArgs.size() || rawArgs[i + 1].empty()) {
                result.error = "--screenshot";
                return result;
            }
            args.screenshotDir = rawArgs[++i];
            continue;
        }

        if (arg[0] != '/' && arg[0] != '-') {
            result.error = arg;
            return result;
        }

        const std::string key = upper(std::string(arg.begin() + 1, arg.end()));
        if (key == "S" || key == "SILENT" || key == "QUIET") {
            args.silent = true;
        } else if (key == "DESKTOP") {
            args.desktop = true;
        } else if (key == "NOSTARTMENU") {
            args.noStartMenu = true;
        } else if (key == "AUTOSTART") {
            args.autostart = true;
        } else if (key == "LAUNCH") {
            args.launch = true;
        } else if (key == "UNINSTALL") {
            args.uninstall = true;
        } else if (key == "REMOVEDATA") {
            args.removeData = true;
        } else if (key == "UPDATED") {
            args.updated = true;
        } else if (key == "?" || key == "H" || key == "HELP") {
            args.help = true;
        } else {
            result.error = arg;
            return result;
        }
    }

    if (args.removeData && !args.uninstall) {
        result.error = "/REMOVEDATA requires /UNINSTALL";
        return result;
    }
    if (args.uninstall && !args.dir.empty()) {
        result.error = "/D= cannot be combined with /UNINSTALL";
        return result;
    }

    result.ok = true;
    return result;
}

int compareVersions(std::string_view a, std::string_view b) {
    const auto left = versionParts(a);
    const auto right = versionParts(b);
    const std::size_t count = std::max(left.size(), right.size());
    for (std::size_t i = 0; i < count; ++i) {
        const long long l = i < left.size() ? left[i] : 0;
        const long long r = i < right.size() ? right[i] : 0;
        if (l != r) return l < r ? -1 : 1;
    }

    // Same numeric version: a pre-release sorts before the release.
    const auto hasPreRelease = [](std::string_view v) {
        return v.find('-') != std::string_view::npos;
    };
    if (hasPreRelease(a) != hasPreRelease(b)) return hasPreRelease(a) ? -1 : 1;
    return 0;
}

std::string normalizeVersion(std::string_view version) {
    std::string text(version);
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) text.erase(0, 1);
    if (const auto plus = text.find('+'); plus != std::string::npos) text.erase(plus);
    return text;
}

bool isPathInside(const fs::path& root, const fs::path& candidate) {
    std::error_code ec;
    fs::path normalizedRoot = fs::absolute(root, ec).lexically_normal();
    if (ec) return false;
    fs::path normalizedCandidate = fs::absolute(candidate, ec).lexically_normal();
    if (ec) return false;

    std::wstring rootText = normalizedRoot.wstring();
    if (!rootText.empty() && rootText.back() != fs::path::preferred_separator) rootText.push_back(fs::path::preferred_separator);

    std::wstring candidateText = normalizedCandidate.wstring();
    if (candidateText.size() < rootText.size()) return false;
    if (_wcsicmp(candidateText.substr(0, rootText.size()).c_str(), rootText.c_str()) != 0) return false;
    // Reject the root itself: an entry must resolve to a file/dir strictly inside it.
    return candidateText.size() > rootText.size();
}

} // namespace ot::core
