#pragma once

#include "json.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace codex {

std::array<uint8_t, 32> sha256(std::string_view data);
std::string sha256_hex(std::string_view data);

std::string base64url_encode(const uint8_t* data, size_t len);
std::string base64url_encode(std::string_view data);
std::optional<std::string> base64url_decode(std::string_view input);

std::vector<uint8_t> random_bytes(size_t count);
std::string random_base64url(size_t num_bytes);
std::string random_hex(size_t num_bytes);

std::string url_encode(std::string_view value);
std::string url_decode(std::string_view value);

struct JwtClaims {
    std::string email;
    std::string name;
    std::string subject;
    std::string account_id;
    std::string plan_type;
    std::string user_id;
    int64_t exp = 0;
    int64_t iat = 0;
};

std::optional<Json> decode_jwt_payload(std::string_view jwt);
JwtClaims extract_codex_jwt_claims(std::string_view id_token, std::string_view access_token);

std::string now_iso8601_utc();
int64_t now_unix_seconds();
int64_t parse_iso8601_utc(std::string_view iso);

} // namespace codex
