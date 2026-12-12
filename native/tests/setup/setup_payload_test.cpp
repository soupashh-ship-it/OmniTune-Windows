#include "setup/SetupPayload.h"
#include "TestHarness.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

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
    const fs::path path = directory / L"setup.exe";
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

    std::error_code ec;
    fs::remove_all(directory, ec);
    EXPECT(!ec);
}

} // namespace

int main() {
    testReadAndVerify();
    testMalformedPackages();
    return ottest::report("setup_payload_test");
}
