#include "oauth_login.hpp"
#include "account_store.hpp"
#include "codex_api.hpp"
#include "crypto.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace codex {

namespace {

std::optional<std::string> extract_query_param(std::string_view query, std::string_view key) {
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        if (amp == std::string_view::npos) amp = query.size();
        std::string_view pair = query.substr(pos, amp - pos);
        size_t eq = pair.find('=');
        if (eq != std::string_view::npos) {
            if (pair.substr(0, eq) == key) {
                return url_decode(pair.substr(eq + 1));
            }
        }
        pos = amp + 1;
    }
    return std::nullopt;
}

void send_http_html(int fd, int status_code, const std::string& status_text, const std::string& html) {
    std::string resp =
        "HTTP/1.1 " + std::to_string(status_code) + " " + status_text + "\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Content-Length: " + std::to_string(html.size()) + "\r\n"
        "Connection: close\r\n\r\n" + html;
    size_t sent = 0;
    while (sent < resp.size()) {
        ssize_t n = ::send(fd, resp.data() + sent, resp.size() - sent, 0);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
}

} // namespace

OAuthLoginSession::~OAuthLoginSession() {
    cancel();
}

void OAuthLoginSession::open_url_in_browser(const std::string& url) {
    pid_t pid = ::fork();
    if (pid == 0) {
        int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            if (devnull > 2) ::close(devnull);
        }
#ifdef __APPLE__
        ::execlp("open", "open", url.c_str(), nullptr);
#else
        ::execlp("xdg-open", "xdg-open", url.c_str(), nullptr);
#endif
        ::_exit(127);
    }
}

void OAuthLoginSession::close_socket() {
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
}

void OAuthLoginSession::cancel() {
    stop_flag_.store(true);
    close_socket();
    if (worker_.joinable()) {
        worker_.join();
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (state_ == OAuthState::WaitingForBrowser || state_ == OAuthState::ExchangingToken) {
        state_ = OAuthState::Cancelled;
        status_message_ = "已取消登录";
    }
}

bool OAuthLoginSession::start(const std::string& alias, bool open_browser) {
    cancel();

    stop_flag_.store(false);
    std::string verifier = random_base64url(32);
    auto digest = sha256(verifier);
    std::string challenge = base64url_encode(digest.data(), digest.size());
    std::string state = random_base64url(24);

    std::string url =
        std::string(kIssuer) + "/oauth/authorize"
        "?response_type=code"
        "&client_id=" + url_encode(kClientId) +
        "&redirect_uri=" + url_encode(kRedirectUri) +
        "&scope=" + url_encode("openid profile email offline_access") +
        "&code_challenge=" + url_encode(challenge) +
        "&code_challenge_method=S256"
        "&id_token_add_organizations=true"
        "&codex_cli_simplified_flow=true"
        "&originator=codex_cli_rs"
        "&state=" + url_encode(state);

    // Bind local callback listener on 127.0.0.1:1455
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    bool server_ok = false;
    std::string bind_warn;
    if (fd >= 0) {
        int yes = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(kPort);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
            ::listen(fd, 8) == 0) {
            listen_fd_ = fd;
            server_ok = true;
        } else {
            bind_warn = "端口 1455 已被占用，请在浏览器登录后粘贴回调 URL";
            ::close(fd);
        }
    }

    {
        std::lock_guard<std::mutex> lock(mu_);
        alias_ = alias;
        code_verifier_ = verifier;
        expected_state_ = state;
        authorize_url_ = url;
        auth_json_.reset();
        error_message_.clear();
        local_server_ready_ = server_ok;
        state_ = OAuthState::WaitingForBrowser;
        status_message_ = server_ok
                              ? "已打开浏览器，等待 OpenAI 登录回调 (localhost:1455)..."
                              : bind_warn;
    }

    if (open_browser) {
        open_url_in_browser(url);
    }

    if (server_ok) {
        worker_ = std::thread([this]() { run_server_loop(); });
    }
    return true;
}

void OAuthLoginSession::run_server_loop() {
    while (!stop_flag_.load()) {
        int fd = listen_fd_;
        if (fd < 0) break;

        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        int rc = ::poll(&pfd, 1, 200);
        if (rc <= 0) continue;
        if (!(pfd.revents & POLLIN)) continue;

        sockaddr_in client_addr{};
        socklen_t client_len = sizeof(client_addr);
        int client_fd = ::accept(fd, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
        if (client_fd < 0) continue;

        timeval tv{};
        tv.tv_sec = 5;
        ::setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        char buf[4096];
        ssize_t n = ::recv(client_fd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) {
            ::close(client_fd);
            continue;
        }
        buf[n] = '\0';
        std::string_view req(buf, static_cast<size_t>(n));

        // Parse request line: GET /auth/callback?code=...&state=... HTTP/1.1
        size_t line_end = req.find("\r\n");
        std::string_view first_line = (line_end == std::string_view::npos) ? req : req.substr(0, line_end);
        size_t sp1 = first_line.find(' ');
        size_t sp2 = (sp1 == std::string_view::npos) ? std::string_view::npos : first_line.find(' ', sp1 + 1);
        if (sp1 == std::string_view::npos || sp2 == std::string_view::npos) {
            send_http_html(client_fd, 400, "Bad Request", "<h1>Bad Request</h1>");
            ::close(client_fd);
            continue;
        }
        std::string_view target = first_line.substr(sp1 + 1, sp2 - sp1 - 1);
        if (target.rfind("/auth/callback", 0) != 0) {
            send_http_html(client_fd, 404, "Not Found", "<h1>Not Found</h1>");
            ::close(client_fd);
            continue;
        }

        size_t qpos = target.find('?');
        std::string_view query = (qpos == std::string_view::npos) ? std::string_view{} : target.substr(qpos + 1);

        if (auto err = extract_query_param(query, "error")) {
            std::string desc = extract_query_param(query, "error_description").value_or(*err);
            send_http_html(client_fd, 400, "Bad Request",
                           "<!doctype html><html><meta charset='utf-8'><body style='font-family:sans-serif;padding:40px;background:#1a1b26;color:#f7768e'>"
                           "<h2>授权失败</h2><p>" + desc + "</p></body></html>");
            ::close(client_fd);
            std::lock_guard<std::mutex> lock(mu_);
            state_ = OAuthState::Failed;
            error_message_ = "授权失败: " + desc;
            break;
        }

        auto code = extract_query_param(query, "code");
        auto state = extract_query_param(query, "state");
        if (!code || code->empty()) {
            send_http_html(client_fd, 400, "Bad Request", "<h1>Missing authorization code</h1>");
            ::close(client_fd);
            continue;
        }

        send_http_html(
            client_fd, 200, "OK",
            "<!doctype html><html><meta charset='utf-8'>"
            "<body style='font-family:-apple-system,sans-serif;display:flex;align-items:center;"
            "justify-content:center;height:100vh;margin:0;background:#1a1b26;color:#c0caf5;'>"
            "<div style='text-align:center;padding:36px 48px;border-radius:16px;background:#24283b;"
            "border:1px solid #414868;'>"
            "<h2 style='color:#9ece6a;margin-top:0'>✓ Codex 账号授权成功</h2>"
            "<p style='color:#a9b1d6'>凭证已发送至 Codex Monitor TUI，您现在可以关闭此标签页。</p>"
            "</div></body></html>");
        ::close(client_fd);

        complete_with_code(*code, state.value_or(""));
        break;
    }
    close_socket();
}

bool OAuthLoginSession::submit_callback_url(const std::string& callback_url) {
    size_t qpos = callback_url.find('?');
    std::string_view query = (qpos == std::string_view::npos)
                                 ? std::string_view(callback_url)
                                 : std::string_view(callback_url).substr(qpos + 1);
    auto code = extract_query_param(query, "code");
    auto state = extract_query_param(query, "state");
    if (!code || code->empty()) {
        std::lock_guard<std::mutex> lock(mu_);
        error_message_ = "未能从回调 URL 中解析出 code 参数";
        return false;
    }

    stop_flag_.store(true);
    close_socket();
    if (worker_.joinable()) {
        worker_.join();
    }

    std::string c = *code;
    std::string s = state.value_or("");
    worker_ = std::thread([this, c, s]() { complete_with_code(c, s); });
    return true;
}

void OAuthLoginSession::complete_with_code(const std::string& code, const std::string& state) {
    std::string verifier;
    std::string expected;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (state_ == OAuthState::Cancelled || state_ == OAuthState::Succeeded) return;
        verifier = code_verifier_;
        expected = expected_state_;
        if (!expected.empty() && !state.empty() && state != expected) {
            state_ = OAuthState::Failed;
            error_message_ = "OAuth state 校验不匹配，请重试";
            return;
        }
        state_ = OAuthState::ExchangingToken;
        status_message_ = "正在交换 OAuth Token...";
    }

    auto tok = CodexApi::exchange_authorization_code(kIssuer, kClientId, code, kRedirectUri, verifier);
    std::lock_guard<std::mutex> lock(mu_);
    if (!tok.ok) {
        state_ = OAuthState::Failed;
        error_message_ = "Token 交换失败: " + tok.error;
        return;
    }

    auto claims = extract_codex_jwt_claims(tok.id_token, tok.access_token);
    auth_json_ = AccountStore::build_auth_json(
        tok.access_token, tok.refresh_token, tok.id_token, claims.account_id, kIssuer, kClientId);
    state_ = OAuthState::Succeeded;
    status_message_ = "登录成功！" + (claims.email.empty() ? "" : (" (" + claims.email + ")"));
}

OAuthSnapshot OAuthLoginSession::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    OAuthSnapshot s;
    s.state = state_;
    s.authorize_url = authorize_url_;
    s.status_message = status_message_;
    s.error_message = error_message_;
    s.alias = alias_;
    s.auth_json = auth_json_;
    s.local_server_ready = local_server_ready_;
    return s;
}

} // namespace codex
