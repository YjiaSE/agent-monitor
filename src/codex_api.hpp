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
    std::string label;           // Optional display override (e.g. "Pro 模型配额", "5h 限额")
    double used_percent = 0.0;
    int64_t limit_window_seconds = 0;
    int64_t reset_after_seconds = 0;
    int64_t reset_at = 0;        // Unix epoch seconds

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
    Provider provider = Provider::Codex;
    std::string user_id;
    std::string account_id;
    std::string project_id;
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
    std::string scope;
    std::string error;
};

class CodexApi {
public:
    static void global_init();
    static void global_cleanup();
    static void set_abort_flag(bool abort);

    // Parsers (public for unit testing)
    static UsageSnapshot parse_usage_json(const Json& j, int64_t fetched_at);
    static UsageSnapshot parse_gemini_quota_json(const Json& j, int64_t fetched_at);
    static UsageSnapshot parse_antigravity_quota_json(
        const Json* summary_json, const Json* models_json, int64_t fetched_at);
    static UsageSnapshot parse_codexbar_usage_json(
        const Json& j, Provider provider, int64_t fetched_at);

    // Unified provider dispatch
    static UsageSnapshot fetch_usage(const AuthCredentials& creds);
    static UsageSnapshot fetch_codex_usage(const AuthCredentials& creds);
    static UsageSnapshot fetch_gemini_usage(const AuthCredentials& creds);
    static UsageSnapshot fetch_antigravity_usage(const AuthCredentials& creds);
    static UsageSnapshot fetch_via_local_cli(Provider provider);

    static TokenResponse refresh_token(const AuthCredentials& creds);

    static TokenResponse exchange_authorization_code(
        const std::string& token_url,
        const std::string& client_id,
        const std::string& client_secret,
        const std::string& code,
        const std::string& redirect_uri,
        const std::string& code_verifier);
};

} // namespace codex
