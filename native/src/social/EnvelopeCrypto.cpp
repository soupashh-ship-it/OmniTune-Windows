#include "social/EnvelopeCrypto.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace ot::social {

namespace {

bool gcmOp(bool encrypt, const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, std::size_t aadLen,
           const uint8_t* in, std::size_t inLen, uint8_t* out, uint8_t tag[16]) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    if (!BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0))) return false;
    struct AlgGuard {
        BCRYPT_ALG_HANDLE h;
        ~AlgGuard() { if (h) ::BCryptCloseAlgorithmProvider(h, 0); }
    } algGuard{hAlg};

    if (!BCRYPT_SUCCESS(::BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE,
                                            reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                                            sizeof(BCRYPT_CHAIN_MODE_GCM), 0))) {
        return false;
    }

    BCRYPT_KEY_HANDLE hKey = nullptr;
    if (!BCRYPT_SUCCESS(::BCryptGenerateSymmetricKey(hAlg, &hKey, nullptr, 0, const_cast<PUCHAR>(key), 32, 0))) {
        return false;
    }
    struct KeyGuard {
        BCRYPT_KEY_HANDLE h;
        ~KeyGuard() { if (h) ::BCryptDestroyKey(h); }
    } keyGuard{hKey};

    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = const_cast<PUCHAR>(nonce);
    info.cbNonce = 12;
    info.pbAuthData = const_cast<PUCHAR>(aad);
    info.cbAuthData = static_cast<ULONG>(aadLen);
    info.pbTag = tag;
    info.cbTag = 16;

    ULONG resultLen = 0;
    uint8_t dummy = 0;
    PUCHAR inPtr = inLen > 0 ? const_cast<PUCHAR>(in) : &dummy;
    PUCHAR outPtr = inLen > 0 ? out : &dummy;
    const NTSTATUS st = encrypt
                            ? ::BCryptEncrypt(hKey, inPtr, static_cast<ULONG>(inLen), &info, nullptr, 0, outPtr,
                                              static_cast<ULONG>(inLen), &resultLen, 0)
                            : ::BCryptDecrypt(hKey, inPtr, static_cast<ULONG>(inLen), &info, nullptr, 0, outPtr,
                                              static_cast<ULONG>(inLen), &resultLen, 0);
    return BCRYPT_SUCCESS(st) && resultLen == inLen;
}

} // namespace

std::vector<uint8_t> randomBytes(std::size_t n) {
    if (n > (std::numeric_limits<ULONG>::max)()) return {};
    std::vector<uint8_t> out(n);
    if (n > 0 && !BCRYPT_SUCCESS(::BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(n),
                                                   BCRYPT_USE_SYSTEM_PREFERRED_RNG))) return {};
    return out;
}

std::vector<uint8_t> sha256Bytes(const uint8_t* data, std::size_t size) {
    std::vector<uint8_t> out(32);
    uint8_t dummy = 0;
    if (size > (std::numeric_limits<ULONG>::max)() ||
        !BCRYPT_SUCCESS(::BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                         size > 0 ? const_cast<PUCHAR>(data) : &dummy, static_cast<ULONG>(size), out.data(), 32)))
        return {};
    return out;
}

std::vector<uint8_t> sha256Bytes(std::string_view text) {
    return sha256Bytes(reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

std::string hexLower(const uint8_t* data, std::size_t size) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        out.push_back(kHex[data[i] >> 4]);
        out.push_back(kHex[data[i] & 0xF]);
    }
    return out;
}

std::string base64UrlEncode(const uint8_t* data, std::size_t size) {
    static constexpr char kAlpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    out.reserve((size * 4 + 2) / 3);
    std::size_t i = 0;
    while (i + 3 <= size) {
        const uint32_t v = (uint32_t{data[i]} << 16) | (uint32_t{data[i + 1]} << 8) | uint32_t{data[i + 2]};
        out.push_back(kAlpha[(v >> 18) & 63]);
        out.push_back(kAlpha[(v >> 12) & 63]);
        out.push_back(kAlpha[(v >> 6) & 63]);
        out.push_back(kAlpha[v & 63]);
        i += 3;
    }
    if (size - i == 1) {
        const uint32_t v = uint32_t{data[i]} << 16;
        out.push_back(kAlpha[(v >> 18) & 63]);
        out.push_back(kAlpha[(v >> 12) & 63]);
    } else if (size - i == 2) {
        const uint32_t v = (uint32_t{data[i]} << 16) | (uint32_t{data[i + 1]} << 8);
        out.push_back(kAlpha[(v >> 18) & 63]);
        out.push_back(kAlpha[(v >> 12) & 63]);
        out.push_back(kAlpha[(v >> 6) & 63]);
    }
    return out;
}

std::optional<std::vector<uint8_t>> base64UrlDecode(std::string_view input) {
    auto val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-' || c == '+') return 62;
        if (c == '_' || c == '/') return 63;
        return -1;
    };
    while (!input.empty() && input.back() == '=') input.remove_suffix(1);
    std::vector<uint8_t> out;
    out.reserve((input.size() * 3) / 4);
    uint32_t acc = 0;
    int bits = 0;
    for (unsigned char c : input) {
        const int d = val(c);
        if (d < 0) return std::nullopt;
        acc = (acc << 6) | static_cast<uint32_t>(d);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
        }
    }
    return out;
}

bool aesGcmEncrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, std::size_t aadLen,
                   const uint8_t* plain, std::size_t plainLen, std::vector<uint8_t>& cipherOut,
                   uint8_t tagOut[16]) {
    cipherOut.resize(plainLen);
    return gcmOp(true, key, nonce, aad, aadLen, plain, plainLen, cipherOut.data(), tagOut);
}

bool aesGcmDecrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, std::size_t aadLen,
                   const uint8_t* cipher, std::size_t cipherLen, const uint8_t tag[16],
                   std::vector<uint8_t>& plainOut) {
    plainOut.resize(cipherLen);
    uint8_t tagCopy[16];
    std::memcpy(tagCopy, tag, 16);
    return gcmOp(false, key, nonce, aad, aadLen, cipher, cipherLen, plainOut.data(), tagCopy);
}

std::vector<uint8_t> sealJamEnvelope(const uint8_t key[32], std::string_view topic, std::string_view plaintext) {
    const auto nonce = randomBytes(12);
    if (nonce.size() != 12) return {};
    std::vector<uint8_t> ct;
    uint8_t tag[16]{};
    if (!aesGcmEncrypt(key, nonce.data(), reinterpret_cast<const uint8_t*>(topic.data()), topic.size(),
                       reinterpret_cast<const uint8_t*>(plaintext.data()), plaintext.size(), ct, tag)) {
        return {};
    }
    std::vector<uint8_t> wire;
    wire.reserve(2 + 12 + ct.size() + 16);
    wire.push_back('J');
    wire.push_back(1);
    wire.insert(wire.end(), nonce.begin(), nonce.end());
    wire.insert(wire.end(), ct.begin(), ct.end());
    wire.insert(wire.end(), tag, tag + 16);
    return wire;
}

std::optional<std::string> openJamEnvelope(const uint8_t key[32], std::string_view topic, const uint8_t* wire,
                                           std::size_t wireLen) {
    if (!wire || wireLen < 30 || wire[0] != 'J' || wire[1] != 1) return std::nullopt;
    const uint8_t* nonce = wire + 2;
    const std::size_t ctLen = wireLen - 30;
    const uint8_t* ct = wire + 14;
    const uint8_t* tag = wire + 14 + ctLen;
    std::vector<uint8_t> pt;
    if (!aesGcmDecrypt(key, nonce, reinterpret_cast<const uint8_t*>(topic.data()), topic.size(), ct, ctLen, tag, pt)) {
        return std::nullopt;
    }
    return std::string(reinterpret_cast<const char*>(pt.data()), pt.size());
}

std::vector<uint8_t> sealBlendPayload(const uint8_t key[32], std::string_view topic, std::string_view plaintext) {
    const auto nonce = randomBytes(12);
    if (nonce.size() != 12) return {};
    std::vector<uint8_t> ct;
    uint8_t tag[16]{};
    if (!aesGcmEncrypt(key, nonce.data(), reinterpret_cast<const uint8_t*>(topic.data()), topic.size(),
                       reinterpret_cast<const uint8_t*>(plaintext.data()), plaintext.size(), ct, tag)) {
        return {};
    }
    std::vector<uint8_t> wire;
    wire.reserve(12 + 16 + ct.size());
    wire.insert(wire.end(), nonce.begin(), nonce.end());
    wire.insert(wire.end(), tag, tag + 16);
    wire.insert(wire.end(), ct.begin(), ct.end());
    return wire;
}

std::optional<std::string> openBlendPayload(const uint8_t key[32], std::string_view topic, const uint8_t* wire,
                                            std::size_t wireLen) {
    if (!wire || wireLen < 28) return std::nullopt;
    const uint8_t* nonce = wire;
    const uint8_t* tag = wire + 12;
    const uint8_t* ct = wire + 28;
    const std::size_t ctLen = wireLen - 28;
    std::vector<uint8_t> pt;
    if (!aesGcmDecrypt(key, nonce, reinterpret_cast<const uint8_t*>(topic.data()), topic.size(), ct, ctLen, tag, pt)) {
        return std::nullopt;
    }
    return std::string(reinterpret_cast<const char*>(pt.data()), pt.size());
}

EcdhP256Key::EcdhP256Key(EcdhP256Key&& other) noexcept
    : _alg(std::exchange(other._alg, nullptr)), _key(std::exchange(other._key, nullptr)) {}

EcdhP256Key& EcdhP256Key::operator=(EcdhP256Key&& other) noexcept {
    if (this != &other) {
        if (_key) ::BCryptDestroyKey(static_cast<BCRYPT_KEY_HANDLE>(_key));
        if (_alg) ::BCryptCloseAlgorithmProvider(static_cast<BCRYPT_ALG_HANDLE>(_alg), 0);
        _alg = std::exchange(other._alg, nullptr);
        _key = std::exchange(other._key, nullptr);
    }
    return *this;
}

EcdhP256Key::~EcdhP256Key() {
    if (_key) ::BCryptDestroyKey(static_cast<BCRYPT_KEY_HANDLE>(_key));
    if (_alg) ::BCryptCloseAlgorithmProvider(static_cast<BCRYPT_ALG_HANDLE>(_alg), 0);
}

std::optional<EcdhP256Key> EcdhP256Key::generate() {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (!BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDH_P256_ALGORITHM, nullptr, 0))) {
        return std::nullopt;
    }
    BCRYPT_KEY_HANDLE key = nullptr;
    if (!BCRYPT_SUCCESS(::BCryptGenerateKeyPair(alg, &key, 256, 0)) ||
        !BCRYPT_SUCCESS(::BCryptFinalizeKeyPair(key, 0))) {
        if (key) ::BCryptDestroyKey(key);
        ::BCryptCloseAlgorithmProvider(alg, 0);
        return std::nullopt;
    }
    EcdhP256Key out;
    out._alg = alg;
    out._key = key;
    return out;
}

std::vector<uint8_t> EcdhP256Key::publicKey() const {
    if (!_key) return {};
    ULONG needed = 0;
    if (!BCRYPT_SUCCESS(::BCryptExportKey(static_cast<BCRYPT_KEY_HANDLE>(_key), nullptr, BCRYPT_ECCPUBLIC_BLOB,
                                          nullptr, 0, &needed, 0)) ||
        needed != sizeof(BCRYPT_ECCKEY_BLOB) + 64) {
        return {};
    }
    std::vector<uint8_t> blob(needed);
    if (!BCRYPT_SUCCESS(::BCryptExportKey(static_cast<BCRYPT_KEY_HANDLE>(_key), nullptr, BCRYPT_ECCPUBLIC_BLOB,
                                          blob.data(), needed, &needed, 0))) {
        return {};
    }
    return std::vector<uint8_t>(blob.begin() + sizeof(BCRYPT_ECCKEY_BLOB), blob.end());
}

std::optional<std::vector<uint8_t>> EcdhP256Key::deriveSharedKey(const std::vector<uint8_t>& peerPublicKey) const {
    if (!_alg || !_key || peerPublicKey.size() != 64) return std::nullopt;
    std::vector<uint8_t> blob(sizeof(BCRYPT_ECCKEY_BLOB) + 64);
    auto* hdr = reinterpret_cast<BCRYPT_ECCKEY_BLOB*>(blob.data());
    hdr->dwMagic = BCRYPT_ECDH_PUBLIC_P256_MAGIC;
    hdr->cbKey = 32;
    std::memcpy(blob.data() + sizeof(BCRYPT_ECCKEY_BLOB), peerPublicKey.data(), 64);

    BCRYPT_KEY_HANDLE peerKey = nullptr;
    if (!BCRYPT_SUCCESS(::BCryptImportKeyPair(static_cast<BCRYPT_ALG_HANDLE>(_alg), nullptr, BCRYPT_ECCPUBLIC_BLOB,
                                              &peerKey, blob.data(), static_cast<ULONG>(blob.size()), 0))) {
        return std::nullopt;
    }
    struct PeerGuard {
        BCRYPT_KEY_HANDLE h;
        ~PeerGuard() { if (h) ::BCryptDestroyKey(h); }
    } guard{peerKey};

    BCRYPT_SECRET_HANDLE secret = nullptr;
    if (!BCRYPT_SUCCESS(::BCryptSecretAgreement(static_cast<BCRYPT_KEY_HANDLE>(_key), peerKey, &secret, 0))) {
        return std::nullopt;
    }
    struct SecretGuard {
        BCRYPT_SECRET_HANDLE h;
        ~SecretGuard() { if (h) ::BCryptDestroySecret(h); }
    } sguard{secret};

    // Derive raw secret agreement and run an explicit domain-separated SHA-256 KDF.
    ULONG size = 0;
    if (!BCRYPT_SUCCESS(::BCryptDeriveKey(secret, BCRYPT_KDF_HASH, nullptr, nullptr, 0, &size, 0)) || size == 0 ||
        size > 4096) {
        return std::nullopt;
    }
    std::vector<uint8_t> raw(size);
    if (!BCRYPT_SUCCESS(::BCryptDeriveKey(secret, BCRYPT_KDF_HASH, nullptr, raw.data(), size, &size, 0))) {
        ::SecureZeroMemory(raw.data(), raw.size());
        return std::nullopt;
    }
    raw.resize(size);
    static constexpr std::string_view kDomain = "OmniTune-ECDH-P256-KDF-v1";
    std::vector<uint8_t> kdfInput;
    kdfInput.reserve(kDomain.size() + 1 + raw.size());
    kdfInput.insert(kdfInput.end(), kDomain.begin(), kDomain.end());
    kdfInput.push_back(0x00);
    kdfInput.insert(kdfInput.end(), raw.begin(), raw.end());
    auto digest = sha256Bytes(kdfInput.data(), kdfInput.size());
    ::SecureZeroMemory(raw.data(), raw.size());
    ::SecureZeroMemory(kdfInput.data(), kdfInput.size());
    if (digest.size() != 32) return std::nullopt;
    return digest;
}

} // namespace ot::social
