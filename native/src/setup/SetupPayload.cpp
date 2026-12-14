#include "setup/SetupPayload.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace ot::setup {
namespace {

constexpr uint64_t kFooterSize = 64;
constexpr uint64_t kMaxMetadataSize = 64 * 1024;
constexpr uint64_t kMaxUnpackedSize = 2ull * 1024 * 1024 * 1024;
constexpr std::string_view kMagic = "OTSETUP1";

uint64_t readLe64(const uint8_t* bytes) {
    uint64_t value = 0;
    for (unsigned index = 0; index < 8; ++index)
        value |= static_cast<uint64_t>(bytes[index]) << (index * 8);
    return value;
}

void writeError(std::string& error, std::string_view message) {
    error.assign(message);
}

class Sha256 final {
public:
    Sha256() {
        if (::BCryptOpenAlgorithmProvider(&_algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return;
        DWORD resultBytes = 0;
        if (::BCryptGetProperty(_algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&_objectLength),
                                sizeof(_objectLength), &resultBytes, 0) < 0) {
            close();
            return;
        }
        _object.resize(_objectLength);
        if (::BCryptCreateHash(_algorithm, &_hash, _object.data(), _objectLength, nullptr, 0, 0) < 0) close();
    }

    ~Sha256() { close(); }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    bool valid() const { return _hash != nullptr; }

    bool append(const uint8_t* bytes, ULONG length) {
        return valid() && ::BCryptHashData(_hash, const_cast<PUCHAR>(bytes), length, 0) >= 0;
    }

    bool finish(std::array<uint8_t, 32>& digest) {
        return valid() && ::BCryptFinishHash(_hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    }

private:
    void close() {
        if (_hash) ::BCryptDestroyHash(_hash);
        if (_algorithm) ::BCryptCloseAlgorithmProvider(_algorithm, 0);
        _hash = nullptr;
        _algorithm = nullptr;
    }

    BCRYPT_ALG_HANDLE _algorithm = nullptr;
    BCRYPT_HASH_HANDLE _hash = nullptr;
    DWORD _objectLength = 0;
    std::vector<uint8_t> _object;
};

bool seek(std::ifstream& input, uint64_t offset) {
    if (offset > static_cast<uint64_t>((std::numeric_limits<std::streamoff>::max)())) return false;
    input.clear();
    input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    return input.good();
}

bool parseFooter(const std::filesystem::path& setupExe, PayloadInfo& info, std::string& error) {
    std::error_code ec;
    const uint64_t fileLength = std::filesystem::file_size(setupExe, ec);
    if (ec || fileLength < kFooterSize) {
        writeError(error, "Setup package is incomplete or missing embedded payload.");
        return false;
    }

    std::ifstream input(setupExe, std::ios::binary);
    std::array<uint8_t, kFooterSize> footer{};
    if (!input || !seek(input, fileLength - kFooterSize) ||
        !input.read(reinterpret_cast<char*>(footer.data()), static_cast<std::streamsize>(footer.size()))) {
        writeError(error, "Cannot read setup package footer.");
        return false;
    }
    if (!std::equal(kMagic.begin(), kMagic.end(), footer.begin() + 56)) {
        writeError(error, "Setup package payload marker not found. Please re-download OmniTune Setup.");
        return false;
    }

    const uint64_t offset = readLe64(footer.data());
    const uint64_t length = readLe64(footer.data() + 8);
    const uint64_t metadataLength = readLe64(footer.data() + 16);
    if (offset == 0 || length == 0 || metadataLength == 0 || metadataLength > kMaxMetadataSize ||
        offset > fileLength || length > fileLength - offset || metadataLength > fileLength - offset - length ||
        fileLength - offset - length - metadataLength != kFooterSize) {
        writeError(error, "Setup package header is corrupted. Please re-download OmniTune Setup.");
        return false;
    }

    std::vector<char> metadata(static_cast<std::size_t>(metadataLength));
    if (!seek(input, offset + length) || !input.read(metadata.data(), static_cast<std::streamsize>(metadata.size()))) {
        writeError(error, "Cannot read setup package metadata.");
        return false;
    }
    const auto document = nlohmann::json::parse(metadata.begin(), metadata.end(), nullptr, false);
    if (document.is_discarded() || !document.is_object()) {
        writeError(error, "Setup package metadata is invalid.");
        return false;
    }

    PayloadInfo parsed;
    parsed.payloadOffset = offset;
    parsed.payloadLength = length;
    std::copy(footer.begin() + 24, footer.begin() + 56, parsed.sha256.begin());
    try {
        const auto version = document.find("version");
        parsed.version = version == document.end() ? "0.2.0" : version->get<std::string>();
        const auto unpacked = document.find("unpackedSize");
        if (unpacked == document.end()) {
            if (length > (std::numeric_limits<uint64_t>::max)() / 2) {
                writeError(error, "Setup package metadata has an invalid unpacked size.");
                return false;
            }
            parsed.unpackedSize = length * 2;
        } else if (unpacked->is_number_unsigned()) {
            parsed.unpackedSize = unpacked->get<uint64_t>();
        } else if (unpacked->is_number_integer()) {
            const int64_t value = unpacked->get<int64_t>();
            if (value < 0) throw std::out_of_range("negative unpacked size");
            parsed.unpackedSize = static_cast<uint64_t>(value);
        } else {
            throw std::out_of_range("non-integer unpacked size");
        }
    } catch (...) {
        writeError(error, "Setup package metadata has invalid fields.");
        return false;
    }
    if (parsed.unpackedSize == 0 || parsed.unpackedSize > kMaxUnpackedSize) {
        writeError(error, "Setup package unpacked size is outside the supported limit.");
        return false;
    }
    info = std::move(parsed);
    error.clear();
    return true;
}

} // namespace

bool readPayloadInfo(const std::filesystem::path& setupExe, PayloadInfo& info, std::string& error) {
    info = {};
    if (setupExe.empty()) {
        writeError(error, "Cannot locate setup executable.");
        return false;
    }
    return parseFooter(setupExe, info, error);
}

bool copyAndVerifyPayload(const std::filesystem::path& setupExe, const PayloadInfo& info,
                          const std::filesystem::path& destination, std::string& error,
                          const SetupIoProgressFn& progress) {
    error.clear();
    if (setupExe.empty() || destination.empty() || info.payloadOffset == 0 || info.payloadLength == 0 ||
        info.payloadLength > static_cast<uint64_t>((std::numeric_limits<std::streamsize>::max)())) {
        writeError(error, "Setup payload copy arguments are invalid.");
        return false;
    }

    std::error_code ec;
    const uint64_t fileLength = std::filesystem::file_size(setupExe, ec);
    if (ec || info.payloadOffset > fileLength || info.payloadLength > fileLength - info.payloadOffset) {
        writeError(error, "Setup payload range is outside the package.");
        return false;
    }

    auto temporary = destination;
    temporary += L".tmp";
    if (!destination.parent_path().empty()) std::filesystem::create_directories(destination.parent_path(), ec);
    if (ec) {
        writeError(error, "Cannot create setup payload destination directory.");
        return false;
    }

    std::ifstream input(setupExe, std::ios::binary);
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!input || !output || !seek(input, info.payloadOffset)) {
        output.close();
        std::filesystem::remove(temporary, ec);
        writeError(error, "Cannot open setup payload files.");
        return false;
    }

    Sha256 hasher;
    if (!hasher.valid()) {
        output.close();
        std::filesystem::remove(temporary, ec);
        writeError(error, "Windows SHA-256 provider could not be initialized.");
        return false;
    }
    std::array<uint8_t, 128 * 1024> buffer{};
    uint64_t remaining = info.payloadLength;
    while (remaining > 0) {
        const auto toRead = static_cast<std::streamsize>((std::min<uint64_t>)(remaining, buffer.size()));
        input.read(reinterpret_cast<char*>(buffer.data()), toRead);
        if (input.gcount() != toRead || !hasher.append(buffer.data(), static_cast<ULONG>(toRead))) {
            output.close();
            std::filesystem::remove(temporary, ec);
            writeError(error, "Setup payload could not be read or hashed.");
            return false;
        }
        output.write(reinterpret_cast<const char*>(buffer.data()), toRead);
        if (!output) {
            output.close();
            std::filesystem::remove(temporary, ec);
            writeError(error, "Setup payload could not be copied.");
            return false;
        }
        remaining -= static_cast<uint64_t>(toRead);
        if (progress && !progress(info.payloadLength - remaining, info.payloadLength, "verify")) {
            output.close();
            std::filesystem::remove(temporary, ec);
            writeError(error, "Operation cancelled by user.");
            return false;
        }
    }
    output.flush();
    output.close();
    if (!output) {
        std::filesystem::remove(temporary, ec);
        writeError(error, "Setup payload copy could not be finalized.");
        return false;
    }

    std::array<uint8_t, 32> actual{};
    if (!hasher.finish(actual)) {
        std::filesystem::remove(temporary, ec);
        writeError(error, "Setup payload SHA-256 could not be finalized.");
        return false;
    }
    uint8_t different = 0;
    for (std::size_t i = 0; i < actual.size(); ++i) different |= actual[i] ^ info.sha256[i];
    if (different != 0) {
        std::filesystem::remove(temporary, ec);
        writeError(error, "Package integrity check failed (SHA-256 mismatch). Please re-download OmniTune Setup.");
        return false;
    }

    if (!::MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(temporary, ec);
        writeError(error, "Verified setup payload could not replace the destination file.");
        return false;
    }
    return true;
}

} // namespace ot::setup
