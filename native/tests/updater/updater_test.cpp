#include "TestHarness.h"
#include "core/Version.h"
#include "updater/Updater.h"

#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <miniz.h>

#include <array>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string readBytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::string sha256(std::string_view bytes) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD objectBytes = 0, resultBytes = 0;
    EXPECT(BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)));
    EXPECT(BCRYPT_SUCCESS(::BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                                               reinterpret_cast<PUCHAR>(&objectBytes), sizeof objectBytes,
                                               &resultBytes, 0)));
    std::vector<uint8_t> object(objectBytes);
    EXPECT(BCRYPT_SUCCESS(::BCryptCreateHash(algorithm, &hash, object.data(), objectBytes, nullptr, 0, 0)));
    EXPECT(BCRYPT_SUCCESS(::BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
                                            static_cast<ULONG>(bytes.size()), 0)));
    std::array<uint8_t, 32> digest{};
    EXPECT(BCRYPT_SUCCESS(::BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0)));
    if (hash) ::BCryptDestroyHash(hash);
    if (algorithm) ::BCryptCloseAlgorithmProvider(algorithm, 0);
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (uint8_t byte : digest) { result.push_back(hex[byte >> 4]); result.push_back(hex[byte & 0xf]); }
    return result;
}

std::string makeZip(const std::string& setupBytes) {
    mz_zip_archive writer{};
    EXPECT(::mz_zip_writer_init_heap(&writer, 0, 4096));
    EXPECT(::mz_zip_writer_add_mem(&writer, "OmniTuneSetup.exe", setupBytes.data(), setupBytes.size(),
                                   static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION)));
    constexpr std::string_view note = "Verified native update package";
    EXPECT(::mz_zip_writer_add_mem(&writer, "README.txt", note.data(), note.size(),
                                   static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION)));
    void* archive = nullptr;
    size_t archiveSize = 0;
    EXPECT(::mz_zip_writer_finalize_heap_archive(&writer, &archive, &archiveSize));
    std::string bytes;
    if (archive) bytes.assign(static_cast<const char*>(archive), archiveSize);
    if (archive) ::mz_free(archive);
    EXPECT(::mz_zip_writer_end(&writer));
    return bytes;
}

std::string releaseJson(std::string_view zipHash, int64_t zipSize) {
    return "{\"tag_name\":\"v" OT_APP_VERSION "\",\"name\":\"OmniTune " OT_APP_VERSION "\","
           "\"body\":\"sha256: " + std::string(zipHash) + " OmniTune-" OT_APP_VERSION "-win64.zip\","
           "\"html_url\":\"https://github.com/soupashh-ship-it/OmniTune-Windows/releases/tag/v" OT_APP_VERSION "\","
           "\"draft\":false,\"prerelease\":false,\"assets\":["
           "{\"name\":\"OmniTune-" OT_APP_VERSION "-win64.zip\","
           "\"browser_download_url\":\"https://github.com/soupashh-ship-it/OmniTune-Windows/releases/download/v" OT_APP_VERSION "/OmniTune-" OT_APP_VERSION "-win64.zip\","
           "\"size\":" + std::to_string(zipSize) + ",\"digest\":\"sha256:" +
           std::string(zipHash) + "\"},"
           "{\"name\":\"OmniTune-" OT_APP_VERSION "-setup.exe\","
           "\"browser_download_url\":\"https://github.com/soupashh-ship-it/OmniTune-Windows/releases/download/v" OT_APP_VERSION "/OmniTune-" OT_APP_VERSION "-setup.exe\","
           "\"size\":1200,\"digest\":\"sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"}]}";
}

void testReleaseParsing(const std::string& archiveHash, int64_t archiveSize) {
    ot::updater::ReleaseInfo release;
    std::string error;
    EXPECT(ot::updater::parseReleaseDocument(releaseJson(archiveHash, archiveSize), release, error));
    EXPECT_EQ(release.version, std::string(OT_APP_VERSION));
    EXPECT_EQ(release.assets.size(), static_cast<std::size_t>(2));
    const auto* selected = ot::updater::pickInstallerAsset(release);
    EXPECT(selected != nullptr);
    EXPECT_EQ(selected ? selected->name : std::string{}, std::string("OmniTune-" OT_APP_VERSION "-win64.zip"));
    EXPECT_EQ(selected ? selected->sha256 : std::string{}, archiveHash);
    EXPECT_EQ(ot::updater::checksumFromNotes(release.notes, "OmniTune-" OT_APP_VERSION "-win64.zip"), archiveHash);
    EXPECT(!ot::updater::parseReleaseDocument("{\"tag_name\":\"v" OT_APP_VERSION "\",\"draft\":true}", release, error));
    EXPECT(!ot::updater::parseReleaseDocument(R"({"draft":false,"prerelease":false})", release, error));
}

void testMockedReleaseCheck(const std::string& document) {
    ot::updater::UpdateTransport transport;
    int requests = 0;
    transport.get = [&](std::string_view url, const auto& headers) {
        ++requests;
        EXPECT_EQ(url, std::string_view("https://mock.invalid/latest"));
        EXPECT(!headers.empty());
        ot::core::HttpResponse response;
        response.status = 200;
        response.body = document;
        response.finalUrl = std::string(url);
        return response;
    };
    std::string error;
    const auto available = ot::updater::checkForUpdates("0.2.0", "https://mock.invalid/latest", error, &transport);
    EXPECT_EQ(available.status, ot::updater::CheckStatus::Available);
    EXPECT(error.empty());
    const auto current = ot::updater::checkForUpdates(OT_APP_VERSION, "https://mock.invalid/latest", error, &transport);
    EXPECT_EQ(current.status, ot::updater::CheckStatus::UpToDate);
    EXPECT_EQ(requests, 2);
}

void testMockedZipDownload(const fs::path& setupExecutable, const std::string& archive,
                           const std::string& archiveHash) {
    ot::updater::ReleaseInfo release;
    std::string error;
    EXPECT(ot::updater::parseReleaseDocument(releaseJson(archiveHash, static_cast<int64_t>(archive.size())),
                                             release, error));
    const auto* asset = ot::updater::pickInstallerAsset(release);
    EXPECT(asset != nullptr);
    if (!asset) return;

    ot::updater::UpdateTransport transport;
    transport.stream = [&](std::string_view url, const auto& headers, const auto& onHeaders,
                           const auto& onChunk, const auto& shouldStop, std::string* streamError) {
        EXPECT(url.starts_with("https://github.com/"));
        EXPECT(!headers.empty());
        ot::core::HttpStreamInfo info;
        info.status = 200;
        info.finalUrl = std::string(url);
        info.contentLength = static_cast<int64_t>(archive.size());
        if (!onHeaders(info)) return false;
        for (size_t offset = 0; offset < archive.size(); offset += 8192) {
            if (shouldStop()) { if (streamError) *streamError = "cancelled"; return false; }
            const size_t count = (std::min)(size_t{8192}, archive.size() - offset);
            const auto* bytes = reinterpret_cast<const uint8_t*>(archive.data() + offset);
            if (!onChunk(std::span<const uint8_t>(bytes, count))) return false;
        }
        return true;
    };
    std::atomic_bool cancelled = false;
    fs::path stagedSetup;
    int64_t progressed = 0;
    EXPECT(ot::updater::downloadInstaller(release, *asset, cancelled,
        [&](int64_t done, int64_t) { progressed = done; }, stagedSetup, error, &transport));
    EXPECT(error.empty());
    EXPECT_EQ(progressed, static_cast<int64_t>(archive.size()));
    EXPECT_EQ(stagedSetup.filename(), fs::path(L"OmniTuneSetup.exe"));
    EXPECT(ot::updater::verifyProductExecutable(stagedSetup, OT_APP_VERSION, error));
    EXPECT_EQ(readBytes(stagedSetup), readBytes(setupExecutable));

    const fs::path stageRoot = stagedSetup.parent_path().parent_path();
    wchar_t temp[MAX_PATH]{};
    const DWORD tempLength = ::GetTempPathW(MAX_PATH, temp);
    fs::path absoluteTemp = fs::absolute(fs::path(std::wstring(temp, tempLength))).lexically_normal();
    if (absoluteTemp.filename().empty()) absoluteTemp = absoluteTemp.parent_path();
    const fs::path absoluteStage = fs::absolute(stageRoot).lexically_normal();
    const DWORD attributes = ::GetFileAttributesW(absoluteStage.c_str());
    const bool stageInsideTemp = _wcsicmp(absoluteStage.parent_path().c_str(), absoluteTemp.c_str()) == 0;
    EXPECT(stageInsideTemp);
    EXPECT(absoluteStage.filename().wstring().starts_with(L"OmniTuneUpdate-"));
    EXPECT(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
        stageInsideTemp)
        fs::remove_all(absoluteStage);

    ot::updater::ReleaseAsset wrongHash = *asset;
    wrongHash.sha256 = std::string(64, '0');
    std::atomic_bool notCancelled = false;
    fs::path rejected;
    EXPECT(!ot::updater::downloadInstaller(release, wrongHash, notCancelled, {}, rejected, error, &transport));
    EXPECT(error.find("SHA-256") != std::string::npos);
    EXPECT(rejected.empty());

    std::atomic_bool alreadyCancelled = true;
    EXPECT(!ot::updater::downloadInstaller(release, *asset, alreadyCancelled, {}, rejected, error, &transport));
    EXPECT(error.find("cancelled") != std::string::npos || error.find("Cancelled") != std::string::npos);
    EXPECT(rejected.empty());
}

void testExecutableVerification(const fs::path& app) {
    std::string error;
    EXPECT(ot::updater::verifyProductExecutable(app, "v" OT_APP_VERSION, error));
    EXPECT(error.empty());
    EXPECT(!ot::updater::verifyProductExecutable(app, "v0.9.0", error));
    EXPECT(error.find("version") != std::string::npos || error.find("Version") != std::string::npos);

    wchar_t temp[MAX_PATH]{};
    const DWORD size = ::GetTempPathW(MAX_PATH, temp);
    EXPECT(size > 0 && size < MAX_PATH);
    if (size == 0 || size >= MAX_PATH) return;
    const fs::path bad = fs::path(temp) / (L"OmniTuneUpdaterBadPe-" + std::to_wstring(::GetCurrentProcessId()) + L".exe");
    { std::ofstream file(bad, std::ios::binary | std::ios::trunc); file.write("MZ", 2); }
    EXPECT(!ot::updater::verifyProductExecutable(bad, OT_APP_VERSION, error));
    std::error_code ec;
    const DWORD attributes = ::GetFileAttributesW(bad.c_str());
    EXPECT(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0);
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) fs::remove(bad, ec);
}

struct EphemeralP256Key {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    std::vector<uint8_t> pubXY;

    ~EphemeralP256Key() {
        if (key) ::BCryptDestroyKey(key);
        if (alg) ::BCryptCloseAlgorithmProvider(alg, 0);
    }

    bool generate() {
        if (!BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0)))
            return false;
        if (!BCRYPT_SUCCESS(::BCryptGenerateKeyPair(alg, &key, 256, 0))) return false;
        if (!BCRYPT_SUCCESS(::BCryptFinalizeKeyPair(key, 0))) return false;
        DWORD blobLen = 0;
        if (!BCRYPT_SUCCESS(::BCryptExportKey(key, nullptr, BCRYPT_ECCPUBLIC_BLOB, nullptr, 0, &blobLen, 0)))
            return false;
        std::vector<uint8_t> blob(blobLen);
        if (!BCRYPT_SUCCESS(::BCryptExportKey(key, nullptr, BCRYPT_ECCPUBLIC_BLOB, blob.data(), blobLen, &blobLen, 0)))
            return false;
        if (blobLen < sizeof(BCRYPT_ECCKEY_BLOB) + 64) return false;
        pubXY.assign(blob.begin() + sizeof(BCRYPT_ECCKEY_BLOB), blob.begin() + sizeof(BCRYPT_ECCKEY_BLOB) + 64);
        return true;
    }

    std::vector<uint8_t> signDigest(std::span<const uint8_t> digest32) const {
        DWORD sigLen = 0;
        if (!BCRYPT_SUCCESS(::BCryptSignHash(key, nullptr, const_cast<PUCHAR>(digest32.data()),
                                             static_cast<ULONG>(digest32.size()), nullptr, 0, &sigLen, 0)))
            return {};
        std::vector<uint8_t> sig(sigLen);
        if (!BCRYPT_SUCCESS(::BCryptSignHash(key, nullptr, const_cast<PUCHAR>(digest32.data()),
                                             static_cast<ULONG>(digest32.size()), sig.data(), sigLen, &sigLen, 0)))
            return {};
        sig.resize(sigLen);
        return sig;
    }
};

std::string toHexLower(std::span<const uint8_t> bytes) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) { out.push_back(hex[b >> 4]); out.push_back(hex[b & 0xF]); }
    return out;
}

std::string toBase64(std::span<const uint8_t> bytes) {
    DWORD needed = 0;
    if (!::CryptBinaryToStringA(bytes.data(), static_cast<DWORD>(bytes.size()),
                                CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &needed))
        return {};
    std::string out(needed, '\0');
    if (!::CryptBinaryToStringA(bytes.data(), static_cast<DWORD>(bytes.size()),
                                CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, out.data(), &needed))
        return {};
    out.resize(needed);
    return out;
}

void testEcdsaP256AndAuthenticodeVerification(const fs::path& app) {
    EphemeralP256Key keyA, keyB;
    EXPECT(keyA.generate());
    EXPECT(keyB.generate());

    const std::string payload = "OmniTune verified release payload v" OT_APP_VERSION;
    const auto payloadSpan = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
    std::array<uint8_t, 32> digest{};
    EXPECT(ot::updater::sha256Bytes(payloadSpan, digest));
    const auto sigA = keyA.signDigest(digest);
    EXPECT_EQ(sigA.size(), std::size_t{64});

    std::string err;
    EXPECT(ot::updater::verifyEcdsaP256Signature(payloadSpan, sigA, keyA.pubXY, err));
    EXPECT(err.empty());

    const std::string pubAHex = toHexLower(keyA.pubXY);
    const std::string pubBHex = toHexLower(keyB.pubXY);
    const std::string sigAHex = toHexLower(sigA);
    const std::string sigAB64 = toBase64(sigA);
    EXPECT(ot::updater::verifyEcdsaP256SignatureHex(digest, sigAHex, pubAHex, err));
    EXPECT(ot::updater::verifyEcdsaP256SignatureHex(digest, sigAB64, pubAHex, err));

    // Tampered payload rejected.
    std::string tampered = payload;
    tampered[0] ^= 0x01;
    const auto tamperedSpan = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(tampered.data()), tampered.size());
    EXPECT(!ot::updater::verifyEcdsaP256Signature(tamperedSpan, sigA, keyA.pubXY, err));

    // Wrong key rejected.
    EXPECT(!ot::updater::verifyEcdsaP256SignatureHex(digest, sigAHex, pubBHex, err));

    // Missing / truncated signature rejected.
    EXPECT(!ot::updater::verifyEcdsaP256SignatureHex(digest, "", pubAHex, err));
    EXPECT(!ot::updater::verifyEcdsaP256SignatureHex(digest, "deadbeef", pubAHex, err));

    // signatureFromNotes parsing.
    const std::string notes = "sha256: " + toHexLower(digest) + " OmniTune.exe\nsig: " + sigAHex + " OmniTune.exe\n";
    EXPECT_EQ(ot::updater::signatureFromNotes(notes, "OmniTune.exe"), sigAHex);
    EXPECT(ot::updater::signatureFromNotes(notes, "Other.exe").empty());

    // verifyProductExecutable enforces pinned ECDSA P-256 signature when key is supplied.
    std::array<uint8_t, 32> appDigest{};
    EXPECT(ot::updater::sha256File(app, appDigest, err));
    const auto appSigHex = toHexLower(keyA.signDigest(appDigest));
    EXPECT(ot::updater::verifyProductExecutable(app, OT_APP_VERSION, appSigHex, pubAHex, err));
    EXPECT(!ot::updater::verifyProductExecutable(app, OT_APP_VERSION, "", pubAHex, err));
    EXPECT(!ot::updater::verifyProductExecutable(app, OT_APP_VERSION, appSigHex, pubBHex, err));

    // Unsigned test executable reports hasSignature == false without error.
    bool hasSig = true;
    EXPECT(ot::updater::verifyAuthenticodeSignature(app, hasSig, err));
    EXPECT(!hasSig);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    EXPECT_EQ(argc, 3);
    if (argc != 3) return ottest::report("updater_test");
    const fs::path app(argv[1]);
    const fs::path setup(argv[2]);
    const std::string setupBytes = readBytes(setup);
    const std::string archive = makeZip(setupBytes);
    const std::string archiveHash = sha256(archive);
    testReleaseParsing(archiveHash, static_cast<int64_t>(archive.size()));
    testMockedReleaseCheck(releaseJson(archiveHash, static_cast<int64_t>(archive.size())));
    testMockedZipDownload(setup, archive, archiveHash);
    testExecutableVerification(app);
    testEcdsaP256AndAuthenticodeVerification(app);
    return ottest::report("updater_test");
}
