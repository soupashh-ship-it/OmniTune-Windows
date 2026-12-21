#pragma once
// BCrypt AES-256-GCM envelopes, SHA-256, CSPRNG, and base64url invite codec matching v0.2.1
// ListenTogetherService (J\x01 || nonce[12] || ct || tag[16]) and BlendService (nonce[12] || tag[16] || ct).

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::social {

std::vector<uint8_t> randomBytes(std::size_t n);
std::vector<uint8_t> sha256Bytes(const uint8_t* data, std::size_t size);
std::vector<uint8_t> sha256Bytes(std::string_view text);
std::string hexLower(const uint8_t* data, std::size_t size);

std::string base64UrlEncode(const uint8_t* data, std::size_t size);
std::optional<std::vector<uint8_t>> base64UrlDecode(std::string_view input);

bool aesGcmEncrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, std::size_t aadLen,
                   const uint8_t* plain, std::size_t plainLen, std::vector<uint8_t>& cipherOut,
                   uint8_t tagOut[16]);

bool aesGcmDecrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, std::size_t aadLen,
                   const uint8_t* cipher, std::size_t cipherLen, const uint8_t tag[16],
                   std::vector<uint8_t>& plainOut);

// Jam wire envelope: 'J' '\x01' || nonce[12] || ct || tag[16]
std::vector<uint8_t> sealJamEnvelope(const uint8_t key[32], std::string_view topic, std::string_view plaintext);
std::optional<std::string> openJamEnvelope(const uint8_t key[32], std::string_view topic, const uint8_t* wire,
                                           std::size_t wireLen);

// Blend wire envelope: nonce[12] || tag[16] || ct
std::vector<uint8_t> sealBlendPayload(const uint8_t key[32], std::string_view topic, std::string_view plaintext);
std::optional<std::string> openBlendPayload(const uint8_t key[32], std::string_view topic, const uint8_t* wire,
                                            std::size_t wireLen);

// ECDH P-256 ephemeral key pair for per-guest sealed Jam invite rotation (revoked guests cannot decrypt new room links).
class EcdhP256Key {
public:
    EcdhP256Key() = default;
    EcdhP256Key(EcdhP256Key&& other) noexcept;
    EcdhP256Key& operator=(EcdhP256Key&& other) noexcept;
    ~EcdhP256Key();
    EcdhP256Key(const EcdhP256Key&) = delete;
    EcdhP256Key& operator=(const EcdhP256Key&) = delete;

    static std::optional<EcdhP256Key> generate();
    bool valid() const { return _key != nullptr; }
    // 64-byte raw X || Y big-endian public point.
    std::vector<uint8_t> publicKey() const;
    // 32-byte SHA-256 derived symmetric key from peer's 64-byte X || Y public point.
    std::optional<std::vector<uint8_t>> deriveSharedKey(const std::vector<uint8_t>& peerPublicKey) const;

private:
    void* _alg = nullptr;
    void* _key = nullptr;
};

} // namespace ot::social
