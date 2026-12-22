#include "updater/Updater.h"

#include "core/Http.h"
#include "core/SetupLogic.h"
#include "core/Util.h"
#include "setup/SetupPayload.h"

#include <nlohmann/json.hpp>

#include <windows.h>
#include <shellapi.h>
#include <winver.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <unordered_map>

#pragma comment(lib, "version.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "crypt32.lib")

namespace ot::updater {
namespace {

namespace fs = std::filesystem;

std::mutex& verifiedZipMutex() {
    static std::mutex mu;
    return mu;
}

std::unordered_map<std::wstring, std::array<uint8_t, 32>>& verifiedZipDigests() {
    static std::unordered_map<std::wstring, std::array<uint8_t, 32>> map;
    return map;
}

std::wstring normalizedKey(const fs::path& p) {
    std::error_code ec;
    fs::path abs = fs::absolute(p, ec);
    std::wstring s = (ec ? p : abs).lexically_normal().wstring();
    for (wchar_t& ch : s) {
        if (ch == L'/') ch = L'\\';
        ch = static_cast<wchar_t>(::towlower(ch));
    }
    return s;
}

bool constantTimeDigestEquals(const std::array<uint8_t, 32>& a, const std::array<uint8_t, 32>& b) {
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

void recordVerifiedZipSetup(const fs::path& setupExe, const std::array<uint8_t, 32>& digest) {
    std::lock_guard<std::mutex> lock(verifiedZipMutex());
    auto& map = verifiedZipDigests();
    if (map.size() >= 16) map.clear();
    map[normalizedKey(setupExe)] = digest;
}

bool consumeVerifiedZipSetup(const fs::path& setupExe, std::array<uint8_t, 32>& expectedDigestOut) {
    std::lock_guard<std::mutex> lock(verifiedZipMutex());
    auto& map = verifiedZipDigests();
    const auto it = map.find(normalizedKey(setupExe));
    if (it == map.end()) return false;
    expectedDigestOut = it->second;
    map.erase(it);
    return true;
}

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

std::string normalizeVersion(std::string value) {
    if (!value.empty() && (value.front() == 'v' || value.front() == 'V')) value.erase(value.begin());
    if (const auto plus = value.find('+'); plus != std::string::npos) value.erase(plus);
    return value;
}

bool isHexHash(std::string_view value) {
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return std::isxdigit(c) != 0;
    });
}

bool decodeHex(std::string_view hex, std::vector<uint8_t>& out) {
    out.clear();
    if (hex.empty() || (hex.size() % 2) != 0) return false;
    out.reserve(hex.size() / 2);
    auto nib = [](unsigned char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int hi = nib(static_cast<unsigned char>(hex[i]));
        const int lo = nib(static_cast<unsigned char>(hex[i + 1]));
        if (hi < 0 || lo < 0) {
            out.clear();
            return false;
        }
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return true;
}

bool decodeBase64(std::string_view b64, std::vector<uint8_t>& out) {
    out.clear();
    if (b64.empty() || b64.size() > 8192) return false;
    DWORD needed = 0;
    if (!::CryptStringToBinaryA(b64.data(), static_cast<DWORD>(b64.size()),
                                CRYPT_STRING_BASE64, nullptr, &needed, nullptr, nullptr) ||
        needed == 0 || needed > 4096) {
        return false;
    }
    out.resize(needed);
    if (!::CryptStringToBinaryA(b64.data(), static_cast<DWORD>(b64.size()),
                                CRYPT_STRING_BASE64, out.data(), &needed, nullptr, nullptr)) {
        out.clear();
        return false;
    }
    out.resize(needed);
    return true;
}

bool decodeSignature(std::string_view text, std::vector<uint8_t>& out) {
    std::string trimmed(text);
    trimmed.erase(std::remove_if(trimmed.begin(), trimmed.end(), [](unsigned char c) {
        return std::isspace(c) != 0;
    }), trimmed.end());
    if (trimmed.size() == 128 && decodeHex(trimmed, out) && out.size() == 64) return true;
    if (decodeBase64(trimmed, out) && out.size() == 64) return true;
    out.clear();
    return false;
}

bool signatureRequired(std::string_view pinnedPublicKeyHex) {
    return !pinnedPublicKeyHex.empty() || OT_UPDATER_REQUIRE_SIGNATURE != 0;
}

std::string readTrimmedSidecar(const fs::path& sigPath) {
    std::error_code ec;
    if (!fs::is_regular_file(sigPath, ec)) return {};
    const auto sz = fs::file_size(sigPath, ec);
    if (ec || sz == 0 || sz > 4096) return {};
    std::ifstream in(sigPath, std::ios::binary);
    if (!in) return {};
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());
    return text;
}

std::string hashFromAssetDigest(std::string value) {
    constexpr std::string_view prefix = "sha256:";
    if (value.size() >= prefix.size() && lower(value.substr(0, prefix.size())) == prefix)
        value.erase(0, prefix.size());
    value = lower(std::move(value));
    return isHexHash(value) ? value : std::string{};
}

bool githubAssetUrl(std::string_view url) {
    constexpr std::string_view prefix = "https://github.com/";
    if (url.size() < prefix.size()) return false;
    std::string head(url.substr(0, prefix.size()));
    return lower(std::move(head)) == prefix;
}

bool canonicalReleasePageUrl(std::string_view url) {
    constexpr std::string_view prefix = "https://github.com/soupashh-ship-it/omnitune-windows/releases/";
    if (url.size() <= prefix.size()) return false;
    if (url.find_first_of("\r\n\t ") != std::string_view::npos) return false;
    return lower(std::string(url.substr(0, prefix.size()))) == prefix;
}

std::string getString(const nlohmann::json& value, const char* key) {
    if (!value.is_object()) return {};
    const auto found = value.find(key);
    return found != value.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

int64_t getInteger(const nlohmann::json& value, const char* key) {
    if (!value.is_object()) return 0;
    const auto found = value.find(key);
    return found != value.end() && found->is_number_integer() ? found->get<int64_t>() : 0;
}

std::string queryVersionString(const std::vector<uint8_t>& versionInfo, const wchar_t* key,
                               WORD language, WORD codePage) {
    wchar_t query[128]{};
    _snwprintf_s(query, _TRUNCATE, L"\\StringFileInfo\\%04x%04x\\%s", language, codePage, key);
    LPVOID raw = nullptr;
    UINT length = 0;
    if (!::VerQueryValueW(versionInfo.data(), query, &raw, &length) || !raw || length == 0) return {};
    const auto* text = static_cast<const wchar_t*>(raw);
    return core::toUtf8(std::wstring_view(text, wcsnlen_s(text, length)));
}

bool readVersionIdentity(const fs::path& path, std::string& company, std::string& product,
                         std::string& version, std::string& error) {
    DWORD ignored = 0;
    const DWORD bytes = ::GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (bytes == 0 || bytes > 2 * 1024 * 1024) {
        error = "Installer is missing bounded Windows version metadata.";
        return false;
    }
    std::vector<uint8_t> data(bytes);
    if (!::GetFileVersionInfoW(path.c_str(), 0, bytes, data.data())) {
        error = "Cannot read installer version metadata.";
        return false;
    }
    struct Translation { WORD language; WORD codePage; };
    LPVOID translations = nullptr;
    UINT translationBytes = 0;
    WORD lang = 0x0409;
    WORD codePage = 0x04B0;
    if (::VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", &translations, &translationBytes) &&
        translations && translationBytes >= sizeof(Translation)) {
        const auto* selected = static_cast<const Translation*>(translations);
        lang = selected->language;
        codePage = selected->codePage;
    }
    company = queryVersionString(data, L"CompanyName", lang, codePage);
    product = queryVersionString(data, L"ProductName", lang, codePage);
    version = queryVersionString(data, L"ProductVersion", lang, codePage);
    if (company.empty() || product.empty() || version.empty()) {
        error = "Installer version metadata is missing CompanyName, ProductName, or ProductVersion.";
        return false;
    }
    return true;
}

bool writeHashChunk(BCRYPT_HASH_HANDLE hash, std::span<const uint8_t> bytes) {
    constexpr size_t kMaxChunk = (std::numeric_limits<ULONG>::max)();
    size_t offset = 0;
    while (offset < bytes.size()) {
        const ULONG count = static_cast<ULONG>((std::min)(bytes.size() - offset, kMaxChunk));
        if (!BCRYPT_SUCCESS(::BCryptHashData(hash, const_cast<PUCHAR>(bytes.data() + offset), count, 0))) return false;
        offset += count;
    }
    return true;
}

std::string hexDigest(std::span<const uint8_t> digest) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(digest.size() * 2);
    for (const uint8_t byte : digest) {
        result.push_back(hex[byte >> 4]);
        result.push_back(hex[byte & 0xF]);
    }
    return result;
}

std::string_view trimToken(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '`'))
        sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '`'))
        sv.remove_suffix(1);
    return sv;
}

} // namespace

bool sha256Bytes(std::span<const uint8_t> data, std::array<uint8_t, 32>& digestOut) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objLen = 0, resLen = 0;
    if (!BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) ||
        !BCRYPT_SUCCESS(::BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH,
                                            reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &resLen, 0))) {
        if (alg) ::BCryptCloseAlgorithmProvider(alg, 0);
        return false;
    }
    std::vector<uint8_t> obj(objLen);
    bool ok = BCRYPT_SUCCESS(::BCryptCreateHash(alg, &hash, obj.data(), objLen, nullptr, 0, 0)) &&
              writeHashChunk(hash, data) &&
              BCRYPT_SUCCESS(::BCryptFinishHash(hash, digestOut.data(), static_cast<ULONG>(digestOut.size()), 0));
    if (hash) ::BCryptDestroyHash(hash);
    ::BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool sha256File(const fs::path& path, std::array<uint8_t, 32>& digestOut, std::string& error) {
    error.clear();
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "Cannot open file for SHA-256 verification.";
        return false;
    }
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objLen = 0, resLen = 0;
    if (!BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) ||
        !BCRYPT_SUCCESS(::BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH,
                                            reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &resLen, 0))) {
        if (alg) ::BCryptCloseAlgorithmProvider(alg, 0);
        error = "Cannot initialize SHA-256 verification.";
        return false;
    }
    std::vector<uint8_t> obj(objLen);
    if (!BCRYPT_SUCCESS(::BCryptCreateHash(alg, &hash, obj.data(), objLen, nullptr, 0, 0))) {
        ::BCryptCloseAlgorithmProvider(alg, 0);
        error = "Cannot initialize SHA-256 hash.";
        return false;
    }
    std::array<uint8_t, 65536> buf{};
    bool ok = true;
    while (in) {
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        const std::streamsize got = in.gcount();
        if (got > 0 && !writeHashChunk(hash, std::span<const uint8_t>(buf.data(), static_cast<std::size_t>(got)))) {
            ok = false;
            break;
        }
    }
    ok = ok && !in.bad() &&
         BCRYPT_SUCCESS(::BCryptFinishHash(hash, digestOut.data(), static_cast<ULONG>(digestOut.size()), 0));
    ::BCryptDestroyHash(hash);
    ::BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) error = "Failed computing SHA-256 digest.";
    return ok;
}

bool verifyEcdsaP256Digest(std::span<const uint8_t> digest32,
                           std::span<const uint8_t> signatureRS,
                           std::span<const uint8_t> publicKeyXY,
                           std::string& error) {
    error.clear();
    if (digest32.size() != 32) {
        error = "Expected 32-byte SHA-256 digest for ECDSA P-256 verification.";
        return false;
    }
    if (signatureRS.size() != 64) {
        error = "Release signature must be a 64-byte raw ECDSA P-256 (r||s) signature.";
        return false;
    }
    if (publicKeyXY.size() == 65 && publicKeyXY[0] == 0x04) {
        publicKeyXY = publicKeyXY.subspan(1, 64);
    }
    if (publicKeyXY.size() != 64) {
        error = "Pinned ECDSA P-256 public key must be 64 bytes (X||Y).";
        return false;
    }

    BCRYPT_ALG_HANDLE alg = nullptr;
    if (!BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0))) {
        error = "Cannot initialize CNG ECDSA P-256 provider.";
        return false;
    }

    std::array<uint8_t, sizeof(BCRYPT_ECCKEY_BLOB) + 64> blob{};
    auto* hdr = reinterpret_cast<BCRYPT_ECCKEY_BLOB*>(blob.data());
    hdr->dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    hdr->cbKey = 32;
    std::memcpy(blob.data() + sizeof(BCRYPT_ECCKEY_BLOB), publicKeyXY.data(), 64);

    BCRYPT_KEY_HANDLE key = nullptr;
    const NTSTATUS impSt = ::BCryptImportKeyPair(
        alg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, blob.data(), static_cast<ULONG>(blob.size()), 0);
    if (!BCRYPT_SUCCESS(impSt) || !key) {
        ::BCryptCloseAlgorithmProvider(alg, 0);
        error = "Pinned ECDSA P-256 public key is invalid.";
        return false;
    }

    const NTSTATUS verSt = ::BCryptVerifySignature(
        key, nullptr,
        const_cast<PUCHAR>(digest32.data()), static_cast<ULONG>(digest32.size()),
        const_cast<PUCHAR>(signatureRS.data()), static_cast<ULONG>(signatureRS.size()),
        0);
    ::BCryptDestroyKey(key);
    ::BCryptCloseAlgorithmProvider(alg, 0);

    if (!BCRYPT_SUCCESS(verSt)) {
        error = "Release ECDSA P-256 signature verification failed.";
        return false;
    }
    return true;
}

bool verifyEcdsaP256Signature(std::span<const uint8_t> data,
                              std::span<const uint8_t> signatureRS,
                              std::span<const uint8_t> publicKeyXY,
                              std::string& error) {
    std::array<uint8_t, 32> digest{};
    if (!sha256Bytes(data, digest)) {
        error = "Cannot compute SHA-256 digest for signature verification.";
        return false;
    }
    return verifyEcdsaP256Digest(digest, signatureRS, publicKeyXY, error);
}

bool verifyEcdsaP256SignatureHex(std::span<const uint8_t> digest32,
                                 std::string_view signatureHexOrB64,
                                 std::string_view publicKeyHex,
                                 std::string& error) {
    error.clear();
    if (signatureHexOrB64.empty()) {
        error = "Release signature is missing.";
        return false;
    }
    std::vector<uint8_t> pubKey;
    if (!decodeHex(publicKeyHex, pubKey) || (pubKey.size() != 64 && pubKey.size() != 65)) {
        error = "Pinned release public key hex is invalid.";
        return false;
    }
    std::vector<uint8_t> sigBytes;
    if (!decodeSignature(signatureHexOrB64, sigBytes)) {
        error = "Release signature encoding is invalid (expected 64-byte raw r||s hex or base64).";
        return false;
    }
    return verifyEcdsaP256Digest(digest32, sigBytes, pubKey, error);
}

bool verifyAuthenticodeSignature(const fs::path& executable,
                                 bool& hasSignature,
                                 std::string& error) {
    hasSignature = false;
    error.clear();

    WINTRUST_FILE_INFO fileInfo{};
    fileInfo.cbStruct = sizeof(fileInfo);
    fileInfo.pcwszFilePath = executable.c_str();

    WINTRUST_DATA wt{};
    wt.cbStruct = sizeof(wt);
    wt.dwUIChoice = WTD_UI_NONE;
    wt.fdwRevocationChecks = WTD_REVOKE_WHOLECHAIN;
    wt.dwUnionChoice = WTD_CHOICE_FILE;
    wt.pFile = &fileInfo;
    wt.dwStateAction = WTD_STATEACTION_VERIFY;
    wt.dwProvFlags = WTD_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;

    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = ::WinVerifyTrust(nullptr, &action, &wt);

    wt.dwStateAction = WTD_STATEACTION_CLOSE;
    (void)::WinVerifyTrust(nullptr, &action, &wt);

    if (status == TRUST_E_NOSIGNATURE) {
        hasSignature = false;
        return true;
    }
    hasSignature = true;
    if (status == ERROR_SUCCESS) {
        return true;
    }
    error = "Windows Authenticode signature verification failed (code " + std::to_string(static_cast<unsigned long>(status)) + ").";
    return false;
}

bool parseReleaseDocument(const std::string& document, ReleaseInfo& release, std::string& error) {
    error.clear();
    release = {};
    const auto root = nlohmann::json::parse(document, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        error = "GitHub returned invalid release JSON.";
        return false;
    }
    if (root.value("draft", false) || root.value("prerelease", false)) {
        error = "The latest GitHub release is not a stable published release.";
        return false;
    }
    release.tag = getString(root, "tag_name");
    if (release.tag.empty()) {
        error = "GitHub release is missing tag_name.";
        return false;
    }
    release.version = normalizeVersion(release.tag);
    release.name = getString(root, "name");
    if (release.name.empty()) release.name = release.tag;
    release.notes = getString(root, "body");
    const std::string rawPageUrl = getString(root, "html_url");
    release.pageUrl = canonicalReleasePageUrl(rawPageUrl) ? rawPageUrl : std::string{};
    if (const auto assets = root.find("assets"); assets != root.end() && assets->is_array()) {
        for (const auto& item : *assets) {
            ReleaseAsset asset;
            asset.name = getString(item, "name");
            asset.url = getString(item, "browser_download_url");
            asset.size = getInteger(item, "size");
            asset.sha256 = hashFromAssetDigest(getString(item, "digest"));
            asset.signature = signatureFromNotes(release.notes, asset.name);
            if (!asset.name.empty() && !asset.url.empty()) release.assets.push_back(std::move(asset));
        }
    }
    error.clear();
    return true;
}

std::string checksumFromNotes(const std::string& notes, const std::string& assetName) {
    if (assetName.empty()) return {};
    const std::string assetLower = lower(assetName);
    std::istringstream lines(notes);
    std::string line;
    while (std::getline(lines, line)) {
        const std::string low = lower(line);
        const std::string_view tv = trimToken(low);
        if (tv.size() < 64) continue;
        // Format 1: "<64hex> [ *]<assetName>"
        if (tv.size() > 64 && isHexHash(tv.substr(0, 64)) &&
            (tv[64] == ' ' || tv[64] == '\t')) {
            std::string_view rest = trimToken(tv.substr(64));
            if (!rest.empty() && rest.front() == '*') rest.remove_prefix(1);
            if (rest == assetLower) return std::string(tv.substr(0, 64));
        }
        // Format 2: "sha256[:=] <64hex> <assetName>"
        if (tv.starts_with("sha256")) {
            std::string_view after = trimToken(tv.substr(6));
            if (!after.empty() && (after.front() == ':' || after.front() == '=')) {
                after = trimToken(after.substr(1));
                if (after.size() > 64 && isHexHash(after.substr(0, 64)) &&
                    (after[64] == ' ' || after[64] == '\t')) {
                    const std::string_view rest = trimToken(after.substr(64));
                    if (rest == assetLower) return std::string(after.substr(0, 64));
                }
            }
        }
        // Format 3: "<assetName>[: ]sha256[:= ]<64hex>"
        if (tv.starts_with(assetLower)) {
            std::string_view after = tv.substr(assetLower.size());
            if (!after.empty() && (after.front() == ':' || after.front() == ' ' || after.front() == '\t')) {
                after = trimToken(after.substr(1));
                if (after.starts_with("sha256")) {
                    after = trimToken(after.substr(6));
                    if (!after.empty() && (after.front() == ':' || after.front() == '=')) {
                        after = trimToken(after.substr(1));
                        if (after.size() == 64 && isHexHash(after)) return std::string(after);
                    }
                }
            }
        }
    }
    return {};
}

std::string signatureFromNotes(const std::string& notes, const std::string& assetName) {
    if (assetName.empty()) return {};
    const std::string assetLower = lower(assetName);
    std::istringstream lines(notes);
    std::string line;
    while (std::getline(lines, line)) {
        // Preserve original case for base64 signatures; only lowercase key/asset comparisons.
        const std::string_view tv = trimToken(line);
        if (tv.size() < 16) continue;
        const std::string low = lower(std::string(tv));
        if (!low.starts_with("sig")) continue;
        std::string_view after = trimToken(tv.substr(3));
        if (after.empty() || (after.front() != ':' && after.front() != '=')) continue;
        after = trimToken(after.substr(1));
        const auto ws = after.find_first_of(" \t");
        if (ws == std::string_view::npos) continue;
        const std::string_view sigTok = trimToken(after.substr(0, ws));
        const std::string_view nameTok = trimToken(after.substr(ws + 1));
        if (lower(std::string(nameTok)) == assetLower && !sigTok.empty()) {
            std::vector<uint8_t> decoded;
            if (decodeSignature(sigTok, decoded)) return std::string(sigTok);
        }
    }
    return {};
}

const ReleaseAsset* pickInstallerAsset(const ReleaseInfo& release) {
    const auto isUpdateZip = [](const ReleaseAsset& asset) {
        const std::string name = lower(asset.name);
        return name.ends_with(".zip") && name.find("arm64") == std::string::npos &&
               (name.find("win64") != std::string::npos || name.find("windows-x64") != std::string::npos ||
                name.find("setup") != std::string::npos);
    };
    const auto isSetup = [](const ReleaseAsset& asset) {
        const std::string name = lower(asset.name);
        return name.ends_with(".exe") && (name.find("setup") != std::string::npos ||
                                          name.find("installer") != std::string::npos) &&
               name.find("arm64") == std::string::npos;
    };
    const auto zip = std::find_if(release.assets.begin(), release.assets.end(), isUpdateZip);
    if (zip != release.assets.end()) return &*zip;
    const auto found = std::find_if(release.assets.begin(), release.assets.end(), isSetup);
    return found == release.assets.end() ? nullptr : &*found;
}

CheckResult checkForUpdates(const std::string& currentVersion, const std::string& apiUrl,
                            std::string& error, const UpdateTransport* transport) {
    CheckResult result;
    const auto response = transport && transport->get
        ? transport->get(apiUrl, {{"Accept", "application/vnd.github+json"}})
        : core::HttpClient::get().get(apiUrl, {{"Accept", "application/vnd.github+json"}});
    if (response.status == 404) {
        result.status = CheckStatus::NoReleases;
        error.clear();
        return result;
    }
    if (!response.ok()) {
        error = response.error.empty() ? "GitHub release check failed (HTTP " + std::to_string(response.status) + ")."
                                       : response.error;
        return result;
    }
    if (!parseReleaseDocument(response.body, result.release, error)) return result;
    const std::string current = normalizeVersion(currentVersion);
    const std::string latest = normalizeVersion(result.release.version);
    result.status = core::compareVersions(current, latest) < 0 ? CheckStatus::Available : CheckStatus::UpToDate;
    error.clear();
    return result;
}

bool downloadInstaller(const ReleaseInfo& release, const ReleaseAsset& asset,
                       const std::atomic_bool& cancelled, const ProgressFn& progress,
                       fs::path& installerPath, std::string& error, const UpdateTransport* transport) {
    error.clear();
    installerPath.clear();
    if (!githubAssetUrl(asset.url)) {
        error = "Update asset is not a GitHub HTTPS release URL.";
        return false;
    }
    if (asset.size <= 0 || asset.size > (1ll << 30)) {
        error = "Update asset size is outside the supported limit.";
        return false;
    }
    std::string expectedHash = isHexHash(asset.sha256) ? lower(asset.sha256)
                                                       : checksumFromNotes(release.notes, asset.name);
    if (!isHexHash(expectedHash)) {
        error = "Release has no SHA-256 checksum for the installer; refusing to run an unverified asset.";
        return false;
    }
    const std::string assetSig = !asset.signature.empty()
        ? asset.signature
        : signatureFromNotes(release.notes, asset.name);

    const std::wstring leaf = fs::path(core::toWide(asset.name)).filename().wstring();
    if (leaf.empty() || leaf == L"." || leaf == L"..") {
        error = "Update asset has an unsafe filename.";
        return false;
    }
    wchar_t temp[MAX_PATH]{};
    const DWORD tempLength = ::GetTempPathW(MAX_PATH, temp);
    if (tempLength == 0 || tempLength >= MAX_PATH) {
        error = "Cannot locate the Windows temporary directory.";
        return false;
    }
    fs::path stage = fs::path(temp) / (L"OmniTuneUpdate-" + std::to_wstring(::GetCurrentProcessId()));
    for (int attempt = 0; attempt < 64; ++attempt) {
        if (::CreateDirectoryW(stage.c_str(), nullptr)) break;
        if (::GetLastError() != ERROR_ALREADY_EXISTS) {
            error = "Cannot create a private update staging directory.";
            return false;
        }
        stage = fs::path(temp) / (L"OmniTuneUpdate-" + std::to_wstring(::GetCurrentProcessId()) + L"-" +
                                  std::to_wstring(attempt + 1));
        if (attempt == 63) {
            error = "Cannot create a unique update staging directory.";
            return false;
        }
    }
    const DWORD attributes = ::GetFileAttributesW(stage.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        error = "Update staging directory is not a normal directory.";
        return false;
    }
    const fs::path target = stage / leaf;
    std::ofstream output(target, std::ios::binary | std::ios::trunc);
    if (!output) {
        error = "Cannot create the temporary update installer.";
        return false;
    }

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objectLength = 0, resultLength = 0;
    if (!BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) ||
        !BCRYPT_SUCCESS(::BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                                            reinterpret_cast<PUCHAR>(&objectLength), sizeof objectLength,
                                            &resultLength, 0))) {
        if (algorithm) ::BCryptCloseAlgorithmProvider(algorithm, 0);
        output.close(); std::error_code ec; fs::remove_all(stage, ec);
        error = "Cannot initialize SHA-256 verification.";
        return false;
    }
    std::vector<uint8_t> hashObject(objectLength);
    if (!BCRYPT_SUCCESS(::BCryptCreateHash(algorithm, &hash, hashObject.data(), objectLength, nullptr, 0, 0))) {
        ::BCryptCloseAlgorithmProvider(algorithm, 0);
        output.close(); std::error_code ec; fs::remove_all(stage, ec);
        error = "Cannot initialize the update checksum.";
        return false;
    }
    int64_t done = 0;
    bool headersAccepted = false;
    const auto onHeaders = [&](const core::HttpStreamInfo& info) {
        headersAccepted = info.status >= 200 && info.status < 300 && info.finalUrl.starts_with("https://");
        if (!headersAccepted) error = "Update download returned an unexpected HTTP response.";
        return headersAccepted;
    };
    const auto onChunk = [&](std::span<const uint8_t> chunk) {
        if (cancelled.load(std::memory_order_relaxed)) return false;
        const int64_t chunkLength = static_cast<int64_t>(chunk.size());
        if (chunkLength > asset.size - done || chunkLength > (1ll << 30) - done ||
            !writeHashChunk(hash, chunk)) {
            error = "Update download exceeds its release size or checksum processing failed.";
            return false;
        }
        output.write(reinterpret_cast<const char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
        if (!output) { error = "Cannot write the downloaded update."; return false; }
        done += chunkLength;
        if (progress) progress(done, asset.size);
        return true;
    };
    const auto shouldStop = [&] { return cancelled.load(std::memory_order_relaxed); };
    const bool streamed = transport && transport->stream
        ? transport->stream(asset.url, {{"Accept", "application/octet-stream"}}, onHeaders, onChunk,
                            shouldStop, &error)
        : core::HttpClient::get().stream(
        asset.url, {{"Accept", "application/octet-stream"}},
        onHeaders, onChunk, shouldStop, &error);
    output.flush();
    output.close();
    std::array<uint8_t, 32> digest{};
    const bool hashOk = BCRYPT_SUCCESS(::BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0));
    ::BCryptDestroyHash(hash);
    ::BCryptCloseAlgorithmProvider(algorithm, 0);
    if (cancelled.load(std::memory_order_relaxed)) error = "Update download cancelled.";
    else if (!streamed || !headersAccepted) { if (error.empty()) error = "Update download failed."; }
    else if (!output.good() || !hashOk || !isHexHash(expectedHash) || hexDigest(digest) != expectedHash)
        error = "Update installer SHA-256 verification failed.";
    else if (done != asset.size) error = "Downloaded update size did not match the GitHub release metadata.";
    else {
        const std::string_view pinnedKey = kPinnedReleasePublicKeyHex;
        const bool isZip = lower(core::toUtf8(target.extension().wstring())) == ".zip";
        if (isZip) {
            bool zipSigVerified = false;
            if (signatureRequired(pinnedKey)) {
                if (pinnedKey.empty()) {
                    error = "Updater requires a release signature but no public key is pinned.";
                    std::error_code ec; fs::remove_all(stage, ec);
                    return false;
                }
                if (!verifyEcdsaP256SignatureHex(digest, assetSig, pinnedKey, error)) {
                    std::error_code ec; fs::remove_all(stage, ec);
                    return false;
                }
                zipSigVerified = true;
            }
            const fs::path extracted = stage / L"verified";
            if (!setup::extractVerifiedZip(target, 0, extracted, error)) {
                std::error_code ec; fs::remove_all(stage, ec);
                return false;
            }
            const fs::path setup = extracted / L"OmniTuneSetup.exe";
            // If ZIP signature was already verified against pinned key, still enforce PE, version, and
            // Authenticode (when present) on the extracted setup executable.
            if (!verifyProductExecutable(setup, release.version, {}, pinnedKey, error, zipSigVerified)) {
                std::error_code ec; fs::remove_all(stage, ec);
                return false;
            }
            if (zipSigVerified) {
                std::array<uint8_t, 32> setupDigest{};
                if (!sha256File(setup, setupDigest, error)) {
                    std::error_code ec; fs::remove_all(stage, ec);
                    return false;
                }
                recordVerifiedZipSetup(setup, setupDigest);
            }
            installerPath = setup;
            return true;
        }
        if (!verifyProductExecutable(target, release.version, assetSig, pinnedKey, error)) {
            std::error_code ec; fs::remove_all(stage, ec);
            return false;
        }
        if (!assetSig.empty()) {
            std::ofstream sigFile(target.wstring() + L".sig", std::ios::binary | std::ios::trunc);
            if (sigFile) sigFile << assetSig;
        }
        installerPath = target;
        return true;
    }
    std::error_code ec;
    fs::remove_all(stage, ec);
    return false;
}

bool verifyProductExecutable(const fs::path& executable, const std::string& expectedVersion,
                             std::string& error) {
    return verifyProductExecutable(executable, expectedVersion, {}, kPinnedReleasePublicKeyHex, error);
}

bool verifyProductExecutable(const fs::path& executable, const std::string& expectedVersion,
                             std::string_view signatureHexOrB64, std::string_view pinnedPublicKeyHex,
                             std::string& error, bool skipPinnedSignatureCheck) {
    error.clear();
    std::ifstream file(executable, std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    if (!file.read(reinterpret_cast<char*>(&dos), sizeof dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew < static_cast<LONG>(sizeof(IMAGE_DOS_HEADER)) || dos.e_lfanew > 16 * 1024 * 1024) {
        error = "Downloaded installer is not a valid Windows executable.";
        return false;
    }
    file.seekg(dos.e_lfanew, std::ios::beg);
    DWORD signature = 0;
    IMAGE_FILE_HEADER fileHeader{};
    WORD optionalMagic = 0;
    WORD subsystem = 0;
    if (!file.read(reinterpret_cast<char*>(&signature), sizeof signature) || signature != IMAGE_NT_SIGNATURE ||
        !file.read(reinterpret_cast<char*>(&fileHeader), sizeof fileHeader) ||
        !file.read(reinterpret_cast<char*>(&optionalMagic), sizeof optionalMagic) ||
        optionalMagic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        error = "Downloaded installer is not a PE32+ 64-bit executable.";
        return false;
    }
    file.seekg(dos.e_lfanew + static_cast<std::streamoff>(sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) +
                    offsetof(IMAGE_OPTIONAL_HEADER64, Subsystem)), std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(&subsystem), sizeof subsystem) ||
        fileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 || (fileHeader.Characteristics & IMAGE_FILE_EXECUTABLE_IMAGE) == 0 ||
        (fileHeader.Characteristics & IMAGE_FILE_DLL) != 0 ||
        (subsystem != IMAGE_SUBSYSTEM_WINDOWS_GUI && subsystem != IMAGE_SUBSYSTEM_WINDOWS_CUI)) {
        error = "Downloaded installer is not an AMD64 Windows application.";
        return false;
    }
    file.close();

    std::string company, product, version;
    if (!readVersionIdentity(executable, company, product, version, error)) return false;
    if (lower(company).find("omnitune") == std::string::npos) {
        error = "Downloaded executable publisher metadata is not OmniTune.";
        return false;
    }
    if (lower(product).find("omnitune") == std::string::npos) {
        error = "Downloaded executable product metadata is not OmniTune.";
        return false;
    }
    if (core::compareVersions(normalizeVersion(version), normalizeVersion(expectedVersion)) != 0) {
        error = "Downloaded executable version does not match the GitHub release.";
        return false;
    }

    // Fail closed if an Authenticode signature is present and invalid/untrusted/revoked.
    bool hasAuthenticode = false;
    if (!verifyAuthenticodeSignature(executable, hasAuthenticode, error)) {
        return false;
    }

    // Primary release signing check: pinned ECDSA P-256 signature verification.
    // Authenticode alone does not bypass the pinned release key.
    if (!skipPinnedSignatureCheck && signatureRequired(pinnedPublicKeyHex)) {
        if (pinnedPublicKeyHex.empty()) {
            error = "Release signature verification is required, but no P-256 public key is pinned.";
            return false;
        }
        std::string sigText(signatureHexOrB64);
        if (sigText.empty()) {
            sigText = readTrimmedSidecar(executable.wstring() + L".sig");
        }
        std::array<uint8_t, 32> digest{};
        if (!sha256File(executable, digest, error)) return false;
        if (!verifyEcdsaP256SignatureHex(digest, sigText, pinnedPublicKeyHex, error)) {
            return false;
        }
    }
    error.clear();
    return true;
}

bool launchSetup(const fs::path& setupExe, const fs::path& installDirectory, std::string& error) {
    error.clear();
    const DWORD attrs = ::GetFileAttributesW(setupExe.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
        error = "Verified update setup executable is missing or invalid.";
        return false;
    }
    std::wstring installDir = installDirectory.wstring();
    for (wchar_t ch : installDir) {
        if (ch < 32 || ch == L'"') {
            error = "Install directory contains unsafe characters.";
            return false;
        }
    }
    while (!installDir.empty() && (installDir.back() == L'\\' || installDir.back() == L'/')) {
        installDir.pop_back();
    }
    if (installDir.empty()) {
        error = "Install directory is empty.";
        return false;
    }
    std::string company, product, version;
    if (!readVersionIdentity(setupExe, company, product, version, error) ||
        lower(company).find("omnitune") == std::string::npos ||
        lower(product).find("omnitune") == std::string::npos) {
        if (error.empty()) error = "Downloaded executable identity check failed before launch.";
        return false;
    }
    bool hasAuthenticode = false;
    if (!verifyAuthenticodeSignature(setupExe, hasAuthenticode, error)) {
        return false;
    }
    const std::string_view pinnedKey = kPinnedReleasePublicKeyHex;
    if (signatureRequired(pinnedKey)) {
        if (pinnedKey.empty()) {
            error = "Release signature verification is required before launch, but no P-256 public key is pinned.";
            return false;
        }
        std::array<uint8_t, 32> digest{};
        if (!sha256File(setupExe, digest, error)) return false;
        const std::string sigText = readTrimmedSidecar(setupExe.wstring() + L".sig");
        bool sigOk = false;
        if (!sigText.empty()) {
            sigOk = verifyEcdsaP256SignatureHex(digest, sigText, pinnedKey, error);
        } else {
            std::array<uint8_t, 32> expectedDigest{};
            if (consumeVerifiedZipSetup(setupExe, expectedDigest) &&
                constantTimeDigestEquals(digest, expectedDigest)) {
                sigOk = true;
                error.clear();
            } else {
                error = "Release signature is missing or extracted setup executable was modified.";
            }
        }
        if (!sigOk) return false;
    }
    const std::wstring parameters = L"/S /LAUNCH /UPDATED /D=\"" + installDir + L"\"";
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof info;
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = L"open";
    info.lpFile = setupExe.c_str();
    info.lpParameters = parameters.c_str();
    info.lpDirectory = setupExe.parent_path().c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!::ShellExecuteExW(&info)) {
        error = "Could not start the verified update setup.";
        return false;
    }
    if (info.hProcess) ::CloseHandle(info.hProcess);
    return true;
}

} // namespace ot::updater
