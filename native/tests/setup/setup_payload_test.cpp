#include "setup/SetupPayload.h"
#include "TestHarness.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <miniz.h>

namespace fs = std::filesystem;
using ot::setup::PayloadInfo;

namespace {

fs::path tempDir() {
    wchar_t buffer[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, buffer);
    const fs::path path = fs::path(buffer) / (L"omnitune-setup-payload-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(path, ec);
    ec.clear();
    fs::create_directories(path, ec);
    EXPECT(!ec);
    return path;
}

std::array<uint8_t, 32> hash(std::string_view data) {
    std::array<uint8_t, 32> digest{};
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE state = nullptr;
    DWORD objectBytes = 0;
    DWORD resultBytes = 0;
    EXPECT(::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0);
    EXPECT(::BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectBytes),
                               sizeof(objectBytes), &resultBytes, 0) >= 0);
    std::vector<uint8_t> object(objectBytes);
    EXPECT(::BCryptCreateHash(algorithm, &state, object.data(), objectBytes, nullptr, 0, 0) >= 0);
    EXPECT(::BCryptHashData(state, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                            static_cast<ULONG>(data.size()), 0) >= 0);
    EXPECT(::BCryptFinishHash(state, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0);
    if (state) ::BCryptDestroyHash(state);
    if (algorithm) ::BCryptCloseAlgorithmProvider(algorithm, 0);
    return digest;
}

void appendLe64(std::ofstream& output, uint64_t value) {
    std::array<uint8_t, 8> bytes{};
    for (unsigned i = 0; i < 8; ++i) bytes[i] = static_cast<uint8_t>(value >> (i * 8));
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

fs::path makePackage(const fs::path& directory, std::string_view payload, std::string_view metadata,
                     std::string_view magic = "OTSETUP1") {
    static size_t nextId = 0;
    const fs::path path = directory / (L"setup-" + std::to_wstring(++nextId) + L".exe");
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    const std::string stub = "MZ-native-setup-stub";
    output.write(stub.data(), static_cast<std::streamsize>(stub.size()));
    const uint64_t offset = stub.size();
    output.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    output.write(metadata.data(), static_cast<std::streamsize>(metadata.size()));
    appendLe64(output, offset);
    appendLe64(output, payload.size());
    appendLe64(output, metadata.size());
    const auto digest = hash(payload);
    output.write(reinterpret_cast<const char*>(digest.data()), static_cast<std::streamsize>(digest.size()));
    output.write(magic.data(), static_cast<std::streamsize>((std::min<std::size_t>)(magic.size(), 8)));
    if (magic.size() < 8) {
        const std::array<char, 8> padding{};
        output.write(padding.data(), static_cast<std::streamsize>(8 - magic.size()));
    }
    return path;
}

std::string makeZip(std::initializer_list<std::pair<std::string_view, std::string_view>> entries) {
    mz_zip_archive writer{};
    EXPECT(::mz_zip_writer_init_heap(&writer, 0, 4096));
    for (const auto& [name, contents] : entries) {
        EXPECT(::mz_zip_writer_add_mem(&writer, name.data(), contents.data(), contents.size(),
                                       static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION)));
    }
    void* bytes = nullptr;
    size_t size = 0;
    EXPECT(::mz_zip_writer_finalize_heap_archive(&writer, &bytes, &size));
    std::string result;
    if (bytes) result.assign(static_cast<const char*>(bytes), size);
    if (bytes) ::mz_free(bytes);
    EXPECT(::mz_zip_writer_end(&writer));
    return result;
}

uint16_t readLe16(const std::string& bytes, size_t offset) {
    return static_cast<uint16_t>(static_cast<uint8_t>(bytes[offset])) |
           static_cast<uint16_t>(static_cast<uint8_t>(bytes[offset + 1]) << 8);
}

void writeLe16(std::string& bytes, size_t offset, uint16_t value) {
    bytes[offset] = static_cast<char>(value & 0xFF);
    bytes[offset + 1] = static_cast<char>(value >> 8);
}

bool markUnixSymlink(std::string& archive, std::string_view wantedName) {
    constexpr std::string_view signature("\x50\x4B\x01\x02", 4);
    size_t offset = 0;
    while ((offset = archive.find(signature, offset)) != std::string::npos) {
        if (archive.size() - offset < 46) return false;
        const size_t nameLength = readLe16(archive, offset + 28);
        const size_t extraLength = readLe16(archive, offset + 30);
        const size_t commentLength = readLe16(archive, offset + 32);
        const size_t next = offset + 46 + nameLength + extraLength + commentLength;
        if (next > archive.size()) return false;
        if (nameLength == wantedName.size() && archive.compare(offset + 46, nameLength, wantedName) == 0) {
            writeLe16(archive, offset + 4, 0x0314); // Unix creator, version 2.0
            const uint32_t symlinkMode = 0120777u << 16;
            for (unsigned i = 0; i < 4; ++i)
                archive[offset + 38 + i] = static_cast<char>(symlinkMode >> (i * 8));
            return true;
        }
        offset = next;
    }
    return false;
}

std::string readBytes(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void testReadAndVerify() {
    const fs::path directory = tempDir();
    const std::string payload = "PK\x03\x04 test zip payload bytes";
    const fs::path package = makePackage(directory, payload, R"({"version":"0.2.1","unpackedSize":4096})");
    PayloadInfo info;
    std::string error;
    EXPECT(ot::setup::readPayloadInfo(package, info, error));
    EXPECT(error.empty());
    EXPECT_EQ(info.version, std::string("0.2.1"));
    EXPECT_EQ(info.unpackedSize, static_cast<uint64_t>(4096));
    EXPECT_EQ(info.payloadLength, static_cast<uint64_t>(payload.size()));

    const fs::path output = directory / L"staging" / L"payload.zip";
    EXPECT(ot::setup::copyAndVerifyPayload(package, info, output, error));
    EXPECT(error.empty());
    EXPECT_EQ(readBytes(output), payload);

    {
        std::fstream corrupt(package, std::ios::binary | std::ios::in | std::ios::out);
        corrupt.seekp(static_cast<std::streamoff>(info.payloadOffset + 3));
        const char changed = 'X';
        corrupt.write(&changed, 1);
    }
    const fs::path rejected = directory / L"staging" / L"tampered.zip";
    EXPECT(!ot::setup::copyAndVerifyPayload(package, info, rejected, error));
    EXPECT(error.find("SHA-256") != std::string::npos);
    EXPECT(!fs::exists(rejected));

    std::error_code ec;
    fs::remove_all(directory, ec);
    EXPECT(!ec);
}

void testMalformedPackages() {
    const fs::path directory = tempDir();
    PayloadInfo info;
    std::string error;
    EXPECT(!ot::setup::readPayloadInfo(directory / L"missing.exe", info, error));

    const fs::path badMagic = makePackage(directory, "zip", R"({"version":"1.0.0","unpackedSize":1})", "NOTMAGIC");
    EXPECT(!ot::setup::readPayloadInfo(badMagic, info, error));
    EXPECT(error.find("marker") != std::string::npos);

    const fs::path badMetadata = makePackage(directory, "zip", "{broken");
    EXPECT(!ot::setup::readPayloadInfo(badMetadata, info, error));
    EXPECT(error.find("metadata") != std::string::npos);

    const fs::path negativeSize = makePackage(directory, "zip", R"({"version":"1.0.0","unpackedSize":-1})");
    EXPECT(!ot::setup::readPayloadInfo(negativeSize, info, error));
    EXPECT(error.find("fields") != std::string::npos);

    const fs::path fractionalSize = makePackage(directory, "zip", R"({"version":"1.0.0","unpackedSize":1.5})");
    EXPECT(!ot::setup::readPayloadInfo(fractionalSize, info, error));
    EXPECT(error.find("fields") != std::string::npos);

    const fs::path oversized = makePackage(directory, "zip",
        R"({"version":"1.0.0","unpackedSize":2147483649})");
    EXPECT(!ot::setup::readPayloadInfo(oversized, info, error));
    EXPECT(error.find("supported limit") != std::string::npos);

    std::error_code ec;
    fs::remove_all(directory, ec);
    EXPECT(!ec);
}

void testSafeExtraction() {
    const fs::path directory = tempDir();
    const std::string archive = makeZip({{"OmniTune.exe", "native executable"},
                                         {"assets/icons/logo.svg", "<svg/>"},
                                         {"x", "single-character path"},
                                         {"empty/", ""}});
    const fs::path package = makePackage(directory, archive,
        R"({"version":"0.2.1","unpackedSize":4096})");
    PayloadInfo info;
    std::string error;
    EXPECT(ot::setup::readPayloadInfo(package, info, error));
    const fs::path stage = directory / L"stage";
    EXPECT(ot::setup::verifyAndUnpackPayload(package, info, stage, error));
    EXPECT(error.empty());
    EXPECT_EQ(readBytes(stage / L"OmniTune.exe"), std::string("native executable"));
    EXPECT_EQ(readBytes(stage / L"assets" / L"icons" / L"logo.svg"), std::string("<svg/>"));
    EXPECT_EQ(readBytes(stage / L"x"), std::string("single-character path"));
    EXPECT(fs::is_directory(stage / L"empty"));
    EXPECT(!fs::exists(stage / L"payload.zip"));

    const fs::path cancelledStage = directory / L"cancelled-stage";
    bool reachedExtraction = false;
    const auto cancelExtraction = [&](uint64_t, uint64_t, std::string_view phase) {
        if (phase == "extract") { reachedExtraction = true; return false; }
        return true;
    };
    EXPECT(!ot::setup::verifyAndUnpackPayload(package, info, cancelledStage, error, cancelExtraction));
    EXPECT(reachedExtraction);
    EXPECT(error.find("cancelled") != std::string::npos);
    EXPECT(!fs::exists(cancelledStage / L"OmniTune.exe"));
    EXPECT(!fs::exists(cancelledStage / L"payload.zip"));

    const std::string traversal = makeZip({{"../stage-evil/pwn.txt", "escape"}});
    const fs::path malicious = makePackage(directory, traversal,
        R"({"version":"0.2.1","unpackedSize":4096})");
    PayloadInfo maliciousInfo;
    EXPECT(ot::setup::readPayloadInfo(malicious, maliciousInfo, error));
    const fs::path maliciousStage = directory / L"malicious-stage";
    EXPECT(!ot::setup::verifyAndUnpackPayload(malicious, maliciousInfo, maliciousStage, error));
    EXPECT(error.find("Unsafe ZIP") != std::string::npos);
    EXPECT(!fs::exists(directory / L"stage-evil" / L"pwn.txt"));
    EXPECT(!fs::exists(maliciousStage / L"payload.zip"));

    const std::string absolute = makeZip({{"C:/stage-evil/abs.txt", "escape"}});
    const fs::path absolutePackage = makePackage(directory, absolute,
        R"({"version":"0.2.1","unpackedSize":4096})");
    PayloadInfo absoluteInfo;
    EXPECT(ot::setup::readPayloadInfo(absolutePackage, absoluteInfo, error));
    EXPECT(!ot::setup::verifyAndUnpackPayload(absolutePackage, absoluteInfo, directory / L"absolute-stage", error));
    EXPECT(error.find("absolute") != std::string::npos);

    const std::string alternateStream = makeZip({{"assets/file.txt:payload", "escape"}});
    const fs::path streamPackage = makePackage(directory, alternateStream,
        R"({"version":"0.2.1","unpackedSize":4096})");
    PayloadInfo streamInfo;
    EXPECT(ot::setup::readPayloadInfo(streamPackage, streamInfo, error));
    EXPECT(!ot::setup::verifyAndUnpackPayload(streamPackage, streamInfo, directory / L"stream-stage", error));
    EXPECT(error.find("alternate stream") != std::string::npos);

    std::string symlink = makeZip({{"link", "target"}});
    EXPECT(markUnixSymlink(symlink, "link"));
    const fs::path symlinkPackage = makePackage(directory, symlink,
        R"({"version":"0.2.1","unpackedSize":4096})");
    PayloadInfo symlinkInfo;
    EXPECT(ot::setup::readPayloadInfo(symlinkPackage, symlinkInfo, error));
    EXPECT(!ot::setup::verifyAndUnpackPayload(symlinkPackage, symlinkInfo, directory / L"symlink-stage", error));
    EXPECT(error.find("symbolic link") != std::string::npos);

    const std::string reserved = makeZip({{"payload.zip", "clobber"}});
    const fs::path reservedPackage = makePackage(directory, reserved,
        R"({"version":"0.2.1","unpackedSize":4096})");
    PayloadInfo reservedInfo;
    EXPECT(ot::setup::readPayloadInfo(reservedPackage, reservedInfo, error));
    EXPECT(!ot::setup::verifyAndUnpackPayload(reservedPackage, reservedInfo, directory / L"reserved-stage", error));
    EXPECT(error.find("reserved") != std::string::npos);

    const std::string devName = makeZip({{"COM1.txt", "device"}});
    const fs::path devPackage = makePackage(directory, devName,
        R"({"version":"0.2.1","unpackedSize":4096})");
    PayloadInfo devInfo;
    EXPECT(ot::setup::readPayloadInfo(devPackage, devInfo, error));
    EXPECT(!ot::setup::verifyAndUnpackPayload(devPackage, devInfo, directory / L"dev-stage", error));
    EXPECT(error.find("reserved device") != std::string::npos);

    const std::string dotTrick = makeZip({{"./dot.txt", "dot"}});
    const fs::path dotPackage = makePackage(directory, dotTrick,
        R"({"version":"0.2.1","unpackedSize":4096})");
    PayloadInfo dotInfo;
    EXPECT(ot::setup::readPayloadInfo(dotPackage, dotInfo, error));
    EXPECT(!ot::setup::verifyAndUnpackPayload(dotPackage, dotInfo, directory / L"dot-stage", error));
    EXPECT(error.find("dot") != std::string::npos);

    const std::string trailDot = makeZip({{"bad.", "trail"}});
    const fs::path trailPackage = makePackage(directory, trailDot,
        R"({"version":"0.2.1","unpackedSize":4096})");
    PayloadInfo trailInfo;
    EXPECT(ot::setup::readPayloadInfo(trailPackage, trailInfo, error));
    EXPECT(!ot::setup::verifyAndUnpackPayload(trailPackage, trailInfo, directory / L"trail-stage", error));
    EXPECT(error.find("trailing dot") != std::string::npos);

    const std::string tempCollision = makeZip({{"file.setup-tmp", "archive entry"}, {"file", "target entry"}});
    const fs::path collisionPackage = makePackage(directory, tempCollision,
        R"({"version":"0.2.1","unpackedSize":4096})");
    PayloadInfo collisionInfo;
    EXPECT(ot::setup::readPayloadInfo(collisionPackage, collisionInfo, error));
    EXPECT(!ot::setup::verifyAndUnpackPayload(collisionPackage, collisionInfo, directory / L"collision-stage", error));
    EXPECT(error.find("temporary") != std::string::npos);

    PayloadInfo tooSmallInfo = info;
    tooSmallInfo.unpackedSize = 1;
    EXPECT(!ot::setup::verifyAndUnpackPayload(package, tooSmallInfo, directory / L"small-stage", error));
    EXPECT(error.find("declared") != std::string::npos);

    PayloadInfo expansionLimitInfo = info;
    expansionLimitInfo.unpackedSize = 2ull * 1024 * 1024 * 1024 + 1;
    EXPECT(!ot::setup::verifyAndUnpackPayload(package, expansionLimitInfo, directory / L"over-limit-stage", error));
    EXPECT(error.find("supported limit") != std::string::npos);

    EXPECT(!ot::setup::verifyAndUnpackPayload(package, info, stage, error)); // caller must provide an empty staging dir
    std::error_code ec;
    fs::remove_all(directory, ec);
    EXPECT(!ec);
}

} // namespace

int main() {
    testReadAndVerify();
    testMalformedPackages();
    testSafeExtraction();
    return ottest::report("setup_payload_test");
}
