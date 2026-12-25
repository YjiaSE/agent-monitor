#pragma once

#include "account_store.hpp"
#include "json.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace codex {

struct RateWindow {
    bool present = false;
    double used_percent = 0.0;
    int64_t limit_window_seconds = 0;
    int64_t reset_after_seconds = 0;
    int64_t reset_at = 0; // Unix epoch seconds

    double remaining_percent() const {
        double rem = 100.0 - used_percent;
        if (rem < 0.0) return 0.0;
        if (rem > 100.0) return 100.0;
        return rem;
    }
};

struct AdditionalLimit {
    std::string id;
    std::string title;
    bool allowed = true;
    bool limit_reached = false;
    RateWindow primary_window;
    RateWindow secondary_window;
};

struct CreditStatus {
    bool present = false;
    bool has_credits = false;
    bool unlimited = false;
    bool overage_limit_reached = false;
    std::string balance;
};

struct UsageSnapshot {
    bool valid = false;
    std::string user_id;
    std::string account_id;
    std::string email;
    std::string plan_type;

    bool has_rate_limit = false;
    bool allowed = true;
    bool limit_reached = false;
    RateWindow primary_window;
    RateWindow secondary_window;

    bool has_code_review = false;
    RateWindow code_review_primary;
    RateWindow code_review_secondary;

    std::vector<AdditionalLimit> additional_limits;
    CreditStatus credits;

    int64_t fetched_at = 0;
    long http_status = 0;
    std::string error;
};

struct TokenResponse {
    bool ok = false;
    long http_status = 0;
    std::string access_token;
    std::string refresh_token;
    std::string id_token;
    int64_t expires_in = 0;
    std::string error;
};

class CodexApi {
public:
    static void global_init();
    static void global_cleanup();

    static UsageSnapshot parse_usage_json(const Json& j, int64_t fetched_at);

    static UsageSnapshot fetch_usage(const AuthCredentials& creds);

    static TokenResponse refresh_token(const AuthCredentials& creds);

    static TokenResponse exchange_authorization_code(
        const std::string& issuer,
        const std::string& client_id,
        const std::string& code,
        const std::string& redirect_uri,
        const std::string& code_verifier);
};

} // namespace codex
