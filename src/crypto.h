// JopXP - self-contained crypto for Joplin sync end-to-end encryption.
// Implements Joplin native methods (KeyV1=8, FileV1=9, StringV1=10, StringKeyV1=11)
// and can decrypt legacy SJCL CCM methods (SJCL3=3, SJCL4=4, SJCL1a=5, SJCL1b=7).
#pragma once
#include <string>

namespace crypto {

std::string randomBytes(size_t n);
std::string sha256(const std::string& data);
std::string sha512(const std::string& data);
std::string hmacSha256(const std::string& key, const std::string& msg);
std::string pbkdf2Sha256(const std::string& password, const std::string& salt, int iterations, size_t dkLen);
std::string pbkdf2Sha512(const std::string& password, const std::string& salt, int iterations, size_t dkLen);

// AES-256-GCM with a 96-bit IV. The tag is 16 bytes and is NOT appended to ct.
std::string aesGcmEncrypt(const std::string& key32, const std::string& iv12, const std::string& plain,
                          const std::string& aad, std::string& tag16);
bool aesGcmDecrypt(const std::string& key32, const std::string& iv12, const std::string& ct,
                   const std::string& tag16, const std::string& aad, std::string& plain);

// AES-CCM as used by SJCL (ciphertext includes the tag at the end).
bool aesCcmDecrypt(const std::string& key, const std::string& iv, const std::string& ctWithTag,
                   const std::string& aad, int tagBytes, std::string& plain);
bool aesCcmEncrypt(const std::string& key, const std::string& iv, const std::string& plain,
                   const std::string& aad, int tagBytes, std::string& ctWithTag);

// JED01 header helpers. Returns true when the text starts with "JED" and has a valid header.
bool isEncryptedMessage(const std::string& text);
bool parseHeader(const std::string& message, int& method, std::string& masterKeyId, size_t& payloadOffset);

// Master key encryption (methods 8 / 11 / legacy SJCL). keyOut is the decrypted hex string.
bool encryptMasterKey(const std::string& password, const std::string& masterKeyHex, std::string& contentJson, std::wstring& err);
bool decryptMasterKey(int method, const std::string& password, const std::string& content, std::wstring& masterKeyHex, std::wstring& err);

// Item text message encryption / decryption (methods 10, legacy 5/7).
bool encryptText(int method, const std::string& keyStr, const std::string& masterKeyId, const std::wstring& plainText,
                 std::string& outMessage, std::wstring& err);
bool decryptText(const std::string& keyStr, const std::string& message, std::wstring& outPlainText,
                 int& methodOut, std::string& keyIdOut, std::wstring& err);

// Resource blob encryption / decryption (method 9). Input and output are the raw binary blob.
bool encryptFile(const std::string& keyStr, const std::string& masterKeyId, const std::string& binary,
                 std::string& outMessage, std::wstring& err);
bool decryptFile(const std::string& keyStr, const std::string& message, std::string& outBinary,
                 int& methodOut, std::string& keyIdOut, std::wstring& err);

std::string hexDecode(const std::string& hex);

} // namespace crypto
