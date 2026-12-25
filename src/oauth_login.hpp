#pragma once

#include "json.hpp"

#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace codex {

enum class OAuthState {
    Idle,
    WaitingForBrowser,
    ExchangingToken,
    Succeeded,
    Failed,
    Cancelled
};

struct OAuthSnapshot {
    OAuthState state = OAuthState::Idle;
    std::string authorize_url;
    std::string status_message;
    std::string error_message;
    std::string alias;
    std::optional<Json> auth_json;
    bool local_server_ready = false;
};

class OAuthLoginSession {
public:
    OAuthLoginSession() = default;
    ~OAuthLoginSession();

    OAuthLoginSession(const OAuthLoginSession&) = delete;
    OAuthLoginSession& operator=(const OAuthLoginSession&) = delete;

    // Start PKCE flow + localhost:1455 loopback server + launch browser
    bool start(const std::string& alias, bool open_browser = true);

    // Manually submit the redirected callback URL (useful over SSH or if port 1455 is busy)
    bool submit_callback_url(const std::string& callback_url);

    void cancel();
    OAuthSnapshot snapshot() const;

    static void open_url_in_browser(const std::string& url);

private:
    static constexpr const char* kIssuer = "https://auth.openai.com";
    static constexpr const char* kClientId = "app_EMoamEEZ73f0CkXaXp7hrann";
    static constexpr const char* kRedirectUri = "http://localhost:1455/auth/callback";
    static constexpr int kPort = 1455;

    mutable std::mutex mu_;
    OAuthState state_ = OAuthState::Idle;
    std::string alias_;
    std::string code_verifier_;
    std::string expected_state_;
    std::string authorize_url_;
    std::string status_message_;
    std::string error_message_;
    std::optional<Json> auth_json_;
    bool local_server_ready_ = false;

    std::atomic<bool> stop_flag_{false};
    int listen_fd_ = -1;
    std::thread worker_;

    void run_server_loop();
    void complete_with_code(const std::string& code, const std::string& state);
    void close_socket();
};

} // namespace codex
