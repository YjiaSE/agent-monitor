#include "account_store.hpp"
#include "crypto.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace codex {

namespace {

std::string trim_copy(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && (sv[start] == ' ' || sv[start] == '\t' || sv[start] == '\n' || sv[start] == '\r')) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && (sv[end - 1] == ' ' || sv[end - 1] == '\t' || sv[end - 1] == '\n' || sv[end - 1] == '\r')) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string lower_copy(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool binary_exists_in_path(const std::string& name, const std::vector<std::string>& extra_paths) {
    for (const auto& p : extra_paths) {
        if (::access(p.c_str(), X_OK) == 0) return true;
    }
    if (const char* path_env = std::getenv("PATH")) {
        std::string_view pv(path_env);
        size_t pos = 0;
        while (pos < pv.size()) {
            size_t colon = pv.find(':', pos);
            if (colon == std::string_view::npos) colon = pv.size();
            if (colon > pos) {
                std::string cand = std::string(pv.substr(pos, colon - pos)) + "/" + name;
                if (::access(cand.c_str(), X_OK) == 0) return true;
            }
            pos = colon + 1;
        }
    }
    return false;
}

bool has_local_antigravity_cli() {
    std::string home = std::getenv("HOME") ? std::getenv("HOME") : "";
    if (binary_exists_in_path("agy", {home + "/.local/bin/agy", "/opt/homebrew/bin/agy", "/usr/local/bin/agy"})) {
        return true;
    }
    if (binary_exists_in_path("codexbar", {"/opt/homebrew/bin/codexbar", "/usr/local/bin/codexbar",
                                           "/Applications/CodexBar.app/Contents/Helpers/CodexBarCLI"})) {
        return true;
    }
    return false;
}

} // namespace

std::string provider_to_string(Provider p) {
    switch (p) {
        case Provider::Codex: return "codex";
        case Provider::Gemini: return "gemini";
        case Provider::Antigravity: return "antigravity";
    }
    return "codex";
}

std::string provider_display_name(Provider p) {
    switch (p) {
        case Provider::Codex: return "Codex";
        case Provider::Gemini: return "Gemini";
        case Provider::Antigravity: return "Antigravity";
    }
    return "Codex";
}

std::string provider_short_tag(Provider p) {
    switch (p) {
        case Provider::Codex: return "CDX";
        case Provider::Gemini: return "GEM";
        case Provider::Antigravity: return "AGY";
    }
    return "CDX";
}

std::optional<Provider> provider_from_string(std::string_view s) {
    std::string lo = lower_copy(trim_copy(s));
    if (lo == "codex" || lo == "cdx" || lo == "openai") return Provider::Codex;
    if (lo == "gemini" || lo == "gem" || lo == "gemini-cli") return Provider::Gemini;
    if (lo == "antigravity" || lo == "agy" || lo == "ag") return Provider::Antigravity;
    return std::nullopt;
}

AccountStore::AccountStore(StorePaths paths) : paths_(std::move(paths)) {
    if (paths_.codex_home.empty()) {
        paths_.codex_home = default_codex_home();
    }
    if (paths_.gemini_home.empty()) {
        paths_.gemini_home = default_gemini_home();
    }
    if (paths_.antigravity_auth_file.empty()) {
        paths_.antigravity_auth_file = default_antigravity_auth_file(paths_.gemini_home);
    }
    if (paths_.vault_dir.empty()) {
        paths_.vault_dir = paths_.codex_home / "monitor_accounts";
    }
}

std::filesystem::path AccountStore::default_codex_home() {
    if (const char* env = std::getenv("CODEX_HOME"); env && env[0] != '\0') {
        return std::filesystem::path(expand_tilde(env));
    }
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        return std::filesystem::path(home) / ".codex";
    }
    return std::filesystem::current_path() / ".codex";
}

std::filesystem::path AccountStore::default_gemini_home() {
    if (const char* env = std::getenv("GEMINI_HOME"); env && env[0] != '\0') {
        return std::filesystem::path(expand_tilde(env));
    }
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        return std::filesystem::path(home) / ".gemini";
    }
    return std::filesystem::current_path() / ".gemini";
}

std::filesystem::path AccountStore::default_antigravity_auth_file(const std::filesystem::path& gemini_home) {
    if (const char* env = std::getenv("ANTIGRAVITY_AUTH_FILE"); env && env[0] != '\0') {
        return std::filesystem::path(expand_tilde(env));
    }
    std::error_code ec;
    auto legacy_token = gemini_home / "antigravity-cli" / "antigravity-oauth-token";
    if (std::filesystem::exists(legacy_token, ec)) {
        return legacy_token;
    }
    return gemini_home / "antigravity-cli" / "oauth_creds.json";
}

std::filesystem::path AccountStore::active_auth_path(Provider p) const {
    switch (p) {
        case Provider::Codex:
            return paths_.codex_home / "auth.json";
        case Provider::Gemini:
            return paths_.gemini_home / "oauth_creds.json";
        case Provider::Antigravity:
            return paths_.antigravity_auth_file;
    }
    return paths_.codex_home / "auth.json";
}

std::string AccountStore::expand_tilde(const std::string& path) {
    if (path.empty() || path[0] != '~') return path;
    if (path.size() == 1 || path[1] == '/') {
        if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
            return std::string(home) + path.substr(1);
        }
    }
    return path;
}

bool AccountStore::ensure_vault_dir(std::string* error) const {
    std::error_code ec;
    auto vdir = vault_dir();
    if (!std::filesystem::exists(vdir, ec)) {
        std::filesystem::create_directories(vdir, ec);
        if (ec) {
            if (error) *error = "无法创建账号库目录 " + vdir.string() + ": " + ec.message();
            return false;
        }
        ::chmod(vdir.c_str(), 0700);
    }
    return true;
}

bool AccountStore::write_file_secure(const std::filesystem::path& path,
                                     const std::string& content,
                                     std::string* error) {
    std::error_code ec;
    auto parent = path.parent_path();
    if (!parent.empty() && !std::filesystem::exists(parent, ec)) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            if (error) *error = "创建父目录失败: " + ec.message();
            return false;
        }
    }

    std::string tmp_name = path.string() + ".tmp." + std::to_string(::getpid()) + "." + random_hex(4);
    int fd = ::open(tmp_name.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        if (error) *error = "无法创建临时文件 " + tmp_name + ": " + std::strerror(errno);
        return false;
    }

    ::fchmod(fd, 0600);

    size_t written = 0;
    while (written < content.size()) {
        ssize_t n = ::write(fd, content.data() + written, content.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (error) *error = "写入文件失败: " + std::string(std::strerror(errno));
            ::close(fd);
            ::unlink(tmp_name.c_str());
            return false;
        }
        written += static_cast<size_t>(n);
    }

    ::fsync(fd);
    ::close(fd);

    if (::rename(tmp_name.c_str(), path.c_str()) != 0) {
        if (error) *error = "原子替换文件失败: " + std::string(std::strerror(errno));
        ::unlink(tmp_name.c_str());
        return false;
    }
    ::chmod(path.c_str(), 0600);
    return true;
}

std::optional<Json> AccountStore::read_json_file(const std::filesystem::path& path,
                                                 std::string* error) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        if (error) *error = "无法打开文件: " + path.string();
        return std::nullopt;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string parse_err;
    auto parsed = Json::parse(oss.str(), &parse_err);
    if (!parsed) {
        if (error) *error = "JSON 解析失败 (" + path.filename().string() + "): " + parse_err;
        return std::nullopt;
    }
    return parsed;
}

std::optional<AuthCredentials> AccountStore::parse_auth_json(
    const Json& j, Provider provider, std::string* error) {
    if (!j.is_object()) {
        if (error) *error = "凭证文件根节点必须是 JSON 对象";
        return std::nullopt;
    }

    AuthCredentials creds;
    creds.provider = provider;
    creds.raw_json = j;

    if (provider == Provider::Codex) {
        if (auto v = j.get_string("auth_mode")) creds.auth_mode = *v;
        if (auto v = j.get_string("OPENAI_API_KEY")) creds.api_key = *v;
        if (auto v = j.get_string("last_refresh")) creds.last_refresh = *v;

        if (const Json* tokens = j.find("tokens"); tokens && tokens->is_object()) {
            if (auto v = tokens->get_string("id_token")) creds.id_token = *v;
            if (auto v = tokens->get_string("access_token")) creds.access_token = *v;
            if (auto v = tokens->get_string("refresh_token")) creds.refresh_token = *v;
            if (auto v = tokens->get_string("account_id")) creds.account_id = *v;
            if (auto v = tokens->get_string("login_owner_id")) creds.login_owner_id = *v;

            if (const Json* prov = tokens->find("oauth_provenance"); prov && prov->is_object()) {
                if (auto v = prov->get_string("issuer")) creds.oauth_issuer = *v;
                if (auto v = prov->get_string("client_id")) creds.oauth_client_id = *v;
            }
        } else {
            if (auto v = j.get_string("id_token")) creds.id_token = *v;
            if (auto v = j.get_string("access_token")) creds.access_token = *v;
            if (auto v = j.get_string("refresh_token")) creds.refresh_token = *v;
            if (auto v = j.get_string("account_id")) creds.account_id = *v;
            if (creds.has_oauth_tokens()) {
                creds.raw_json = build_auth_json(creds.access_token, creds.refresh_token,
                                                 creds.id_token, creds.account_id);
            }
        }

        if (creds.oauth_issuer.empty()) creds.oauth_issuer = "https://auth.openai.com";
        if (creds.oauth_client_id.empty()) creds.oauth_client_id = "app_EMoamEEZ73f0CkXaXp7hrann";

        if (creds.has_oauth_tokens()) {
            auto claims = extract_codex_jwt_claims(creds.id_token, creds.access_token);
            if (creds.account_id.empty() && !claims.account_id.empty()) {
                creds.account_id = claims.account_id;
            }
            creds.expiry_unix = claims.exp;
        }
        if (creds.auth_mode.empty()) {
            creds.auth_mode = creds.has_oauth_tokens() ? "chatgpt"
                                                       : (!creds.api_key.empty() ? "apikey" : "unknown");
        }
        if (!creds.has_oauth_tokens() && creds.api_key.empty()) {
            if (error) *error = "未找到有效的 Codex tokens 或 OPENAI_API_KEY";
            return std::nullopt;
        }
        return creds;
    }

    // Support local CLI session mode (e.g. Antigravity local agy / codexbar session)
    if (auto mode = j.get_string("auth_mode"); mode && *mode == "local_cli") {
        creds.auth_mode = "local_cli";
        return creds;
    }

    // Google OAuth providers: Gemini CLI & Antigravity
    const Json* tok_src = &j;
    if (const Json* nested = j.find("tokens"); nested && nested->is_object()) {
        tok_src = nested;
    } else if (const Json* nested2 = j.find("token"); nested2 && nested2->is_object()) {
        tok_src = nested2;
    }

    auto read_str = [&](const std::string& k) -> std::string {
        if (auto v = tok_src->get_string(k)) return *v;
        if (tok_src != &j) {
            if (auto v = j.get_string(k)) return *v;
        }
        return {};
    };

    creds.access_token = read_str("access_token");
    if (creds.access_token.empty()) creds.access_token = read_str("accessToken");
    creds.refresh_token = read_str("refresh_token");
    if (creds.refresh_token.empty()) creds.refresh_token = read_str("refreshToken");
    creds.id_token = read_str("id_token");
    if (creds.id_token.empty()) creds.id_token = read_str("idToken");
    creds.scope = read_str("scope");
    creds.project_id = read_str("project_id");
    if (creds.project_id.empty()) creds.project_id = read_str("cloudaicompanionProject");
    if (creds.project_id.empty()) creds.project_id = read_str("project");
    creds.oauth_client_id = read_str("client_id");
    creds.oauth_client_secret = read_str("client_secret");
    creds.api_key = read_str("GEMINI_API_KEY");
    if (creds.api_key.empty()) creds.api_key = read_str("api_key");
    creds.oauth_issuer = "https://oauth2.googleapis.com";

    // Parse expiry_date (Gemini CLI stores Unix milliseconds!) or expires_at / expiry
    if (auto ms = tok_src->get_int("expiry_date")) {
        creds.expiry_unix = (*ms > 100000000000LL) ? (*ms / 1000) : *ms;
    } else if (auto ms2 = j.get_int("expiry_date")) {
        creds.expiry_unix = (*ms2 > 100000000000LL) ? (*ms2 / 1000) : *ms2;
    } else if (auto exp_i = tok_src->get_int("expires_at")) {
        creds.expiry_unix = (*exp_i > 100000000000LL) ? (*exp_i / 1000) : *exp_i;
    } else if (auto exp_s = tok_src->get_string("expiry")) {
        creds.expiry_unix = parse_iso8601_utc(*exp_s);
    }

    if (creds.oauth_client_id.empty()) {
        if (provider == Provider::Gemini) {
            if (const char* env = std::getenv("GEMINI_OAUTH_CLIENT_ID"); env && env[0] != '\0') {
                creds.oauth_client_id = env;
            } else {
                creds.oauth_client_id = "681255809395-oo8ft2oprdrnp9e3aqf6av3hmdib135j.apps.googleusercontent.com";
            }
        } else {
            if (const char* env = std::getenv("ANTIGRAVITY_OAUTH_CLIENT_ID"); env && env[0] != '\0') {
                creds.oauth_client_id = env;
            } else {
                creds.oauth_client_id = "1071006060591-tmhssin2h21lcre235vtolojh4g403ep.apps.googleusercontent.com";
            }
        }
    }
    if (creds.oauth_client_secret.empty()) {
        const char* env_name = (provider == Provider::Gemini) ? "GEMINI_OAUTH_CLIENT_SECRET"
                                                              : "ANTIGRAVITY_OAUTH_CLIENT_SECRET";
        if (const char* env = std::getenv(env_name); env && env[0] != '\0') {
            creds.oauth_client_secret = env;
        }
    }

    if (creds.has_oauth_tokens()) {
        auto claims = extract_codex_jwt_claims(creds.id_token, creds.access_token);
        if (creds.account_id.empty() && !claims.subject.empty()) {
            creds.account_id = claims.subject;
        }
        if (creds.expiry_unix == 0 && claims.exp > 0) {
            creds.expiry_unix = claims.exp;
        }
    }

    creds.auth_mode = creds.has_oauth_tokens() ? "google_oauth"
                                               : (!creds.api_key.empty() ? "apikey" : "unknown");

    if (!creds.has_oauth_tokens() && creds.api_key.empty()) {
        if (error) *error = "未找到有效的 Google OAuth access_token / refresh_token";
        return std::nullopt;
    }
    return creds;
}

Json AccountStore::build_auth_json(const std::string& access_token,
                                   const std::string& refresh_token,
                                   const std::string& id_token,
                                   const std::string& account_id,
                                   const std::string& issuer,
                                   const std::string& client_id) {
    Json root = Json::object();
    root["auth_mode"] = "chatgpt";
    root["OPENAI_API_KEY"] = nullptr;

    Json tokens = Json::object();
    tokens["id_token"] = id_token;
    tokens["access_token"] = access_token;
    tokens["refresh_token"] = refresh_token;
    if (!account_id.empty()) {
        tokens["account_id"] = account_id;
    }
    Json prov = Json::object();
    prov["issuer"] = issuer.empty() ? "https://auth.openai.com" : issuer;
    prov["client_id"] = client_id.empty() ? "app_EMoamEEZ73f0CkXaXp7hrann" : client_id;
    tokens["oauth_provenance"] = std::move(prov);

    root["tokens"] = std::move(tokens);
    root["last_refresh"] = now_iso8601_utc();
    return root;
}

Json AccountStore::build_google_oauth_json(const std::string& access_token,
                                           const std::string& refresh_token,
                                           const std::string& id_token,
                                           int64_t expiry_unix,
                                           const std::string& scope,
                                           const std::string& project_id,
                                           const std::string& client_id,
                                           const std::string& client_secret) {
    Json root = Json::object();
    root["access_token"] = access_token;
    root["refresh_token"] = refresh_token;
    root["token_type"] = "Bearer";
    if (!id_token.empty()) root["id_token"] = id_token;
    if (!scope.empty()) root["scope"] = scope;
    if (expiry_unix > 0) root["expiry_date"] = static_cast<int64_t>(expiry_unix * INT64_C(1000));
    if (!project_id.empty()) root["project_id"] = project_id;
    if (!client_id.empty()) root["client_id"] = client_id;
    if (!client_secret.empty()) root["client_secret"] = client_secret;
    return root;
}

std::string AccountStore::derive_default_alias(Provider provider,
                                               const std::string& email,
                                               const std::string& account_id,
                                               const std::string& auth_mode,
                                               size_t ordinal) {
    if (!email.empty()) {
        size_t at = email.find('@');
        std::string prefix = (at != std::string::npos && at > 0) ? email.substr(0, at) : email;
        if (provider == Provider::Codex) return prefix;
        return prefix + " (" + provider_display_name(provider) + ")";
    }
    if (!account_id.empty()) {
        return provider_short_tag(provider) + "-" + account_id.substr(0, std::min<size_t>(8, account_id.size()));
    }
    if (auth_mode == "apikey") {
        return provider_display_name(provider) + " API #" + std::to_string(ordinal);
    }
    return provider_display_name(provider) + " #" + std::to_string(ordinal);
}

int AccountStore::find_matching_index(Provider provider, const AuthCredentials& creds, const std::string& email) const {
    // 1. Match same provider + account_id + email
    if (!creds.account_id.empty()) {
        for (size_t i = 0; i < accounts_.size(); ++i) {
            const auto& a = accounts_[i];
            if (a.provider != provider) continue;
            if (a.account_id == creds.account_id) {
                if (email.empty() || a.email.empty() || a.email == email) {
                    return static_cast<int>(i);
                }
            }
        }
    }
    // 2. Match same provider + email (for Google accounts)
    if (provider != Provider::Codex && !email.empty()) {
        for (size_t i = 0; i < accounts_.size(); ++i) {
            if (accounts_[i].provider == provider && !accounts_[i].email.empty() &&
                accounts_[i].email == email) {
                return static_cast<int>(i);
            }
        }
    }
    // 3. Match same provider + refresh_token
    if (!creds.refresh_token.empty()) {
        for (size_t i = 0; i < accounts_.size(); ++i) {
            if (accounts_[i].provider == provider &&
                !accounts_[i].creds.refresh_token.empty() &&
                accounts_[i].creds.refresh_token == creds.refresh_token) {
                return static_cast<int>(i);
            }
        }
    }
    // 4. Match same provider + access_token
    if (!creds.access_token.empty()) {
        for (size_t i = 0; i < accounts_.size(); ++i) {
            if (accounts_[i].provider == provider &&
                !accounts_[i].creds.access_token.empty() &&
                accounts_[i].creds.access_token == creds.access_token) {
                return static_cast<int>(i);
            }
        }
    }
    // 5. Match same provider + API key
    if (!creds.api_key.empty()) {
        for (size_t i = 0; i < accounts_.size(); ++i) {
            if (accounts_[i].provider == provider &&
                !accounts_[i].creds.api_key.empty() &&
                accounts_[i].creds.api_key == creds.api_key) {
                return static_cast<int>(i);
            }
        }
    }
    return -1;
}

std::string AccountStore::read_gemini_active_email() const {
    auto p = paths_.gemini_home / "google_accounts.json";
    if (auto j = read_json_file(p, nullptr)) {
        if (auto act = j->get_string("active")) return *act;
    }
    return {};
}

void AccountStore::write_gemini_active_email(const std::string& email) const {
    if (email.empty()) return;
    auto p = paths_.gemini_home / "google_accounts.json";
    Json doc = Json::object();
    std::vector<std::string> old_list;

    if (auto existing = read_json_file(p, nullptr); existing && existing->is_object()) {
        doc = *existing;
        if (auto prev = existing->get_string("active"); prev && !prev->empty() && *prev != email) {
            old_list.push_back(*prev);
        }
        if (const Json* old_arr = existing->find("old"); old_arr && old_arr->is_array()) {
            for (const auto& item : old_arr->as_array()) {
                if (item.is_string()) {
                    std::string s = item.as_string();
                    if (!s.empty() && s != email &&
                        std::find(old_list.begin(), old_list.end(), s) == old_list.end()) {
                        old_list.push_back(std::move(s));
                    }
                }
            }
        }
    }

    doc["active"] = email;
    Json old_j = Json::array();
    for (const auto& s : old_list) old_j.as_array().push_back(Json(s));
    doc["old"] = std::move(old_j);
    write_file_secure(p, doc.dump(2) + "\n", nullptr);
}

std::vector<std::string> AccountStore::discovery_keys_for(
    Provider provider, const AuthCredentials& creds, const std::string& email) {
    std::vector<std::string> keys;
    std::string p = provider_to_string(provider);
    if (creds.is_local_cli_mode()) {
        keys.push_back(p + ":local_cli");
        return keys;
    }
    if (!creds.account_id.empty()) {
        keys.push_back(p + ":acct:" + creds.account_id);
    }
    if (!email.empty()) {
        keys.push_back(p + ":email:" + lower_copy(email));
    }
    if (!creds.refresh_token.empty()) {
        keys.push_back(p + ":rt:" + sha256_hex(creds.refresh_token).substr(0, 16));
    }
    if (!creds.access_token.empty()) {
        keys.push_back(p + ":at:" + sha256_hex(creds.access_token).substr(0, 16));
    }
    if (!creds.api_key.empty()) {
        keys.push_back(p + ":key:" + sha256_hex(creds.api_key).substr(0, 16));
    }
    return keys;
}

bool AccountStore::is_dismissed(const std::vector<std::string>& keys) const {
    for (const auto& k : keys) {
        if (std::find(dismissed_keys_.begin(), dismissed_keys_.end(), k) != dismissed_keys_.end()) {
            return true;
        }
    }
    return false;
}

void AccountStore::add_dismissed_keys(const std::vector<std::string>& keys) {
    for (const auto& k : keys) {
        if (!k.empty() &&
            std::find(dismissed_keys_.begin(), dismissed_keys_.end(), k) == dismissed_keys_.end()) {
            dismissed_keys_.push_back(k);
        }
    }
}

void AccountStore::clear_dismissed_keys(const std::vector<std::string>& keys) {
    if (keys.empty() || dismissed_keys_.empty()) return;
    dismissed_keys_.erase(
        std::remove_if(dismissed_keys_.begin(), dismissed_keys_.end(),
                       [&](const std::string& existing) {
                           return std::find(keys.begin(), keys.end(), existing) != keys.end();
                       }),
        dismissed_keys_.end());
}

UiSettings AccountStore::load_ui_settings() const {
    UiSettings s;
    std::error_code ec;
    if (!std::filesystem::exists(settings_path(), ec)) return s;
    auto j = read_json_file(settings_path(), nullptr);
    if (!j || !j->is_object()) return s;

    if (auto v = j->get_string("active_tab"); v && !v->empty()) s.active_tab = *v;
    if (auto v = j->get_string("sort_mode"); v && !v->empty()) s.sort_mode = *v;
    if (auto v = j->get_int("refresh_interval_sec")) {
        s.refresh_interval_sec = std::clamp(static_cast<int>(*v), 10, 600);
    }
    if (auto v = j->get_bool("auto_refresh_enabled")) {
        s.auto_refresh_enabled = *v;
    }
    if (const Json* cg = j->find("collapsed_groups"); cg && cg->is_object()) {
        if (auto v = cg->get_bool("codex")) s.collapsed_codex = *v;
        if (auto v = cg->get_bool("gemini")) s.collapsed_gemini = *v;
        if (auto v = cg->get_bool("antigravity")) s.collapsed_antigravity = *v;
    }
    return s;
}

bool AccountStore::save_ui_settings(const UiSettings& s, std::string* error) const {
    if (!ensure_vault_dir(error)) return false;

    Json root = Json::object();
    root["version"] = 1;
    root["updated_at"] = now_iso8601_utc();
    root["active_tab"] = s.active_tab;
    root["sort_mode"] = s.sort_mode;
    root["refresh_interval_sec"] = std::clamp(s.refresh_interval_sec, 10, 600);
    root["auto_refresh_enabled"] = s.auto_refresh_enabled;

    Json cg = Json::object();
    cg["codex"] = s.collapsed_codex;
    cg["gemini"] = s.collapsed_gemini;
    cg["antigravity"] = s.collapsed_antigravity;
    root["collapsed_groups"] = std::move(cg);

    return write_file_secure(settings_path(), root.dump(2) + "\n", error);
}

void AccountStore::discover_provider_active(Provider provider) {
    std::error_code ec;
    auto path = active_auth_path(provider);
    if (!std::filesystem::exists(path, ec)) {
        if (provider == Provider::Antigravity && has_local_antigravity_cli()) {
            if (is_dismissed({"antigravity:local_cli"})) {
                return;
            }
            bool has_any_agy = false;
            for (const auto& a : accounts_) {
                if (a.provider == Provider::Antigravity) {
                    has_any_agy = true;
                    break;
                }
            }
            if (!has_any_agy) {
                AccountRecord rec;
                rec.id = "agy_local";
                rec.provider = Provider::Antigravity;
                rec.alias = "Antigravity (本机)";
                rec.auth_mode = "local_cli";
                rec.added_at = now_iso8601_utc();
                rec.is_active = true;
                rec.creds.provider = Provider::Antigravity;
                rec.creds.auth_mode = "local_cli";
                Json raw = Json::object();
                raw["auth_mode"] = "local_cli";
                rec.creds.raw_json = std::move(raw);
                write_file_secure(account_auth_path(rec.id), rec.creds.raw_json.dump(2) + "\n", nullptr);
                accounts_.push_back(std::move(rec));
                save_index(nullptr);
            }
        }
        return;
    }

    auto active_j = read_json_file(path, nullptr);
    if (!active_j) return;
    auto creds = parse_auth_json(*active_j, provider, nullptr);
    if (!creds) return;

    auto claims = extract_codex_jwt_claims(creds->id_token, creds->access_token);
    std::string email = claims.email;
    if (email.empty() && provider == Provider::Gemini) {
        email = read_gemini_active_email();
    }

    int idx = find_matching_index(provider, *creds, email);
    if (idx < 0) {
        if (is_dismissed(discovery_keys_for(provider, *creds, email))) {
            return;
        }
        std::string err;
        auto new_id = add_or_update_from_auth_json(*active_j, provider, "", &err, nullptr);
        if (new_id && !email.empty()) {
            for (auto& a : accounts_) {
                if (a.id == *new_id && a.email.empty()) {
                    a.email = email;
                    a.alias = derive_default_alias(provider, email, a.account_id, a.auth_mode, accounts_.size());
                    save_index(nullptr);
                    break;
                }
            }
        }
    } else {
        auto& rec = accounts_[static_cast<size_t>(idx)];
        bool newer = (creds->access_token != rec.creds.access_token) ||
                     (creds->refresh_token != rec.creds.refresh_token) ||
                     (creds->expiry_unix > rec.creds.expiry_unix);
        if (newer && (rec.creds.last_refresh.empty() || creds->last_refresh >= rec.creds.last_refresh ||
                      creds->expiry_unix >= rec.creds.expiry_unix)) {
            rec.creds = *creds;
            if (!email.empty()) rec.email = email;
            if (!claims.plan_type.empty()) rec.plan_type = claims.plan_type;
            if (!claims.user_id.empty()) rec.user_id = claims.user_id;
            if (!creds->account_id.empty()) rec.account_id = creds->account_id;
            if (!creds->project_id.empty()) rec.project_id = creds->project_id;
            rec.token_exp = creds->expiry_unix > 0 ? creds->expiry_unix : claims.exp;
            write_file_secure(account_auth_path(rec.id), rec.creds.raw_json.dump(2) + "\n", nullptr);
            save_index(nullptr);
        }
    }
}

bool AccountStore::load_and_sync(std::string* error) {
    accounts_.clear();
    dismissed_keys_.clear();
    if (!ensure_vault_dir(error)) {
        return false;
    }

    std::error_code ec;
    if (std::filesystem::exists(index_path(), ec)) {
        if (auto idx = read_json_file(index_path(), nullptr); idx && idx->is_object()) {
            if (const Json* dis = idx->find("dismissed_auto_discovery"); dis && dis->is_array()) {
                for (const auto& item : dis->as_array()) {
                    if (item.is_string() && !item.as_string().empty()) {
                        dismissed_keys_.push_back(item.as_string());
                    }
                }
            }
            if (const Json* arr = idx->find("accounts"); arr && arr->is_array()) {
                for (const auto& item : arr->as_array()) {
                    if (!item.is_object()) continue;
                    AccountRecord rec;
                    rec.id = item.get_string("id").value_or("");
                    if (rec.id.empty()) continue;
                    rec.provider = provider_from_string(item.get_string("provider").value_or("codex"))
                                       .value_or(Provider::Codex);
                    rec.alias = item.get_string("alias").value_or("");
                    rec.email = item.get_string("email").value_or("");
                    rec.account_id = item.get_string("account_id").value_or("");
                    rec.project_id = item.get_string("project_id").value_or("");
                    rec.user_id = item.get_string("user_id").value_or("");
                    rec.plan_type = item.get_string("plan_type").value_or("");
                    rec.auth_mode = item.get_string("auth_mode").value_or("");
                    rec.added_at = item.get_string("added_at").value_or("");
                    rec.last_switched_at = item.get_string("last_switched_at").value_or("");

                    auto auth_file = account_auth_path(rec.id);
                    if (std::filesystem::exists(auth_file, ec)) {
                        if (auto auth_j = read_json_file(auth_file, nullptr)) {
                            if (auto creds = parse_auth_json(*auth_j, rec.provider, nullptr)) {
                                rec.creds = std::move(*creds);
                                auto claims = extract_codex_jwt_claims(rec.creds.id_token, rec.creds.access_token);
                                if (rec.email.empty()) rec.email = claims.email;
                                if (rec.account_id.empty()) rec.account_id = !rec.creds.account_id.empty() ? rec.creds.account_id : claims.account_id;
                                if (rec.project_id.empty()) rec.project_id = rec.creds.project_id;
                                if (rec.user_id.empty()) rec.user_id = claims.user_id;
                                if (rec.plan_type.empty()) rec.plan_type = claims.plan_type;
                                if (rec.auth_mode.empty()) rec.auth_mode = rec.creds.auth_mode;
                                rec.token_exp = rec.creds.expiry_unix > 0 ? rec.creds.expiry_unix : claims.exp;
                            }
                        }
                    }
                    if (rec.creds.has_oauth_tokens() || !rec.creds.api_key.empty() || rec.creds.is_local_cli_mode()) {
                        accounts_.push_back(std::move(rec));
                    }
                }
            }
        }
    }

    // Auto-discover active credentials for all 3 providers
    discover_provider_active(Provider::Codex);
    discover_provider_active(Provider::Gemini);
    discover_provider_active(Provider::Antigravity);

    sync_active_flags_from_disk(false);
    return true;
}

void AccountStore::sync_provider_active_flag(Provider provider, bool sync_back_tokens) {
    for (auto& a : accounts_) {
        if (a.provider == provider) a.is_active = false;
    }
    std::error_code ec;
    auto path = active_auth_path(provider);
    if (!std::filesystem::exists(path, ec)) {
        if (provider == Provider::Antigravity) {
            for (auto& a : accounts_) {
                if (a.provider == Provider::Antigravity && a.creds.is_local_cli_mode()) {
                    a.is_active = true;
                    break;
                }
            }
        }
        return;
    }

    auto active_j = read_json_file(path, nullptr);
    if (!active_j) return;
    auto creds = parse_auth_json(*active_j, provider, nullptr);
    if (!creds) return;

    auto claims = extract_codex_jwt_claims(creds->id_token, creds->access_token);
    std::string email = claims.email;
    if (email.empty() && provider == Provider::Gemini) {
        email = read_gemini_active_email();
    }

    int idx = find_matching_index(provider, *creds, email);
    if (idx >= 0) {
        auto& rec = accounts_[static_cast<size_t>(idx)];
        rec.is_active = true;
        if (sync_back_tokens &&
            (creds->access_token != rec.creds.access_token ||
             creds->refresh_token != rec.creds.refresh_token)) {
            rec.creds = *creds;
            rec.token_exp = creds->expiry_unix > 0 ? creds->expiry_unix : claims.exp;
            write_file_secure(account_auth_path(rec.id), rec.creds.raw_json.dump(2) + "\n", nullptr);
        }
    }
}

void AccountStore::sync_active_flags_from_disk(bool sync_back_tokens) {
    sync_provider_active_flag(Provider::Codex, sync_back_tokens);
    sync_provider_active_flag(Provider::Gemini, sync_back_tokens);
    sync_provider_active_flag(Provider::Antigravity, sync_back_tokens);
}

bool AccountStore::refresh_active_status() {
    sync_active_flags_from_disk(true);
    return true;
}

bool AccountStore::save_index(std::string* error) const {
    if (!ensure_vault_dir(error)) return false;

    Json root = Json::object();
    root["version"] = 2;
    root["updated_at"] = now_iso8601_utc();

    Json arr = Json::array();
    for (const auto& rec : accounts_) {
        Json item = Json::object();
        item["id"] = rec.id;
        item["provider"] = provider_to_string(rec.provider);
        item["alias"] = rec.alias;
        item["email"] = rec.email;
        item["account_id"] = rec.account_id;
        item["project_id"] = rec.project_id;
        item["user_id"] = rec.user_id;
        item["plan_type"] = rec.plan_type;
        item["auth_mode"] = rec.auth_mode;
        item["added_at"] = rec.added_at;
        item["last_switched_at"] = rec.last_switched_at;
        arr.as_array().push_back(std::move(item));
    }
    root["accounts"] = std::move(arr);

    Json dis = Json::array();
    for (const auto& k : dismissed_keys_) {
        dis.as_array().push_back(Json(k));
    }
    root["dismissed_auto_discovery"] = std::move(dis);

    return write_file_secure(index_path(), root.dump(2) + "\n", error);
}

std::optional<AccountRecord> AccountStore::find_by_id(const std::string& id) const {
    for (const auto& a : accounts_) {
        if (a.id == id) return a;
    }
    return std::nullopt;
}

std::string AccountStore::active_account_id(Provider p) const {
    for (const auto& a : accounts_) {
        if (a.provider == p && a.is_active) return a.id;
    }
    return {};
}

std::optional<std::string> AccountStore::add_or_update_from_auth_json(
    const Json& auth_json,
    Provider provider,
    const std::string& preferred_alias,
    std::string* error,
    bool* was_updated) {
    if (was_updated) *was_updated = false;
    if (!ensure_vault_dir(error)) return std::nullopt;

    auto creds = parse_auth_json(auth_json, provider, error);
    if (!creds) return std::nullopt;

    auto claims = extract_codex_jwt_claims(creds->id_token, creds->access_token);
    std::string email = claims.email;
    if (email.empty() && provider == Provider::Gemini) {
        email = read_gemini_active_email();
    }
    std::string account_id = !creds->account_id.empty() ? creds->account_id : claims.account_id;
    if (creds->account_id.empty() && !account_id.empty()) {
        creds->account_id = account_id;
    }

    // Explicit add/import overrides any prior dismissal
    clear_dismissed_keys(discovery_keys_for(provider, *creds, email));

    int idx = find_matching_index(provider, *creds, email);
    std::string clean_alias = trim_copy(preferred_alias);

    if (idx >= 0) {
        auto& rec = accounts_[static_cast<size_t>(idx)];
        if (!clean_alias.empty()) rec.alias = clean_alias;
        if (!email.empty()) rec.email = email;
        if (!account_id.empty()) rec.account_id = account_id;
        if (!creds->project_id.empty()) rec.project_id = creds->project_id;
        if (!claims.user_id.empty()) rec.user_id = claims.user_id;
        if (!claims.plan_type.empty()) rec.plan_type = claims.plan_type;
        rec.auth_mode = creds->auth_mode;
        rec.token_exp = creds->expiry_unix > 0 ? creds->expiry_unix : claims.exp;
        rec.creds = std::move(*creds);

        if (!write_file_secure(account_auth_path(rec.id), rec.creds.raw_json.dump(2) + "\n", error)) {
            return std::nullopt;
        }
        if (!save_index(error)) return std::nullopt;
        sync_provider_active_flag(provider, false);
        if (was_updated) *was_updated = true;
        return rec.id;
    }

    AccountRecord rec;
    rec.id = provider_to_string(provider).substr(0, 3) + "_" + random_hex(6);
    rec.provider = provider;
    rec.email = email;
    rec.account_id = account_id;
    rec.project_id = creds->project_id;
    rec.user_id = claims.user_id;
    rec.plan_type = !claims.plan_type.empty() ? claims.plan_type
                                              : (creds->is_api_key_mode() ? "api" : "");
    rec.auth_mode = creds->auth_mode;
    rec.alias = !clean_alias.empty()
                    ? clean_alias
                    : derive_default_alias(provider, rec.email, rec.account_id, rec.auth_mode, accounts_.size() + 1);
    rec.added_at = now_iso8601_utc();
    rec.token_exp = creds->expiry_unix > 0 ? creds->expiry_unix : claims.exp;
    rec.creds = std::move(*creds);

    if (!write_file_secure(account_auth_path(rec.id), rec.creds.raw_json.dump(2) + "\n", error)) {
        return std::nullopt;
    }

    std::string new_id = rec.id;
    accounts_.push_back(std::move(rec));
    if (!save_index(error)) return std::nullopt;
    sync_provider_active_flag(provider, false);
    return new_id;
}

std::optional<std::string> AccountStore::import_from_file(
    const std::string& path,
    Provider provider,
    const std::string& preferred_alias,
    std::string* error,
    bool* was_updated) {
    std::string expanded = expand_tilde(trim_copy(path));
    if (expanded.empty()) {
        if (error) *error = "文件路径不能为空";
        return std::nullopt;
    }
    auto j = read_json_file(expanded, error);
    if (!j) return std::nullopt;
    return add_or_update_from_auth_json(*j, provider, preferred_alias, error, was_updated);
}

std::optional<std::string> AccountStore::import_current_active(
    Provider provider,
    const std::string& preferred_alias,
    std::string* error,
    bool* was_updated) {
    std::error_code ec;
    auto path = active_auth_path(provider);
    if (!std::filesystem::exists(path, ec) && provider == Provider::Antigravity && has_local_antigravity_cli()) {
        clear_dismissed_keys({"antigravity:local_cli"});
        Json raw = Json::object();
        raw["auth_mode"] = "local_cli";
        std::string alias = trim_copy(preferred_alias).empty() ? "Antigravity (本机)" : trim_copy(preferred_alias);
        for (auto& a : accounts_) {
            if (a.provider == Provider::Antigravity && a.creds.is_local_cli_mode()) {
                a.alias = alias;
                save_index(nullptr);
                if (was_updated) *was_updated = true;
                return a.id;
            }
        }
        AccountRecord rec;
        rec.id = "agy_local";
        rec.provider = Provider::Antigravity;
        rec.alias = alias;
        rec.auth_mode = "local_cli";
        rec.added_at = now_iso8601_utc();
        rec.is_active = true;
        rec.creds.provider = Provider::Antigravity;
        rec.creds.auth_mode = "local_cli";
        rec.creds.raw_json = raw;
        if (!write_file_secure(account_auth_path(rec.id), raw.dump(2) + "\n", error)) return std::nullopt;
        accounts_.push_back(std::move(rec));
        if (!save_index(error)) return std::nullopt;
        if (was_updated) *was_updated = false;
        return std::string("agy_local");
    }
    return import_from_file(path.string(), provider, preferred_alias, error, was_updated);
}

std::optional<std::string> AccountStore::add_manual(
    Provider provider,
    const std::string& alias,
    const std::string& input_or_access_token,
    const std::string& refresh_token,
    const std::string& account_or_project_id,
    std::string* error,
    bool* was_updated) {
    std::string trimmed = trim_copy(input_or_access_token);
    if (trimmed.empty()) {
        if (error) *error = "Token 或凭证 JSON 不能为空";
        return std::nullopt;
    }

    if (trimmed.front() == '{') {
        std::string parse_err;
        auto j = Json::parse(trimmed, &parse_err);
        if (!j) {
            if (error) *error = "JSON 格式无效: " + parse_err;
            return std::nullopt;
        }
        return add_or_update_from_auth_json(*j, provider, alias, error, was_updated);
    }

    if (provider == Provider::Codex) {
        if (trimmed.rfind("sk-", 0) == 0 && refresh_token.empty()) {
            Json root = Json::object();
            root["auth_mode"] = "apikey";
            root["OPENAI_API_KEY"] = trimmed;
            root["tokens"] = nullptr;
            root["last_refresh"] = now_iso8601_utc();
            return add_or_update_from_auth_json(root, provider, alias, error, was_updated);
        }
        auto claims = extract_codex_jwt_claims("", trimmed);
        std::string acct = trim_copy(account_or_project_id);
        if (acct.empty()) acct = claims.account_id;
        Json auth_j = build_auth_json(trimmed, trim_copy(refresh_token), "", acct);
        return add_or_update_from_auth_json(auth_j, provider, alias, error, was_updated);
    }

    // Gemini / Antigravity manual Google token entry
    if (trimmed.rfind("AIza", 0) == 0 && refresh_token.empty()) {
        Json root = Json::object();
        root["GEMINI_API_KEY"] = trimmed;
        return add_or_update_from_auth_json(root, provider, alias, error, was_updated);
    }
    Json auth_j = build_google_oauth_json(trimmed, trim_copy(refresh_token), "", 0, "",
                                          trim_copy(account_or_project_id));
    return add_or_update_from_auth_json(auth_j, provider, alias, error, was_updated);
}

bool AccountStore::switch_to_account(const std::string& id, std::string* error) {
    auto it = std::find_if(accounts_.begin(), accounts_.end(),
                           [&](const AccountRecord& a) { return a.id == id; });
    if (it == accounts_.end()) {
        if (error) *error = "未找到目标账号";
        return false;
    }

    if (!ensure_vault_dir(error)) return false;

    Provider prov = it->provider;
    if (it->creds.is_local_cli_mode()) {
        for (auto& a : accounts_) {
            if (a.provider == prov) a.is_active = (a.id == id);
        }
        it->last_switched_at = now_iso8601_utc();
        save_index(nullptr);
        return true;
    }
    auto target_path = active_auth_path(prov);

    // Sync back any refreshed tokens from the currently active file for this provider
    sync_provider_active_flag(prov, true);

    // Backup existing active file before replacing
    std::error_code ec;
    if (std::filesystem::exists(target_path, ec)) {
        std::ifstream ifs(target_path);
        if (ifs.is_open()) {
            std::ostringstream oss;
            oss << ifs.rdbuf();
            std::string existing_content = oss.str();
            if (!existing_content.empty()) {
                std::string prefix = provider_to_string(prov);
                auto init_bak = vault_dir() / (prefix + "_initial_backup.auth.json");
                if (!std::filesystem::exists(init_bak, ec)) {
                    write_file_secure(init_bak, existing_content, nullptr);
                }
                write_file_secure(vault_dir() / (prefix + "_last_backup.auth.json"), existing_content, nullptr);
            }
        }
    }

    std::string payload = it->creds.raw_json.dump(2) + "\n";
    if (!write_file_secure(target_path, payload, error)) {
        return false;
    }

    if (prov == Provider::Gemini && !it->email.empty()) {
        write_gemini_active_email(it->email);
    }

    for (auto& a : accounts_) {
        if (a.provider == prov) {
            a.is_active = (a.id == id);
        }
    }
    it->last_switched_at = now_iso8601_utc();
    save_index(nullptr);
    return true;
}

bool AccountStore::rename_account(const std::string& id, const std::string& new_alias, std::string* error) {
    std::string clean = trim_copy(new_alias);
    if (clean.empty()) {
        if (error) *error = "备注名称不能为空";
        return false;
    }
    for (auto& a : accounts_) {
        if (a.id == id) {
            a.alias = clean;
            return save_index(error);
        }
    }
    if (error) *error = "未找到目标账号";
    return false;
}

bool AccountStore::remove_account(const std::string& id, std::string* error) {
    auto it = std::find_if(accounts_.begin(), accounts_.end(),
                           [&](const AccountRecord& a) { return a.id == id; });
    if (it == accounts_.end()) {
        if (error) *error = "未找到目标账号";
        return false;
    }
    add_dismissed_keys(discovery_keys_for(it->provider, it->creds, it->email));
    std::error_code ec;
    std::filesystem::remove(account_auth_path(id), ec);
    accounts_.erase(it);
    return save_index(error);
}

bool AccountStore::update_account_tokens(const std::string& id,
                                         const std::string& new_access_token,
                                         const std::string& new_refresh_token,
                                         const std::string& new_id_token,
                                         int64_t new_expiry_unix,
                                         std::string* error) {
    for (auto& rec : accounts_) {
        if (rec.id != id) continue;

        if (!new_access_token.empty()) rec.creds.access_token = new_access_token;
        if (!new_refresh_token.empty()) rec.creds.refresh_token = new_refresh_token;
        if (!new_id_token.empty()) rec.creds.id_token = new_id_token;
        if (new_expiry_unix > 0) rec.creds.expiry_unix = new_expiry_unix;
        rec.creds.last_refresh = now_iso8601_utc();

        if (rec.provider == Provider::Codex) {
            if (!rec.creds.raw_json.is_object()) {
                rec.creds.raw_json = build_auth_json(rec.creds.access_token, rec.creds.refresh_token,
                                                     rec.creds.id_token, rec.creds.account_id,
                                                     rec.creds.oauth_issuer, rec.creds.oauth_client_id);
            } else {
                Json& tokens = rec.creds.raw_json["tokens"];
                if (!tokens.is_object()) tokens = Json::object();
                if (!rec.creds.access_token.empty()) tokens["access_token"] = rec.creds.access_token;
                if (!rec.creds.refresh_token.empty()) tokens["refresh_token"] = rec.creds.refresh_token;
                if (!rec.creds.id_token.empty()) tokens["id_token"] = rec.creds.id_token;
                if (!rec.creds.account_id.empty()) tokens["account_id"] = rec.creds.account_id;
                rec.creds.raw_json["last_refresh"] = rec.creds.last_refresh;
            }
        } else {
            if (!rec.creds.raw_json.is_object()) {
                rec.creds.raw_json = build_google_oauth_json(
                    rec.creds.access_token, rec.creds.refresh_token, rec.creds.id_token,
                    rec.creds.expiry_unix, rec.creds.scope, rec.creds.project_id,
                    rec.creds.oauth_client_id, rec.creds.oauth_client_secret);
            } else {
                if (!rec.creds.access_token.empty()) rec.creds.raw_json["access_token"] = rec.creds.access_token;
                if (!rec.creds.refresh_token.empty()) rec.creds.raw_json["refresh_token"] = rec.creds.refresh_token;
                if (!rec.creds.id_token.empty()) rec.creds.raw_json["id_token"] = rec.creds.id_token;
                if (rec.creds.expiry_unix > 0) rec.creds.raw_json["expiry_date"] = static_cast<int64_t>(rec.creds.expiry_unix * INT64_C(1000));
            }
        }

        auto claims = extract_codex_jwt_claims(rec.creds.id_token, rec.creds.access_token);
        if (!claims.email.empty()) rec.email = claims.email;
        if (!claims.plan_type.empty()) rec.plan_type = claims.plan_type;
        if (!claims.user_id.empty()) rec.user_id = claims.user_id;
        rec.token_exp = rec.creds.expiry_unix > 0 ? rec.creds.expiry_unix : claims.exp;

        std::string payload = rec.creds.raw_json.dump(2) + "\n";
        if (!write_file_secure(account_auth_path(rec.id), payload, error)) {
            return false;
        }
        if (rec.is_active) {
            write_file_secure(active_auth_path(rec.provider), payload, nullptr);
        }
        save_index(nullptr);
        return true;
    }
    if (error) *error = "未找到目标账号";
    return false;
}

bool AccountStore::update_account_metadata(const std::string& id,
                                           const std::string& email,
                                           const std::string& plan_type,
                                           const std::string& user_id,
                                           const std::string& account_id,
                                           const std::string& project_id) {
    bool changed = false;
    for (auto& rec : accounts_) {
        if (rec.id != id) continue;
        if (!email.empty() && rec.email != email) {
            rec.email = email;
            changed = true;
        }
        if (!plan_type.empty() && rec.plan_type != plan_type) {
            rec.plan_type = plan_type;
            changed = true;
        }
        if (!user_id.empty() && rec.user_id != user_id) {
            rec.user_id = user_id;
            changed = true;
        }
        if (!account_id.empty() && rec.account_id != account_id) {
            rec.account_id = account_id;
            changed = true;
        }
        if (!project_id.empty() && rec.project_id != project_id) {
            rec.project_id = project_id;
            rec.creds.project_id = project_id;
            changed = true;
        }
        break;
    }
    if (changed) {
        save_index(nullptr);
    }
    return changed;
}

} // namespace codex
