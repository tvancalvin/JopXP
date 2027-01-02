// JopXP - self-contained crypto for Joplin sync end-to-end encryption.
// Random bytes come from the platform layer through util::randomBytes().
#include "crypto.h"
#include "json.h"
#include "util.h"
#include <cstring>
#include <cstdint>
#include <cmath>
#include <vector>
#include <algorithm>

namespace crypto {

// ------------------------------------------------------------------ helpers

static inline uint32_t rotl32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
static inline uint32_t rotr32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
static inline uint64_t rotr64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }
static inline uint32_t loadbe32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline void storebe32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static inline uint64_t loadbe64(const uint8_t* p) {
    return ((uint64_t)loadbe32(p) << 32) | loadbe32(p + 4);
}
static inline void storebe64(uint8_t* p, uint64_t v) {
    storebe32(p, (uint32_t)(v >> 32)); storebe32(p + 4, (uint32_t)v);
}

static int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string hexDecode(const std::string& hex) {
    std::string out;
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        int a = hexNibble(hex[i]), b = hexNibble(hex[i + 1]);
        if (a < 0 || b < 0) break;
        out += (char)((a << 4) | b);
    }
    return out;
}

static std::string hexLower(const std::string& bytes) { return util::hexEncode(bytes); }
static bool isHexString(const std::string& s) {
    // Hex data must contain complete bytes; an odd nibble would be silently dropped.
    if (s.empty() || (s.size() & 1)) return false;
    for (char c : s) if (hexNibble(c) < 0) return false;
    return true;
}
static bool isMasterKeyId(const std::string& s) {
    if (s.size() != 32) return false;
    for (char c : s) if (hexNibble(c) < 0) return false;
    return true;
}
static std::string padHex(size_t v, int width) {
    std::string s;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%llx", (unsigned long long)v);
    s = buf;
    while ((int)s.size() < width) s = "0" + s;
    return s;
}

std::string randomBytes(size_t n) {
    return util::randomBytes(n);
}

// ------------------------------------------------------------------ SHA-256

static const uint32_t K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

static void sha256Block(uint32_t h[8], const uint8_t* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) w[i] = loadbe32(p + i * 4);
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + K256[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

// Incremental SHA-256 state. PBKDF2/HMAC reuse this to avoid building temporary strings.
struct Sha256Ctx {
    uint32_t h[8];
    uint8_t buf[64];
    size_t bufLen = 0;
    uint64_t total = 0;
};

static void sha256Init(Sha256Ctx& c) {
    static const uint32_t init[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    std::memcpy(c.h, init, sizeof(init));
    c.bufLen = 0;
    c.total = 0;
}

static void sha256Update(Sha256Ctx& c, const void* data, size_t len) {
    if (len == 0) return;
    const uint8_t* p = (const uint8_t*)data;
    c.total += len;
    if (c.bufLen) {
        size_t n = std::min<size_t>(64 - c.bufLen, len);
        std::memcpy(c.buf + c.bufLen, p, n);
        c.bufLen += n;
        p += n;
        len -= n;
        if (c.bufLen == 64) { sha256Block(c.h, c.buf); c.bufLen = 0; }
    }
    while (len >= 64) { sha256Block(c.h, p); p += 64; len -= 64; }
    if (len) { std::memcpy(c.buf, p, len); c.bufLen = len; }
}

static void sha256Final(Sha256Ctx& c, uint8_t out[32]) {
    uint64_t bits = c.total * 8;
    size_t i = c.bufLen;
    c.buf[i++] = 0x80;
    if (i > 56) {
        std::memset(c.buf + i, 0, 64 - i);
        sha256Block(c.h, c.buf);
        i = 0;
    }
    std::memset(c.buf + i, 0, 56 - i);
    storebe64(c.buf + 56, bits);
    sha256Block(c.h, c.buf);
    for (int k = 0; k < 8; ++k) storebe32(out + k * 4, c.h[k]);
}

std::string sha256(const std::string& data) {
    Sha256Ctx c;
    sha256Init(c);
    sha256Update(c, data.data(), data.size());
    uint8_t out[32];
    sha256Final(c, out);
    return std::string((const char*)out, sizeof(out));
}

// ------------------------------------------------------------------ SHA-512

static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,
    0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
    0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
    0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL
};

static void sha512Block(uint64_t h[8], const uint8_t* p) {
    uint64_t w[80];
    for (int i = 0; i < 16; ++i) w[i] = loadbe64(p + i * 8);
    for (int i = 16; i < 80; ++i) {
        uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; ++i) {
        uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = hh + S1 + ch + K512[i] + w[i];
        uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

struct Sha512Ctx {
    uint64_t h[8];
    uint8_t buf[128];
    size_t bufLen = 0;
    uint64_t total = 0;
};

static void sha512Init(Sha512Ctx& c) {
    static const uint64_t init[8] = { 0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                                      0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL };
    std::memcpy(c.h, init, sizeof(init));
    c.bufLen = 0;
    c.total = 0;
}

static void sha512Update(Sha512Ctx& c, const void* data, size_t len) {
    if (len == 0) return;
    const uint8_t* p = (const uint8_t*)data;
    c.total += len;
    if (c.bufLen) {
        size_t n = std::min<size_t>(128 - c.bufLen, len);
        std::memcpy(c.buf + c.bufLen, p, n);
        c.bufLen += n;
        p += n;
        len -= n;
        if (c.bufLen == 128) { sha512Block(c.h, c.buf); c.bufLen = 0; }
    }
    while (len >= 128) { sha512Block(c.h, p); p += 128; len -= 128; }
    if (len) { std::memcpy(c.buf, p, len); c.bufLen = len; }
}

static void sha512Final(Sha512Ctx& c, uint8_t out[64]) {
    uint64_t bits = c.total * 8;
    uint64_t highBits = c.total >> 61;
    size_t i = c.bufLen;
    c.buf[i++] = 0x80;
    if (i > 112) {
        std::memset(c.buf + i, 0, 128 - i);
        sha512Block(c.h, c.buf);
        i = 0;
    }
    std::memset(c.buf + i, 0, 112 - i);
    storebe64(c.buf + 112, highBits);
    storebe64(c.buf + 120, bits);
    sha512Block(c.h, c.buf);
    for (int k = 0; k < 8; ++k) storebe64(out + k * 8, c.h[k]);
}

std::string sha512(const std::string& data) {
    Sha512Ctx c;
    sha512Init(c);
    sha512Update(c, data.data(), data.size());
    uint8_t out[64];
    sha512Final(c, out);
    return std::string((const char*)out, sizeof(out));
}

// ------------------------------------------------------------------ HMAC / PBKDF2

enum HashKind { H_SHA256, H_SHA512 };

// Precomputed HMAC key pads. PBKDF2 reuses one HmacKey for every iteration.
struct HmacKey {
    HashKind kind;
    uint8_t ipad[128];
    uint8_t opad[128];

    HmacKey(HashKind k, const std::string& key) : kind(k) {
        size_t blockSize = kind == H_SHA256 ? 64 : 128;
        uint8_t kb[128] = { 0 };
        if (key.size() > blockSize) {
            if (kind == H_SHA256) {
                Sha256Ctx c; sha256Init(c);
                sha256Update(c, key.data(), key.size());
                sha256Final(c, kb);
            } else {
                Sha512Ctx c; sha512Init(c);
                sha512Update(c, key.data(), key.size());
                sha512Final(c, kb);
            }
        } else if (!key.empty()) {
            std::memcpy(kb, key.data(), key.size());
        }
        std::memset(ipad, 0, sizeof(ipad));
        std::memset(opad, 0, sizeof(opad));
        for (size_t i = 0; i < blockSize; ++i) {
            ipad[i] = (uint8_t)(kb[i] ^ 0x36);
            opad[i] = (uint8_t)(kb[i] ^ 0x5c);
        }
    }

    std::string compute(const std::string& msg) const {
        if (kind == H_SHA256) {
            Sha256Ctx inner;
            sha256Init(inner);
            sha256Update(inner, ipad, 64);
            sha256Update(inner, msg.data(), msg.size());
            uint8_t innerHash[32];
            sha256Final(inner, innerHash);
            Sha256Ctx outer;
            sha256Init(outer);
            sha256Update(outer, opad, 64);
            sha256Update(outer, innerHash, sizeof(innerHash));
            uint8_t out[32];
            sha256Final(outer, out);
            return std::string((const char*)out, sizeof(out));
        }
        Sha512Ctx inner;
        sha512Init(inner);
        sha512Update(inner, ipad, 128);
        sha512Update(inner, msg.data(), msg.size());
        uint8_t innerHash[64];
        sha512Final(inner, innerHash);
        Sha512Ctx outer;
        sha512Init(outer);
        sha512Update(outer, opad, 128);
        sha512Update(outer, innerHash, sizeof(innerHash));
        uint8_t out[64];
        sha512Final(outer, out);
        return std::string((const char*)out, sizeof(out));
    }
};

std::string hmacSha256(const std::string& key, const std::string& msg) {
    HmacKey hk(H_SHA256, key);
    return hk.compute(msg);
}

static std::string pbkdf2(HashKind kind, const std::string& password, const std::string& salt, int iterations, size_t dkLen) {
    if (iterations < 1) iterations = 1;
    size_t outSize = kind == H_SHA256 ? 32 : 64;
    std::string out;
    if (dkLen == 0) return out;
    out.reserve(dkLen);
    HmacKey hk(kind, password);
    std::string s = salt;
    s.reserve(salt.size() + 4);
    uint32_t blockIndex = 1;
    while (out.size() < dkLen) {
        s.resize(salt.size());
        s += (char)(blockIndex >> 24); s += (char)(blockIndex >> 16);
        s += (char)(blockIndex >> 8); s += (char)(blockIndex);
        std::string u = hk.compute(s);
        std::string t = u;
        for (int i = 1; i < iterations; ++i) {
            u = hk.compute(u);
            for (size_t j = 0; j < outSize; ++j) t[j] = (char)((unsigned char)t[j] ^ (unsigned char)u[j]);
        }
        out += t;
        ++blockIndex;
    }
    out.resize(dkLen);
    return out;
}

std::string pbkdf2Sha256(const std::string& password, const std::string& salt, int iterations, size_t dkLen) {
    return pbkdf2(H_SHA256, password, salt, iterations, dkLen);
}
std::string pbkdf2Sha512(const std::string& password, const std::string& salt, int iterations, size_t dkLen) {
    return pbkdf2(H_SHA512, password, salt, iterations, dkLen);
}

// ------------------------------------------------------------------ AES

static uint8_t g_sbox[256];
static uint8_t g_rcon[16];
static bool g_aesInit = false;

static uint8_t gfMul(uint8_t a, uint8_t b) {
    uint8_t p = 0;
    for (int i = 0; i < 8; ++i) {
        if (b & 1) p ^= a;
        bool hi = (a & 0x80) != 0;
        a <<= 1;
        if (hi) a ^= 0x1b;
        b >>= 1;
    }
    return p;
}
static uint8_t gfPow(uint8_t a, unsigned e) {
    uint8_t r = 1;
    while (e) {
        if (e & 1) r = gfMul(r, a);
        a = gfMul(a, a);
        e >>= 1;
    }
    return r;
}
static void aesInit() {
    if (g_aesInit) return;
    for (int i = 0; i < 256; ++i) {
        uint8_t inv = i ? gfPow((uint8_t)i, 254) : 0;
        auto rot = [](uint8_t x, int n) { return (uint8_t)((x << n) | (x >> (8 - n))); };
        uint8_t s = inv ^ rot(inv, 1) ^ rot(inv, 2) ^ rot(inv, 3) ^ rot(inv, 4) ^ 0x63;
        g_sbox[i] = s;
    }
    uint8_t x = 1;
    for (int i = 0; i < 16; ++i) {
        g_rcon[i] = x;
        x = gfMul(x, 2);
    }
    g_aesInit = true;
}

struct AesKey {
    uint8_t rk[240];
    int nr = 0;
    int roundKeys = 0;

    void setKey(const uint8_t* key, int keyBits) {
        aesInit();
        int nk = keyBits / 32;
        nr = nk + 6;
        roundKeys = 4 * (nr + 1);
        std::memcpy(rk, key, nk * 4);
        for (int i = nk; i < roundKeys; ++i) {
            uint8_t temp[4];
            std::memcpy(temp, rk + (i - 1) * 4, 4);
            if (i % nk == 0) {
                uint8_t t = temp[0];
                temp[0] = g_sbox[temp[1]] ^ g_rcon[i / nk - 1];
                temp[1] = g_sbox[temp[2]];
                temp[2] = g_sbox[temp[3]];
                temp[3] = g_sbox[t];
            } else if (nk > 6 && i % nk == 4) {
                for (int j = 0; j < 4; ++j) temp[j] = g_sbox[temp[j]];
            }
            for (int j = 0; j < 4; ++j) rk[i * 4 + j] = rk[(i - nk) * 4 + j] ^ temp[j];
        }
    }

    void encryptBlock(const uint8_t in[16], uint8_t out[16]) const {
        uint8_t s[16];
        for (int i = 0; i < 16; ++i) s[i] = in[i] ^ rk[i];
        for (int round = 1; round <= nr; ++round) {
            for (int i = 0; i < 16; ++i) s[i] = g_sbox[s[i]];
            // ShiftRows (column-major state: index col*4 + row)
            uint8_t t[16];
            std::memcpy(t, s, 16);
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    s[c * 4 + r] = t[((c + r) % 4) * 4 + r];
            if (round != nr) {
                for (int c = 0; c < 4; ++c) {
                    uint8_t a0 = s[c * 4], a1 = s[c * 4 + 1], a2 = s[c * 4 + 2], a3 = s[c * 4 + 3];
                    s[c * 4]     = gfMul(a0, 2) ^ gfMul(a1, 3) ^ a2 ^ a3;
                    s[c * 4 + 1] = a0 ^ gfMul(a1, 2) ^ gfMul(a2, 3) ^ a3;
                    s[c * 4 + 2] = a0 ^ a1 ^ gfMul(a2, 2) ^ gfMul(a3, 3);
                    s[c * 4 + 3] = gfMul(a0, 3) ^ a1 ^ a2 ^ gfMul(a3, 2);
                }
            }
            const uint8_t* rkp = rk + round * 16;
            for (int i = 0; i < 16; ++i) s[i] ^= rkp[i];
        }
        std::memcpy(out, s, 16);
    }
};

// ------------------------------------------------------------------ AES-GCM

static void ghashMul(uint8_t x[16], const uint8_t y[16]) {
    uint64_t vh = loadbe64(y), vl = loadbe64(y + 8);
    uint64_t zh = 0, zl = 0;
    for (int i = 0; i < 128; ++i) {
        if (x[i / 8] & (0x80 >> (i % 8))) { zh ^= vh; zl ^= vl; }
        bool lsb = (vl & 1) != 0;
        vl = (vl >> 1) | (vh << 63);
        vh >>= 1;
        if (lsb) vh ^= 0xE100000000000000ULL;
    }
    storebe64(x, zh);
    storebe64(x + 8, zl);
}

static void ghashData(uint8_t y[16], const std::string& data, const uint8_t H[16]) {
    size_t i = 0;
    while (i < data.size()) {
        size_t n = std::min<size_t>(16, data.size() - i);
        for (size_t j = 0; j < n; ++j) y[j] ^= (uint8_t)data[i + j];
        ghashMul(y, H);
        i += 16;
    }
}

static std::string gcmCrypt(const std::string& key32, const std::string& iv, const std::string& data,
                            const std::string& aad, const std::string& tag16, bool decrypt,
                            std::string* tagOut, bool& ok) {
    ok = false;
    if (key32.size() != 32 || iv.size() != 12) return std::string();
    if (decrypt && tag16.size() != 16) return std::string();
    // GCM uses a 32-bit block counter starting at 2; reject data that would wrap it.
    size_t blocks = data.size() / 16 + (data.size() % 16 ? 1 : 0);
    if ((uint64_t)blocks > 0xFFFFFFFEULL) return std::string();
    AesKey aes;
    aes.setKey((const uint8_t*)key32.data(), 256);
    uint8_t H[16];
    uint8_t zero[16] = { 0 };
    aes.encryptBlock(zero, H);

    uint8_t J0[16];
    std::memcpy(J0, iv.data(), 12);
    J0[12] = 0; J0[13] = 0; J0[14] = 0; J0[15] = 1;

    uint8_t E0[16];
    aes.encryptBlock(J0, E0);

    std::string out(data.size(), '\0');
    uint32_t ctr = 2;
    for (size_t off = 0; off < data.size(); off += 16) {
        uint8_t cb[16];
        std::memcpy(cb, J0, 12);
        storebe32(cb + 12, ctr++);
        uint8_t ks[16];
        aes.encryptBlock(cb, ks);
        size_t n = std::min<size_t>(16, data.size() - off);
        for (size_t j = 0; j < n; ++j) out[off + j] = (char)((unsigned char)data[off + j] ^ ks[j]);
    }

    // GHASH(aad, data, lengths)
    uint8_t y[16] = { 0 };
    ghashData(y, aad, H);
    ghashData(y, decrypt ? data : out, H);
    uint8_t lens[16];
    storebe64(lens, (uint64_t)aad.size() * 8);
    storebe64(lens + 8, (uint64_t)data.size() * 8);
    for (int i = 0; i < 16; ++i) y[i] ^= lens[i];
    ghashMul(y, H);
    uint8_t fullTag[16];
    for (int i = 0; i < 16; ++i) fullTag[i] = y[i] ^ E0[i];

    if (!decrypt) {
        if (tagOut) tagOut->assign((const char*)fullTag, 16);
        ok = true;
        return out;
    }
    unsigned char diff = 0;
    for (int i = 0; i < 16; ++i) diff |= (unsigned char)(fullTag[i] ^ (unsigned char)tag16[i]);
    if (diff != 0) return std::string();
    ok = true;
    return out;
}

std::string aesGcmEncrypt(const std::string& key32, const std::string& iv12, const std::string& plain,
                          const std::string& aad, std::string& tag16) {
    bool ok = false;
    std::string tag;
    std::string out = gcmCrypt(key32, iv12, plain, aad, std::string(), false, &tag, ok);
    if (!ok) {
        tag16.clear();
        return std::string();
    }
    tag16.swap(tag);
    return out;
}

bool aesGcmDecrypt(const std::string& key32, const std::string& iv12, const std::string& ct,
                   const std::string& tag16, const std::string& aad, std::string& plain) {
    bool ok = false;
    plain = gcmCrypt(key32, iv12, ct, aad, tag16, true, nullptr, ok);
    if (!ok) plain.clear();
    return ok;
}

// ------------------------------------------------------------------ AES-CCM (SJCL compatible)

static std::string ccmCtrCrypt(const AesKey& aes, const uint8_t* nonce, int nonceLen, int L,
                               const std::string& data, uint8_t S0[16]) {
    uint8_t ctr[16];
    ctr[0] = (uint8_t)(L - 1);
    std::memcpy(ctr + 1, nonce, nonceLen);
    std::memset(ctr + 1 + nonceLen, 0, 16 - 1 - nonceLen);
    aes.encryptBlock(ctr, S0);
    std::string out(data.size(), '\0');
    uint64_t counter = 1;
    for (size_t off = 0; off < data.size(); off += 16) {
        std::memset(ctr + 1 + nonceLen, 0, 16 - 1 - nonceLen);
        uint64_t c = counter;
        for (int i = 0; i < L; ++i) { ctr[15 - i] = (uint8_t)(c & 0xFF); c >>= 8; }
        uint8_t ks[16];
        aes.encryptBlock(ctr, ks);
        size_t n = std::min<size_t>(16, data.size() - off);
        for (size_t j = 0; j < n; ++j) out[off + j] = (char)((unsigned char)data[off + j] ^ ks[j]);
        ++counter;
    }
    return out;
}

static bool ccmComputeTag(const AesKey& aes, const std::string& nonce, int L, int tagBytes,
                          const std::string& aad, const std::string& plain, uint8_t tag[16]) {
    if (!aad.empty()) return false; // Joplin never uses associated data with SJCL CCM
    int nonceLen = 15 - L;
    uint8_t x[16] = { 0 };
    uint8_t b[16];
    std::memset(b, 0, 16);
    b[0] = (uint8_t)(((tagBytes - 2) / 2) * 8 + (L - 1));
    std::memcpy(b + 1, nonce.data(), nonceLen);
    uint64_t ol = plain.size();
    for (int i = 0; i < L; ++i) { b[15 - i] = (uint8_t)(ol & 0xFF); ol >>= 8; }
    for (int i = 0; i < 16; ++i) x[i] ^= b[i];
    aes.encryptBlock(x, x);
    for (size_t off = 0; off < plain.size(); off += 16) {
        std::memset(b, 0, 16);
        size_t n = std::min<size_t>(16, plain.size() - off);
        std::memcpy(b, plain.data() + off, n);
        for (int i = 0; i < 16; ++i) x[i] ^= b[i];
        aes.encryptBlock(x, x);
    }
    std::memcpy(tag, x, tagBytes);
    return true;
}

static bool validCcmTagBytes(int tagBytes) {
    return tagBytes >= 4 && tagBytes <= 16 && (tagBytes & 1) == 0;
}

bool aesCcmEncrypt(const std::string& key, const std::string& iv, const std::string& plain,
                   const std::string& aad, int tagBytes, std::string& ctWithTag) {
    if (!aad.empty()) return false;
    if (!validCcmTagBytes(tagBytes)) return false;
    if (key.size() != 16 && key.size() != 24 && key.size() != 32) return false;
    if (iv.size() < 7) return false;
    // Determine L like SJCL: minimal L for message length, but at least 15 - ivLen.
    int L = 2;
    while (L < 4 && ((uint64_t)plain.size() >> (8 * L)) > 0) ++L;
    int minL = 15 - (int)iv.size();
    if (minL > L) L = minL;
    if (L < 2 || L > 15 - 7) return false;
    if ((uint64_t)plain.size() >= (1ULL << (8 * L))) return false;
    AesKey aes;
    aes.setKey((const uint8_t*)key.data(), (int)key.size() * 8);
    std::string nonce((const char*)iv.data(), 15 - L);
    uint8_t tag[16];
    if (!ccmComputeTag(aes, nonce, L, tagBytes, aad, plain, tag)) return false;
    uint8_t s0[16];
    std::string ct = ccmCtrCrypt(aes, (const uint8_t*)nonce.data(), 15 - L, L, plain, s0);
    ct.reserve(plain.size() + tagBytes);
    for (int i = 0; i < tagBytes; ++i) ct += (char)(tag[i] ^ s0[i]);
    ctWithTag.swap(ct);
    return true;
}

bool aesCcmDecrypt(const std::string& key, const std::string& iv, const std::string& ctWithTag,
                   const std::string& aad, int tagBytes, std::string& plain) {
    if (!aad.empty()) return false;
    if (!validCcmTagBytes(tagBytes)) return false;
    if (iv.size() < 7) return false;
    if (ctWithTag.size() < (size_t)tagBytes) return false;
    size_t ctLen = ctWithTag.size() - (size_t)tagBytes;
    int L = 2;
    while (L < 4 && ((uint64_t)ctLen >> (8 * L)) > 0) ++L;
    int minL = 15 - (int)iv.size();
    if (minL > L) L = minL;
    if (L < 2 || L > 15 - 7) return false;
    if ((uint64_t)ctLen >= (1ULL << (8 * L))) return false;
    if (key.size() != 16 && key.size() != 24 && key.size() != 32) return false;
    if (iv.size() < 7) return false;
    AesKey aes;
    aes.setKey((const uint8_t*)key.data(), (int)key.size() * 8);
    std::string nonce((const char*)iv.data(), 15 - L);
    uint8_t s0[16];
    std::string ct = ctWithTag.substr(0, ctLen);
    plain = ccmCtrCrypt(aes, (const uint8_t*)nonce.data(), 15 - L, L, ct, s0);
    uint8_t tag[16];
    if (!ccmComputeTag(aes, nonce, L, tagBytes, aad, plain, tag)) { plain.clear(); return false; }
    unsigned char diff = 0;
    for (int i = 0; i < tagBytes; ++i) {
        diff |= (unsigned char)(tag[i] ^ (unsigned char)ctWithTag[ctLen + (size_t)i] ^ s0[i]);
    }
    if (diff != 0) { plain.clear(); return false; }
    return true;
}

// ------------------------------------------------------------------ encoding helpers

static std::string toUtf16Le(const std::wstring& w) {
    if (sizeof(wchar_t) == 2) {
        std::string out(w.size() * 2, '\0');
        for (size_t i = 0; i < w.size(); ++i) {
            uint16_t v = (uint16_t)w[i];
            out[i * 2] = (char)(v & 0xFF);
            out[i * 2 + 1] = (char)(v >> 8);
        }
        return out;
    }
    std::string out;
    out.reserve(w.size() * 2);
    auto put = [&](uint16_t v) {
        out += (char)(v & 0xFF);
        out += (char)(v >> 8);
    };
    for (size_t i = 0; i < w.size(); ++i) {
        uint32_t cp = (uint32_t)w[i];
        if (cp <= 0xFFFF) {
            put((uint16_t)cp);
        } else if (cp <= 0x10FFFF) {
            cp -= 0x10000;
            put((uint16_t)(0xD800 + (cp >> 10)));
            put((uint16_t)(0xDC00 + (cp & 0x3FF)));
        } else {
            put(0xFFFD);
        }
    }
    return out;
}
static std::wstring fromUtf16Le(const std::string& b) {
    if (sizeof(wchar_t) == 2) {
        std::wstring out(b.size() / 2, L'\0');
        for (size_t i = 0; i + 1 < b.size(); i += 2) {
            uint16_t v = (uint16_t)((unsigned char)b[i] | ((unsigned char)b[i + 1] << 8));
            out[i / 2] = (wchar_t)v;
        }
        return out;
    }
    std::wstring out;
    out.reserve(b.size() / 2);
    for (size_t i = 0; i + 1 < b.size(); i += 2) {
        uint16_t v = (uint16_t)((unsigned char)b[i] | ((unsigned char)b[i + 1] << 8));
        if (v >= 0xD800 && v <= 0xDBFF && i + 3 < b.size()) {
            uint16_t lo = (uint16_t)((unsigned char)b[i + 2] | ((unsigned char)b[i + 3] << 8));
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                uint32_t cp = 0x10000 + (((uint32_t)(v - 0xD800)) << 10) + (lo - 0xDC00);
                out += (wchar_t)cp;
                i += 2;
                continue;
            }
        }
        out += (wchar_t)v;
    }
    return out;
}
static std::wstring utf8ToWide(const std::string& s) { return util::widen(s); }
static std::string wideToUtf8(const std::wstring& s) { return util::narrow(s); }

static std::string b64(const std::string& b) { return util::base64Encode(b); }
static std::string unb64(const std::string& t) { return util::base64Decode(t); }

static std::wstring jsUnescape(const std::wstring& in) {
    std::wstring out;
    auto hv = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'a' && c <= L'f') return c - L'a' + 10;
        if (c >= L'A' && c <= L'F') return c - L'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == L'%') {
            if (i + 5 < in.size() && in[i + 1] == L'u') {
                int a = hv(in[i + 2]), b = hv(in[i + 3]), c = hv(in[i + 4]), d = hv(in[i + 5]);
                if (a >= 0 && b >= 0 && c >= 0 && d >= 0) {
                    out += (wchar_t)((a << 12) | (b << 8) | (c << 4) | d);
                    i += 5;
                    continue;
                }
            } else if (i + 2 < in.size()) {
                int a = hv(in[i + 1]), b = hv(in[i + 2]);
                if (a >= 0 && b >= 0) {
                    out += (wchar_t)((a << 4) | b);
                    i += 2;
                    continue;
                }
            }
        }
        out += in[i];
    }
    return out;
}

// Native Joplin JSON block: {"salt":"...","iv":"...","ct":"..."} where ct = ciphertext || tag.
static bool nativeDecryptRaw(int method, const std::string& keyStr, const std::string& content, std::string& plainBytes, std::wstring& err) {
    JsonValue j = JsonValue::parse(content);
    if (!j.isObject()) { err = L"invalid encrypted data block"; return false; }
    std::string salt = unb64(j.getString("salt"));
    std::string iv = unb64(j.getString("iv"));
    std::string ctTag = unb64(j.getString("ct"));
    if (salt.empty() || iv.size() != 12 || ctTag.size() < 16) { err = L"invalid encrypted data block"; return false; }
    int iterations = (method == 8 || method == 11) ? 220000 : 3;
    std::string aad;
    if (method == 11) aad.assign(1, (char)11);
    std::string key = pbkdf2Sha512(keyStr, salt, iterations, 32);
    std::string ct = ctTag.substr(0, ctTag.size() - 16);
    std::string tag = ctTag.substr(ctTag.size() - 16);
    if (!aesGcmDecrypt(key, iv, ct, tag, aad, plainBytes)) { err = L"wrong password or damaged encrypted data"; return false; }
    return true;
}

static bool nativeEncryptRaw(int method, const std::string& keyStr, const std::string& plainBytes, int iterations,
                             const std::string& aad, std::string& outJson, std::wstring& err) {
    (void)method;
    std::string salt = randomBytes(32);
    std::string iv = randomBytes(12);
    if (salt.size() != 32 || iv.size() != 12) { err = L"cannot generate random bytes"; return false; }
    std::string key = pbkdf2Sha512(keyStr, salt, iterations, 32);
    std::string tag;
    std::string ct = aesGcmEncrypt(key, iv, plainBytes, aad, tag);
    JsonValue j = JsonValue::object();
    j.set("salt", JsonValue::string(b64(salt)));
    j.set("iv", JsonValue::string(b64(iv)));
    j.set("ct", JsonValue::string(b64(ct + tag)));
    outJson = j.dump();
    if (outJson.empty()) { err = L"encryption failed"; return false; }
    return true;
}

static bool sjclDecrypt(int method, const std::string& keyStr, const std::string& content, std::string& plainBytes, std::wstring& err) {
    JsonValue j = JsonValue::parse(content);
    if (!j.isObject()) { err = L"invalid SJCL encrypted data"; return false; }
    std::string mode = j.getString("mode", "ccm");
    std::string cipher = j.getString("cipher", "aes");
    if (cipher != "aes") { err = L"unsupported SJCL cipher"; return false; }
    if (mode != "ccm") { err = util::widen("the legacy encryption method (" + mode + ") is not supported"); return false; }
    std::string salt = unb64(j.getString("salt"));
    std::string iv = unb64(j.getString("iv"));
    std::string ct = unb64(j.getString("ct"));
    std::string adata = j.getString("adata", "");
    if (!adata.empty()) { err = L"unsupported associated data in SJCL data"; return false; }
    double ksNum = j.getNumber("ks", 128);
    double iterNum = j.getNumber("iter", 10000);
    double tsNum = j.getNumber("ts", 64);
    if (ksNum != 128 && ksNum != 192 && ksNum != 256) { err = L"invalid SJCL key size"; return false; }
    if (tsNum != 64 && tsNum != 96 && tsNum != 128) { err = L"invalid SJCL tag size"; return false; }
    // Cap the attacker-controlled work factor so a bad sync item cannot stall the app.
    if (!(iterNum >= 1 && iterNum <= 1000000) || iterNum != std::floor(iterNum)) {
        err = L"invalid SJCL iteration count";
        return false;
    }
    int ks = (int)ksNum;
    int ts = (int)tsNum;
    int iter = (int)iterNum;
    std::string key = pbkdf2Sha256(keyStr, salt, iter, ks / 8);
    if (!aesCcmDecrypt(key, iv, ct, std::string(), ts / 8, plainBytes)) {
        err = L"wrong password or damaged encrypted data";
        return false;
    }
    (void)method;
    return true;
}

static bool decryptBlockToWide(int method, const std::string& keyStr, const std::string& content, std::wstring& out, std::wstring& err) {
    switch (method) {
        case 10: {
            std::string bytes;
            if (!nativeDecryptRaw(10, keyStr, content, bytes, err)) return false;
            out = fromUtf16Le(bytes);
            return true;
        }
        case 11: {
            std::string bytes;
            if (!nativeDecryptRaw(11, keyStr, content, bytes, err)) return false;
            out = fromUtf16Le(bytes);
            return true;
        }
        case 9: {
            std::string bytes;
            if (!nativeDecryptRaw(9, keyStr, content, bytes, err)) return false;
            out = util::widen(b64(bytes));
            return true;
        }
        case 8: {
            std::string bytes;
            if (!nativeDecryptRaw(8, keyStr, content, bytes, err)) return false;
            out = util::widen(hexLower(bytes));
            return true;
        }
        case 5:
        case 7:
        case 3:
        case 4: {
            std::string bytes;
            if (!sjclDecrypt(method, keyStr, content, bytes, err)) return false;
            std::wstring s = utf8ToWide(bytes);
            if (method == 5 || method == 7) s = jsUnescape(s);
            out = s;
            return true;
        }
        case 1:
        case 2:
            err = L"this legacy Joplin encryption method (OCB2) is not supported";
            return false;
        default:
            err = util::format(L"unsupported encryption method %d", method);
            return false;
    }
}

// ------------------------------------------------------------------ JED01 message API

static std::string makeHeader(int method, const std::string& masterKeyId) {
    std::string md = padHex((size_t)method, 2) + masterKeyId;
    return "JED01" + padHex(md.size(), 6) + md;
}

static size_t chunkSizeFor(int method) {
    switch (method) {
        case 9: return 131072;
        case 10: return 65536;
        default: return 5000;
    }
}

bool parseHeader(const std::string& message, int& method, std::string& masterKeyId, size_t& payloadOffset) {
    method = 0;
    masterKeyId.clear();
    payloadOffset = 0;
    if (message.size() < 11 + 34) return false;
    if (message.compare(0, 3, "JED") != 0) return false;
    if (hexNibble(message[3]) < 0 || hexNibble(message[4]) < 0) return false;
    size_t mdLen = 0;
    for (int i = 5; i < 11; ++i) {
        int d = hexNibble(message[i]);
        if (d < 0) return false;
        mdLen = (mdLen << 4) | (size_t)d;
    }
    if (mdLen < 34 || mdLen > 1024) return false;
    if (message.size() < 11 + mdLen) return false;
    if (hexNibble(message[11]) < 0 || hexNibble(message[12]) < 0) return false;
    method = hexNibble(message[11]) * 16 + hexNibble(message[12]);
    masterKeyId = message.substr(13, 32);
    for (char c : masterKeyId) if (hexNibble(c) < 0) return false;
    payloadOffset = 11 + mdLen;
    return true;
}

bool isEncryptedMessage(const std::string& text) {
    int method = 0; std::string kid; size_t off = 0;
    return parseHeader(text, method, kid, off);
}

bool encryptMasterKey(const std::string& password, const std::string& masterKeyHex, std::string& contentJson, std::wstring& err) {
    if (password.empty()) { err = L"encryption password is empty"; return false; }
    if (!isHexString(masterKeyHex)) { err = L"master key is not valid hexadecimal data"; return false; }
    std::string bytes = hexDecode(masterKeyHex);
    return nativeEncryptRaw(8, password, bytes, 220000, std::string(), contentJson, err);
}

bool decryptMasterKey(int method, const std::string& password, const std::string& content, std::wstring& masterKeyHex, std::wstring& err) {
    if (password.empty()) { err = L"encryption password is empty"; return false; }
    std::string plain;
    switch (method) {
        case 8: {
            if (!nativeDecryptRaw(8, password, content, plain, err)) return false;
            masterKeyHex = util::widen(hexLower(plain));
            break;
        }
        case 11: {
            if (!nativeDecryptRaw(11, password, content, plain, err)) return false;
            masterKeyHex = fromUtf16Le(plain);
            break;
        }
        case 3:
        case 4:
        case 5:
        case 7: {
            if (!sjclDecrypt(method, password, content, plain, err)) return false;
            std::wstring s = utf8ToWide(plain);
            if (method == 5 || method == 7) s = jsUnescape(s);
            masterKeyHex = s;
            break;
        }
        default:
            err = util::format(L"unsupported master key encryption method %d", method);
            return false;
    }
    if (masterKeyHex.empty()) { err = L"master key is empty"; return false; }
    if ((masterKeyHex.size() & 1) != 0) { err = L"master key is not valid hexadecimal data"; return false; }
    for (wchar_t c : masterKeyHex) {
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'))) {
            err = L"master key is not valid hexadecimal data";
            return false;
        }
    }
    return true;
}

bool encryptText(int method, const std::string& keyStr, const std::string& masterKeyId, const std::wstring& plainText,
                 std::string& outMessage, std::wstring& err) {
    outMessage.clear();
    if (!isMasterKeyId(masterKeyId)) { err = L"invalid master key id"; return false; }
    if (method != 10) { err = util::format(L"encryption method %d is not supported for new data", method); return false; }
    outMessage = makeHeader(method, masterKeyId);
    size_t chunk = chunkSizeFor(method);
    for (size_t i = 0; i < plainText.size(); i += chunk) {
        std::wstring part = plainText.substr(i, chunk);
        std::string block;
        if (!nativeEncryptRaw(method, keyStr, toUtf16Le(part), 3, std::string(), block, err)) return false;
        if (block.size() > 0xFFFFFF) { err = L"encrypted block is too large"; return false; }
        outMessage += padHex(block.size(), 6) + block;
    }
    return true;
}

bool decryptText(const std::string& keyStr, const std::string& message, std::wstring& outPlainText,
                 int& methodOut, std::string& keyIdOut, std::wstring& err) {
    outPlainText.clear();
    size_t payload = 0;
    if (!parseHeader(message, methodOut, keyIdOut, payload)) { err = L"data is not encrypted (missing JED header)"; return false; }
    size_t p = payload;
    while (p < message.size()) {
        if (p + 6 > message.size()) { err = L"invalid encrypted block header"; return false; }
        size_t len = 0;
        for (int i = 0; i < 6; ++i) {
            int d = hexNibble(message[p + i]);
            if (d < 0) { err = L"invalid encrypted block size"; return false; }
            len = (len << 4) | (size_t)d;
        }
        p += 6;
        if (len == 0) continue;
        if (p + len > message.size()) { err = L"encrypted block is truncated"; return false; }
        std::string block = message.substr(p, len);
        p += len;
        std::wstring chunk;
        if (!decryptBlockToWide(methodOut, keyStr, block, chunk, err)) return false;
        // A UTF-16 block can end between the two surrogate units of one character.
        if (sizeof(wchar_t) == 4 && (methodOut == 10 || methodOut == 11) && !outPlainText.empty() && !chunk.empty()) {
            wchar_t hi = outPlainText.back();
            wchar_t lo = chunk.front();
            if (hi >= 0xD800 && hi <= 0xDBFF && lo >= 0xDC00 && lo <= 0xDFFF) {
                uint32_t cp = 0x10000 + (((uint32_t)(hi - 0xD800)) << 10) + (lo - 0xDC00);
                outPlainText.back() = (wchar_t)cp;
                outPlainText.append(chunk, 1, std::wstring::npos);
                continue;
            }
        }
        outPlainText += chunk;
    }
    return true;
}

bool encryptFile(const std::string& keyStr, const std::string& masterKeyId, const std::string& binary,
                 std::string& outMessage, std::wstring& err) {
    outMessage.clear();
    if (!isMasterKeyId(masterKeyId)) { err = L"invalid master key id"; return false; }
    outMessage = makeHeader(9, masterKeyId);
    // FileV1 chunks are base64-aligned. 131072 base64 chars represent 98304 raw bytes,
    // so encrypt the raw bytes directly and avoid converting the whole file to base64 text.
    size_t chunkBytes = (chunkSizeFor(9) / 4) * 3;
    if (chunkBytes == 0) chunkBytes = 1;
    for (size_t i = 0; i < binary.size(); i += chunkBytes) {
        std::string binaryPart = binary.substr(i, std::min(chunkBytes, binary.size() - i));
        std::string block;
        if (!nativeEncryptRaw(9, keyStr, binaryPart, 3, std::string(), block, err)) return false;
        if (block.size() > 0xFFFFFF) { err = L"encrypted block is too large"; return false; }
        outMessage += padHex(block.size(), 6) + block;
    }
    return true;
}

bool decryptFile(const std::string& keyStr, const std::string& message, std::string& outBinary,
                 int& methodOut, std::string& keyIdOut, std::wstring& err) {
    std::wstring text;
    if (!decryptText(keyStr, message, text, methodOut, keyIdOut, err)) return false;
    outBinary = unb64(wideToUtf8(text));
    return true;
}

} // namespace crypto
