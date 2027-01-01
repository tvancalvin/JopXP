// JopXP - small Windows test helper for the crypto module (run under Wine).
// File-based commands so Python can cross-check against a Joplin-format reference.
#include "../src/core/crypto.h"
#include "../src/core/util.h"
#include <cstdio>
#include <string>

static std::string readBin(const std::wstring& path) {
    std::string data;
    if (!util::readFile(path, data)) { std::fprintf(stderr, "cannot read %ls\n", path.c_str()); std::exit(3); }
    return data;
}
static void writeBin(const std::wstring& path, const std::string& data) {
    if (!util::writeFile(path, data)) { std::fprintf(stderr, "cannot write %ls\n", path.c_str()); std::exit(4); }
}
static void fail(const std::wstring& err) { std::fprintf(stderr, "ERR: %ls\n", err.c_str()); std::exit(2); }

int main(int argc, char** argv) {
    if (argc < 2) return 1;
    std::wstring cmd = util::widen(argv[1]);
    auto arg = [&](int i) { return util::widen(argv[i]); };
    if (cmd == L"selftest") {
        if (util::hexEncode(crypto::sha256("abc")) != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") { std::printf("sha256 mismatch\n"); return 10; }
        if (util::hexEncode(crypto::sha512("abc")) != "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f") { std::printf("sha512 mismatch\n"); return 11; }
        // GCM roundtrip
        std::string key = crypto::hexDecode("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
        std::string iv = crypto::hexDecode("000000000000000000000001");
        std::string tag, out;
        std::string ct = crypto::aesGcmEncrypt(key, iv, "hello world", "aad", tag);
        if (!crypto::aesGcmDecrypt(key, iv, ct, tag, "aad", out) || out != "hello world") { std::printf("gcm mismatch\n"); return 12; }
        // CCM roundtrip (SJCL style, 16-byte iv)
        std::string iv16(16, '\0');
        for (int i = 0; i < 16; ++i) iv16[i] = (char)(i + 1);
        std::string ccm, pt;
        if (!crypto::aesCcmEncrypt(key.substr(0, 16), iv16, "ccm test data", "", 8, ccm) ||
            !crypto::aesCcmDecrypt(key.substr(0, 16), iv16, ccm, "", 8, pt) || pt != "ccm test data") { std::printf("ccm mismatch\n"); return 13; }
        // master key roundtrip
        std::string mkHex;
        for (int i = 0; i < 256; ++i) { char b[3]; std::snprintf(b, sizeof(b), "%02x", (i * 37) & 255); mkHex += b; }
        std::string content; std::wstring err;
        if (!crypto::encryptMasterKey("secret123", mkHex, content, err)) fail(err);
        std::wstring decHex;
        if (!crypto::decryptMasterKey(8, "secret123", content, decHex, err)) fail(err);
        if (util::narrow(decHex) != mkHex) { std::printf("master key mismatch\n"); return 14; }
        if (crypto::decryptMasterKey(8, "wrong", content, decHex, err)) { std::printf("wrong password accepted\n"); return 15; }
        // text roundtrip with unicode and chunking
        std::wstring text = L"Hello \u00e9\u4e2d\U0001F436"; // surrogate pair on 16-bit wchar
        for (int i = 0; i < 70000; ++i) text += L"x";
        std::string id = "0123456789abcdef0123456789abcdef";
        std::string msg;
        if (!crypto::encryptText(10, mkHex, id, text, msg, err)) fail(err);
        std::wstring plain; int method = 0; std::string kid;
        if (!crypto::decryptText(mkHex, msg, plain, method, kid, err)) fail(err);
        if (plain != text || method != 10 || kid != id) { std::printf("text roundtrip mismatch\n"); return 16; }
        // file roundtrip large
        std::string bin;
        for (int i = 0; i < 200000; ++i) bin += (char)((i * 91 + 7) & 255);
        std::string fmsg, fbin;
        if (!crypto::encryptFile(mkHex, id, bin, fmsg, err)) fail(err);
        if (!crypto::decryptFile(mkHex, fmsg, fbin, method, kid, err)) fail(err);
        if (fbin != bin) { std::printf("file roundtrip mismatch\n"); return 17; }
        std::printf("CRYPTO SELFTEST PASSED\n");
        return 0;
    }
    if (cmd == L"enc-master" && argc >= 4) {
        std::string content; std::wstring err;
        if (!crypto::encryptMasterKey(util::narrow(arg(2)), util::narrow(arg(3)), content, err)) fail(err);
        writeBin(arg(4), content);
        return 0;
    }
    if (cmd == L"dec-master" && argc >= 5) {
        int method = _wtoi(arg(2).c_str());
        std::wstring hex, err;
        std::string content = readBin(arg(4));
        if (!crypto::decryptMasterKey(method, util::narrow(arg(3)), content, hex, err)) fail(err);
        writeBin(arg(5), util::narrow(hex));
        return 0;
    }
    if (cmd == L"enc-text" && argc >= 6) {
        int method = _wtoi(arg(2).c_str());
        std::string msg; std::wstring err;
        std::string input = readBin(arg(5));
        if (!crypto::encryptText(method, util::narrow(arg(3)), util::narrow(arg(4)), util::widen(input), msg, err)) fail(err);
        writeBin(arg(6), msg);
        return 0;
    }
    if (cmd == L"dec-text" && argc >= 5) {
        std::wstring plain, err; int method = 0; std::string kid;
        std::string msg = readBin(arg(3));
        if (!crypto::decryptText(util::narrow(arg(2)), msg, plain, method, kid, err)) fail(err);
        writeBin(arg(4), util::narrow(plain) + "\n" + std::to_string(method) + "\n" + kid);
        return 0;
    }
    if (cmd == L"enc-file" && argc >= 6) {
        std::string msg; std::wstring err;
        std::string bin = readBin(arg(4));
        if (!crypto::encryptFile(util::narrow(arg(2)), util::narrow(arg(3)), bin, msg, err)) fail(err);
        writeBin(arg(5), msg);
        return 0;
    }
    if (cmd == L"dec-file" && argc >= 5) {
        std::string bin, err2; std::wstring err; int method = 0; std::string kid;
        std::string msg = readBin(arg(3));
        if (!crypto::decryptFile(util::narrow(arg(2)), msg, bin, method, kid, err)) fail(err);
        writeBin(arg(4), bin);
        return 0;
    }
    return 1;
}
