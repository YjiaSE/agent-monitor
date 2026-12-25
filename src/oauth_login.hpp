#pragma once

#include "account_store.hpp"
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
    Provider provider = Provider::Codex;
    std::string authorize_url;
    std::string redirect_uri;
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

    // Start PKCE flow + loopback server + launch browser for Codex, Gemini, or Antigravity
    bool start(Provider provider, const std::string& alias, bool open_browser = true);

    // Manually submit the redirected callback URL (useful over SSH or if port is busy)
    bool submit_callback_url(const std::string& callback_url);

    void cancel();
    OAuthSnapshot snapshot() const;

    static void open_url_in_browser(const std::string& url);

private:
    mutable std::mutex mu_;
    OAuthState state_ = OAuthState::Idle;
    Provider provider_ = Provider::Codex;
    std::string alias_;
    std::string token_url_;
    std::string client_id_;
    std::string client_secret_;
    std::string redirect_uri_;
    std::string callback_path_;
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
