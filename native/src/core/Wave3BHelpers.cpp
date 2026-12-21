#include "core/Wave3BHelpers.h"

#include "core/Util.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>

namespace ot::core {

namespace {

int64_t civilToDays(int y, int m, int d) noexcept {
    // Howard Hinnant's civil-from-days algorithm (proleptic Gregorian).
    y -= (m <= 2) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153u * static_cast<unsigned>(m + (m > 2 ? -3 : 9)) + 2u) / 5u + static_cast<unsigned>(d) - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097LL + static_cast<int64_t>(doe) - 719468LL;
}

std::wstring toLowerAsciiAndTurkish(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        if (ch >= L'A' && ch <= L'Z') out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        else if (ch == L'\u00DC') out.push_back(L'\u00FC'); // Ü -> ü
        else if (ch == L'\u0130') out.push_back(L'i');      // İ -> i
        else out.push_back(ch);
    }
    return out;
}

} // namespace

float computeSystemCaptionWidthDip(void* hwnd, float dpiScale) {
    const float scale = (std::isfinite(dpiScale) && dpiScale > 0.1f) ? dpiScale : 1.0f;
    float widthDip = 120.0f;
    if (hwnd) {
        using DwmGetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, PVOID, DWORD);
        if (HMODULE dwm = ::GetModuleHandleW(L"dwmapi.dll")) {
            auto fn = reinterpret_cast<DwmGetWindowAttributeFn>(::GetProcAddress(dwm, "DwmGetWindowAttribute"));
            if (fn) {
                RECT rc{};
                constexpr DWORD kDwmwaCaptionButtonBounds = 5;
                if (SUCCEEDED(fn(reinterpret_cast<HWND>(hwnd), kDwmwaCaptionButtonBounds, &rc, sizeof(rc)))) {
                    const float measured = static_cast<float>(rc.right - rc.left) / scale;
                    if (measured >= 80.0f && measured <= 260.0f) {
                        widthDip = measured;
                    }
                }
            }
        }
    }
    return std::clamp(widthDip, 96.0f, 220.0f);
}

void RouteHistory::setCurrent(int route, std::string entityId, float scrollY) {
    current_ = {route, std::move(entityId), (std::max)(0.0f, scrollY)};
    initialized_ = true;
}

void RouteHistory::push(int newRoute, std::string newEntityId, float currentScrollY) {
    if (!initialized_) {
        setCurrent(newRoute, std::move(newEntityId), 0.0f);
        return;
    }
    if (current_.route == newRoute && current_.entityId == newEntityId) {
        current_.scrollY = (std::max)(0.0f, currentScrollY);
        return;
    }
    current_.scrollY = (std::max)(0.0f, currentScrollY);
    back_.push_back(current_);
    if (back_.size() > kMaxDepth) back_.erase(back_.begin());
    forward_.clear();
    current_ = {newRoute, std::move(newEntityId), 0.0f};
}

bool RouteHistory::goBack(float currentScrollY, RouteHistoryEntry& out) {
    if (back_.empty()) return false;
    current_.scrollY = (std::max)(0.0f, currentScrollY);
    forward_.push_back(current_);
    if (forward_.size() > kMaxDepth) forward_.erase(forward_.begin());
    current_ = back_.back();
    back_.pop_back();
    out = current_;
    return true;
}

bool RouteHistory::goForward(float currentScrollY, RouteHistoryEntry& out) {
    if (forward_.empty()) return false;
    current_.scrollY = (std::max)(0.0f, currentScrollY);
    back_.push_back(current_);
    if (back_.size() > kMaxDepth) back_.erase(back_.begin());
    current_ = forward_.back();
    forward_.pop_back();
    out = current_;
    return true;
}

void RouteHistory::retarget(int route, std::string entityId, float scrollY) {
    current_.route = route;
    current_.entityId = std::move(entityId);
    current_.scrollY = (std::max)(0.0f, scrollY);
    initialized_ = true;
}

LegacySpotifyMigrationResult migrateLegacySpotifyArtifacts(const std::filesystem::path& dataDir,
                                                           bool alreadyCompletedOnboarding) {
    LegacySpotifyMigrationResult res;
    res.shouldShowConnectWelcome = !alreadyCompletedOnboarding;
    if (dataDir.empty()) return res;

    static constexpr std::array<const char*, 5> kLegacyFiles{{
        "spotify_token.json",
        "spotify_session.json",
        "sp_dc.bin",
        "spotify_cookies.dat",
        "legacy_spotify_auth.json",
    }};
    std::error_code ec;
    for (const char* name : kLegacyFiles) {
        const auto path = dataDir / name;
        if (std::filesystem::is_regular_file(path, ec)) {
            res.legacyDetected = true;
            if (std::filesystem::remove(path, ec)) {
                res.removedFiles++;
                res.cleanedNames.emplace_back(name);
            }
        }
    }
    if (res.legacyDetected) {
        res.shouldShowConnectWelcome = true;
    }
    return res;
}

TrackSkipReason evaluateTrackSkip(const TrackFilterContext& ctx) noexcept {
    if (ctx.blacklisted) return TrackSkipReason::Blacklisted;
    if (ctx.snoozed) return TrackSkipReason::Snoozed;
    if (ctx.skipExplicit && ctx.isExplicit) return TrackSkipReason::Explicit;
    if (ctx.hideAiTracks && ctx.artistIsAi && !ctx.userCorrectedNotAi) return TrackSkipReason::AiBlocked;
    return TrackSkipReason::None;
}

bool shouldHideArtistTrack(const TrackFilterContext& ctx) noexcept {
    if (ctx.hideAiTracks && ctx.artistIsAi && !ctx.userCorrectedNotAi) return true;
    if (ctx.blacklisted) return true;
    return false;
}

ParsedLibraryFilter parseLibraryFilterQuery(std::wstring_view rawQuery) {
    ParsedLibraryFilter out;
    size_t i = 0;
    const size_t n = rawQuery.size();
    while (i < n) {
        while (i < n && (rawQuery[i] == L' ' || rawQuery[i] == L'\t')) ++i;
        if (i >= n) break;
        const size_t start = i;
        while (i < n && rawQuery[i] != L' ' && rawQuery[i] != L'\t') ++i;
        const std::wstring_view token = rawQuery.substr(start, i - start);
        const std::wstring lower = toLowerAsciiAndTurkish(token);

        std::wstring tag;
        if (lower.starts_with(L"genre:")) {
            tag = lower.substr(6);
        } else if (lower.starts_with(L"t\u00FCr:")) {
            tag = lower.substr(4);
        } else if (lower.starts_with(L"tur:")) {
            tag = lower.substr(4);
        }
        if (!tag.empty()) {
            out.genreTags.push_back(std::move(tag));
        } else if (!lower.starts_with(L"genre:") && !lower.starts_with(L"t\u00FCr:") && !lower.starts_with(L"tur:")) {
            if (!out.freeText.empty()) out.freeText.push_back(L' ');
            out.freeText.append(token);
        }
    }
    return out;
}

bool matchesGenreTags(const std::vector<std::wstring>& requiredTags, std::wstring_view itemGenres) {
    if (requiredTags.empty()) return true;
    if (itemGenres.empty()) return false;
    const std::wstring folded = toLowerAsciiAndTurkish(itemGenres);
    for (const auto& tag : requiredTags) {
        if (folded.find(tag) == std::wstring::npos) return false;
    }
    return true;
}

bool parseIsoDateYmd(std::string_view iso, int& year, int& month, int& day) noexcept {
    if (iso.size() < 4) return false;
    auto parseDigits = [](std::string_view s, int& v) -> bool {
        if (s.empty()) return false;
        int acc = 0;
        for (char c : s) {
            if (c < '0' || c > '9') return false;
            acc = acc * 10 + (c - '0');
        }
        v = acc;
        return true;
    };
    if (!parseDigits(iso.substr(0, 4), year) || year < 1900 || year > 2200) return false;
    if (iso.size() == 4) {
        month = 1;
        day = 1;
        return true;
    }
    if (iso.size() >= 10 && iso[4] == '-' && iso[7] == '-') {
        if (!parseDigits(iso.substr(5, 2), month) || !parseDigits(iso.substr(8, 2), day)) return false;
        if (month < 1 || month > 12 || day < 1 || day > 31) return false;
        return true;
    }
    if (iso.size() >= 7 && iso[4] == '-') {
        if (!parseDigits(iso.substr(5, 2), month)) return false;
        day = 1;
        return month >= 1 && month <= 12;
    }
    return false;
}

int daysSinceIsoDate(std::string_view releaseIso, std::string_view todayIso) noexcept {
    int ry = 0, rm = 0, rd = 0;
    int ty = 0, tm = 0, td = 0;
    if (!parseIsoDateYmd(releaseIso, ry, rm, rd)) return -1;
    if (!parseIsoDateYmd(todayIso, ty, tm, td)) return -1;
    const int64_t diff = civilToDays(ty, tm, td) - civilToDays(ry, rm, rd);
    if (diff < 0 || diff > 365000) return -1;
    return static_cast<int>(diff);
}

bool isFutureReleaseDate(std::string_view releaseIso, std::string_view todayIso) noexcept {
    int ry = 0, rm = 0, rd = 0;
    int ty = 0, tm = 0, td = 0;
    if (!parseIsoDateYmd(releaseIso, ry, rm, rd)) return false;
    if (!parseIsoDateYmd(todayIso, ty, tm, td)) return false;
    return civilToDays(ry, rm, rd) > civilToDays(ty, tm, td);
}

bool isReleaseNewWithinDays(std::string_view releaseIso, std::string_view todayIso, int maxDays) noexcept {
    if (releaseIso.size() < 10) return false; // Year-only dates shouldn't falsely trigger a 30-day NEW pill
    const int days = daysSinceIsoDate(releaseIso, todayIso);
    return days >= 0 && days <= maxDays;
}

std::string todayIsoDateUtc() {
    std::time_t now = std::time(nullptr);
    std::tm utc{};
    gmtime_s(&utc, &now);
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday);
    return std::string(buf);
}

} // namespace ot::core
