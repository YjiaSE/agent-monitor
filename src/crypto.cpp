#include "crypto.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>
#include <time.h>

namespace codex {

namespace {

inline uint32_t rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32 - n));
}

constexpr uint32_t kSha256K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

void sha256_transform(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
               (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
               (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
               static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + kSha256K[i] + w[i];
        uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

std::array<uint8_t, 32> sha256(std::string_view data) {
    uint32_t state[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };

    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data.data());
    size_t len = data.size();
    size_t offset = 0;

    while (len - offset >= 64) {
        sha256_transform(state, bytes + offset);
        offset += 64;
    }

    uint8_t block[64];
    std::memset(block, 0, sizeof(block));
    size_t rem = len - offset;
    if (rem > 0) {
        std::memcpy(block, bytes + offset, rem);
    }
    block[rem] = 0x80;

    if (rem >= 56) {
        sha256_transform(state, block);
        std::memset(block, 0, sizeof(block));
    }

    uint64_t bit_len = static_cast<uint64_t>(len) * 8ULL;
    for (int i = 0; i < 8; ++i) {
        block[63 - i] = static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFF);
    }
    sha256_transform(state, block);

    std::array<uint8_t, 32> digest{};
    for (int i = 0; i < 8; ++i) {
        digest[i * 4] = static_cast<uint8_t>((state[i] >> 24) & 0xFF);
        digest[i * 4 + 1] = static_cast<uint8_t>((state[i] >> 16) & 0xFF);
        digest[i * 4 + 2] = static_cast<uint8_t>((state[i] >> 8) & 0xFF);
        digest[i * 4 + 3] = static_cast<uint8_t>(state[i] & 0xFF);
    }
    return digest;
}

std::string sha256_hex(std::string_view data) {
    auto d = sha256(data);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (uint8_t b : d) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0x0F]);
    }
    return out;
}

std::string base64url_encode(const uint8_t* data, size_t len) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);

    size_t i = 0;
    while (i + 3 <= len) {
        uint32_t n = (static_cast<uint32_t>(data[i]) << 16) |
                     (static_cast<uint32_t>(data[i + 1]) << 8) |
                     static_cast<uint32_t>(data[i + 2]);
        out.push_back(kTable[(n >> 18) & 0x3F]);
        out.push_back(kTable[(n >> 12) & 0x3F]);
        out.push_back(kTable[(n >> 6) & 0x3F]);
        out.push_back(kTable[n & 0x3F]);
        i += 3;
    }
    if (i < len) {
        uint32_t n = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) n |= static_cast<uint32_t>(data[i + 1]) << 8;
        out.push_back(kTable[(n >> 18) & 0x3F]);
        out.push_back(kTable[(n >> 12) & 0x3F]);
        if (i + 1 < len) out.push_back(kTable[(n >> 6) & 0x3F]);
    }
    return out;
}

std::string base64url_encode(std::string_view data) {
    return base64url_encode(reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

std::optional<std::string> base64url_decode(std::string_view input) {
    auto decode_char = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-' || c == '+') return 62;
        if (c == '_' || c == '/') return 63;
        return -1;
    };

    std::string out;
    out.reserve((input.size() * 3) / 4);
    uint32_t buf = 0;
    int bits = 0;
    for (char c : input) {
        if (c == '=' || c == '\n' || c == '\r' || c == ' ') continue;
        int val = decode_char(c);
        if (val < 0) return std::nullopt;
        buf = (buf << 6) | static_cast<uint32_t>(val);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buf >> bits) & 0xFF));
        }
    }
    return out;
}

std::vector<uint8_t> random_bytes(size_t count) {
    std::vector<uint8_t> buf(count, 0);
    std::ifstream urandom("/dev/urandom", std::ios::binary);
    if (urandom.good()) {
        urandom.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(count));
        if (urandom.gcount() == static_cast<std::streamsize>(count)) {
            return buf;
        }
    }
    std::random_device rd;
    for (size_t i = 0; i < count; ++i) {
        buf[i] = static_cast<uint8_t>(rd() & 0xFF);
    }
    return buf;
}

std::string random_base64url(size_t num_bytes) {
    auto b = random_bytes(num_bytes);
    return base64url_encode(b.data(), b.size());
}

std::string random_hex(size_t num_bytes) {
    auto b = random_bytes(num_bytes);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(num_bytes * 2);
    for (uint8_t v : b) {
        out.push_back(kHex[v >> 4]);
        out.push_back(kHex[v & 0x0F]);
    }
    return out;
}

std::string url_encode(std::string_view value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() * 3);
    for (unsigned char c : value) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

std::string url_decode(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size()) {
            int hi = hex_val(value[i + 1]);
            int lo = hex_val(value[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        } else if (value[i] == '+') {
            out.push_back(' ');
            continue;
        }
        out.push_back(value[i]);
    }
    return out;
}

std::optional<Json> decode_jwt_payload(std::string_view jwt) {
    size_t dot1 = jwt.find('.');
    if (dot1 == std::string_view::npos) return std::nullopt;
    size_t dot2 = jwt.find('.', dot1 + 1);
    if (dot2 == std::string_view::npos) return std::nullopt;
    std::string_view payload_b64 = jwt.substr(dot1 + 1, dot2 - dot1 - 1);
    auto decoded = base64url_decode(payload_b64);
    if (!decoded) return std::nullopt;
    return Json::parse(*decoded);
}

JwtClaims extract_codex_jwt_claims(std::string_view id_token, std::string_view access_token) {
    JwtClaims claims;

    auto extract_from = [&](const Json& obj, bool prefer_exp) {
        if (!obj.is_object()) return;
        if (claims.email.empty()) {
            if (auto v = obj.get_string("email")) claims.email = *v;
        }
        if (claims.name.empty()) {
            if (auto v = obj.get_string("name")) claims.name = *v;
        }
        if (claims.subject.empty()) {
            if (auto v = obj.get_string("sub")) claims.subject = *v;
        }
        if (prefer_exp || claims.exp == 0) {
            if (auto v = obj.get_int("exp")) claims.exp = *v;
        }
        if (claims.iat == 0) {
            if (auto v = obj.get_int("iat")) claims.iat = *v;
        }

        if (const Json* profile = obj.find("https://api.openai.com/profile")) {
            if (claims.email.empty()) {
                if (auto v = profile->get_string("email")) claims.email = *v;
            }
        }
        if (const Json* auth = obj.find("https://api.openai.com/auth")) {
            if (claims.account_id.empty()) {
                if (auto v = auth->get_string("chatgpt_account_id")) claims.account_id = *v;
            }
            if (claims.plan_type.empty()) {
                if (auto v = auth->get_string("chatgpt_plan_type")) claims.plan_type = *v;
            }
            if (claims.user_id.empty()) {
                if (auto v = auth->get_string("chatgpt_user_id")) claims.user_id = *v;
                else if (auto v2 = auth->get_string("user_id")) claims.user_id = *v2;
            }
        }
    };

    if (!id_token.empty()) {
        if (auto j = decode_jwt_payload(id_token)) {
            extract_from(*j, false);
        }
    }
    if (!access_token.empty()) {
        if (auto j = decode_jwt_payload(access_token)) {
            extract_from(*j, true);
        }
    }
    return claims;
}

std::string now_iso8601_utc() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm utc_tm{};
    gmtime_r(&tt, &utc_tm);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  utc_tm.tm_year + 1900, utc_tm.tm_mon + 1, utc_tm.tm_mday,
                  utc_tm.tm_hour, utc_tm.tm_min, utc_tm.tm_sec);
    return buf;
}

int64_t now_unix_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

int64_t parse_iso8601_utc(std::string_view iso) {
    // Supports formats like "2026-12-25T18:30:00Z", "2026-12-25T18:30:00.123456Z",
    // "2026-12-25T18:30:00+08:00", "2026-12-25T18:30:00-05:00"
    if (iso.size() < 19) return 0;
    int year = 0, mon = 0, day = 0, hour = 0, min = 0, sec = 0;
    if (std::sscanf(std::string(iso.substr(0, 19)).c_str(),
                    "%4d-%2d-%2dT%2d:%2d:%2d",
                    &year, &mon, &day, &hour, &min, &sec) != 6) {
        return 0;
    }
    if (year < 1971) return 0; // Treat epoch sentinel 1970-01-01 as unset

    std::tm tm_val{};
    tm_val.tm_year = year - 1900;
    tm_val.tm_mon = mon - 1;
    tm_val.tm_mday = day;
    tm_val.tm_hour = hour;
    tm_val.tm_min = min;
    tm_val.tm_sec = sec;

    std::time_t t = ::timegm(&tm_val);
    if (t <= 0) return 0;

    // Skip optional fractional seconds
    size_t pos = 19;
    if (pos < iso.size() && iso[pos] == '.') {
        ++pos;
        while (pos < iso.size() && iso[pos] >= '0' && iso[pos] <= '9') ++pos;
    }

    int64_t offset_sec = 0;
    if (pos < iso.size() && (iso[pos] == '+' || iso[pos] == '-')) {
        int sign = (iso[pos] == '+') ? 1 : -1;
        int oh = 0, om = 0;
        std::string tail(iso.substr(pos + 1));
        if (std::sscanf(tail.c_str(), "%2d:%2d", &oh, &om) == 2 ||
            std::sscanf(tail.c_str(), "%2d%2d", &oh, &om) == 2) {
            offset_sec = sign * (oh * 3600 + om * 60);
        }
    }
    return static_cast<int64_t>(t) - offset_sec;
}

} // namespace codex
