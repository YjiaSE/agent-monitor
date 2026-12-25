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

} // namespace

AccountStore::AccountStore(std::filesystem::path codex_home)
    : codex_home_(codex_home.empty() ? default_codex_home() : std::move(codex_home)) {}

std::filesystem::path AccountStore::default_codex_home() {
    if (const char* env = std::getenv("CODEX_HOME"); env && env[0] != '\0') {
        return std::filesystem::path(expand_tilde(env));
    }
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        return std::filesystem::path(home) / ".codex";
    }
    return std::filesystem::current_path() / ".codex";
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
    if (!std::filesystem::exists(codex_home_, ec)) {
        std::filesystem::create_directories(codex_home_, ec);
        if (ec) {
            if (error) *error = "无法创建目录 " + codex_home_.string() + ": " + ec.message();
            return false;
        }
    }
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

std::optional<AuthCredentials> AccountStore::parse_auth_json(const Json& j, std::string* error) {
    if (!j.is_object()) {
        if (error) *error = "auth.json 根节点必须是 JSON 对象";
        return std::nullopt;
    }

    AuthCredentials creds;
    creds.raw_json = j;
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
        // Also tolerate flat token objects pasted by users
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

    // Fill account_id from JWT claims if missing
    if (creds.account_id.empty() && creds.has_oauth_tokens()) {
        auto claims = extract_codex_jwt_claims(creds.id_token, creds.access_token);
        if (!claims.account_id.empty()) {
            creds.account_id = claims.account_id;
        }
    }

    if (creds.auth_mode.empty()) {
        creds.auth_mode = creds.has_oauth_tokens() ? "chatgpt" : (!creds.api_key.empty() ? "apikey" : "unknown");
    }

    if (!creds.has_oauth_tokens() && creds.api_key.empty()) {
        if (error) *error = "未找到有效的 tokens (access_token / refresh_token) 或 OPENAI_API_KEY";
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

std::string AccountStore::derive_default_alias(const std::string& email,
                                               const std::string& account_id,
                                               const std::string& auth_mode,
                                               size_t ordinal) {
    if (!email.empty()) {
        size_t at = email.find('@');
        if (at != std::string::npos && at > 0) {
            return email.substr(0, at);
        }
        return email;
    }
    if (!account_id.empty()) {
        return "acct-" + account_id.substr(0, std::min<size_t>(8, account_id.size()));
    }
    if (auth_mode == "apikey") {
        return "API Key #" + std::to_string(ordinal);
    }
    return "账号 #" + std::to_string(ordinal);
}

int AccountStore::find_matching_index(const AuthCredentials& creds, const std::string& email) const {
    // 1. Strong match: account_id + email (or login_owner_id)
    if (!creds.account_id.empty()) {
        for (size_t i = 0; i < accounts_.size(); ++i) {
            const auto& a = accounts_[i];
            if (a.account_id == creds.account_id) {
                if (email.empty() || a.email.empty() || a.email == email) {
                    return static_cast<int>(i);
                }
            }
        }
    }
    // 2. Match by refresh_token
    if (!creds.refresh_token.empty()) {
        for (size_t i = 0; i < accounts_.size(); ++i) {
            if (!accounts_[i].creds.refresh_token.empty() &&
                accounts_[i].creds.refresh_token == creds.refresh_token) {
                return static_cast<int>(i);
            }
        }
    }
    // 3. Match by access_token
    if (!creds.access_token.empty()) {
        for (size_t i = 0; i < accounts_.size(); ++i) {
            if (!accounts_[i].creds.access_token.empty() &&
                accounts_[i].creds.access_token == creds.access_token) {
                return static_cast<int>(i);
            }
        }
    }
    // 4. Match by API key
    if (!creds.api_key.empty()) {
        for (size_t i = 0; i < accounts_.size(); ++i) {
            if (!accounts_[i].creds.api_key.empty() &&
                accounts_[i].creds.api_key == creds.api_key) {
                return static_cast<int>(i);
            }
        }
    }
    return -1;
}

bool AccountStore::load_and_sync(std::string* error) {
    accounts_.clear();
    if (!ensure_vault_dir(error)) {
        return false;
    }

    // Load existing vault index if present
    std::error_code ec;
    if (std::filesystem::exists(index_path(), ec)) {
        std::string read_err;
        auto idx = read_json_file(index_path(), &read_err);
        if (idx && idx->is_object()) {
            if (const Json* arr = idx->find("accounts"); arr && arr->is_array()) {
                for (const auto& item : arr->as_array()) {
                    if (!item.is_object()) continue;
                    AccountRecord rec;
                    rec.id = item.get_string("id").value_or("");
                    if (rec.id.empty()) continue;
                    rec.alias = item.get_string("alias").value_or("");
                    rec.email = item.get_string("email").value_or("");
                    rec.account_id = item.get_string("account_id").value_or("");
                    rec.user_id = item.get_string("user_id").value_or("");
                    rec.plan_type = item.get_string("plan_type").value_or("");
                    rec.auth_mode = item.get_string("auth_mode").value_or("");
                    rec.added_at = item.get_string("added_at").value_or("");
                    rec.last_switched_at = item.get_string("last_switched_at").value_or("");

                    auto auth_file = account_auth_path(rec.id);
                    if (std::filesystem::exists(auth_file, ec)) {
                        if (auto auth_j = read_json_file(auth_file, nullptr)) {
                            if (auto creds = parse_auth_json(*auth_j, nullptr)) {
                                rec.creds = std::move(*creds);
                                auto claims = extract_codex_jwt_claims(rec.creds.id_token, rec.creds.access_token);
                                if (rec.email.empty()) rec.email = claims.email;
                                if (rec.account_id.empty()) rec.account_id = !rec.creds.account_id.empty() ? rec.creds.account_id : claims.account_id;
                                if (rec.user_id.empty()) rec.user_id = claims.user_id;
                                if (rec.plan_type.empty()) rec.plan_type = claims.plan_type;
                                if (rec.auth_mode.empty()) rec.auth_mode = rec.creds.auth_mode;
                                rec.token_exp = claims.exp;
                            }
                        }
                    }
                    if (rec.creds.has_oauth_tokens() || !rec.creds.api_key.empty()) {
                        accounts_.push_back(std::move(rec));
                    }
                }
            }
        }
    }

    // Auto-discover & sync current active ~/.codex/auth.json
    if (std::filesystem::exists(active_auth_path(), ec)) {
        if (auto active_j = read_json_file(active_auth_path(), nullptr)) {
            if (auto creds = parse_auth_json(*active_j, nullptr)) {
                auto claims = extract_codex_jwt_claims(creds->id_token, creds->access_token);
                int idx = find_matching_index(*creds, claims.email);
                if (idx < 0) {
                    // Auto-import current active Codex account!
                    std::string import_err;
                    add_or_update_from_auth_json(*active_j, "", &import_err, nullptr);
                } else {
                    // Sync newer tokens from active ~/.codex/auth.json back into vault
                    auto& rec = accounts_[static_cast<size_t>(idx)];
                    bool changed = (creds->access_token != rec.creds.access_token) ||
                                   (creds->refresh_token != rec.creds.refresh_token) ||
                                   (creds->last_refresh > rec.creds.last_refresh);
                    if (changed && (rec.creds.last_refresh.empty() || creds->last_refresh >= rec.creds.last_refresh)) {
                        rec.creds = *creds;
                        if (!claims.email.empty()) rec.email = claims.email;
                        if (!claims.plan_type.empty()) rec.plan_type = claims.plan_type;
                        if (!claims.user_id.empty()) rec.user_id = claims.user_id;
                        if (!creds->account_id.empty()) rec.account_id = creds->account_id;
                        rec.token_exp = claims.exp;
                        write_file_secure(account_auth_path(rec.id), rec.creds.raw_json.dump(2) + "\n", nullptr);
                        save_index(nullptr);
                    }
                }
            }
        }
    }

    sync_active_flags_from_disk(false);
    return true;
}

void AccountStore::sync_active_flags_from_disk(bool sync_back_tokens) {
    for (auto& a : accounts_) {
        a.is_active = false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(active_auth_path(), ec)) return;

    auto active_j = read_json_file(active_auth_path(), nullptr);
    if (!active_j) return;
    auto creds = parse_auth_json(*active_j, nullptr);
    if (!creds) return;

    auto claims = extract_codex_jwt_claims(creds->id_token, creds->access_token);
    int idx = find_matching_index(*creds, claims.email);
    if (idx >= 0) {
        auto& rec = accounts_[static_cast<size_t>(idx)];
        rec.is_active = true;
        if (sync_back_tokens &&
            (creds->access_token != rec.creds.access_token ||
             creds->refresh_token != rec.creds.refresh_token)) {
            rec.creds = *creds;
            rec.token_exp = claims.exp;
            write_file_secure(account_auth_path(rec.id), rec.creds.raw_json.dump(2) + "\n", nullptr);
        }
    }
}

bool AccountStore::refresh_active_status() {
    sync_active_flags_from_disk(true);
    return true;
}

bool AccountStore::save_index(std::string* error) const {
    if (!ensure_vault_dir(error)) return false;

    Json root = Json::object();
    root["version"] = 1;
    root["updated_at"] = now_iso8601_utc();

    Json arr = Json::array();
    for (const auto& rec : accounts_) {
        Json item = Json::object();
        item["id"] = rec.id;
        item["alias"] = rec.alias;
        item["email"] = rec.email;
        item["account_id"] = rec.account_id;
        item["user_id"] = rec.user_id;
        item["plan_type"] = rec.plan_type;
        item["auth_mode"] = rec.auth_mode;
        item["added_at"] = rec.added_at;
        item["last_switched_at"] = rec.last_switched_at;
        arr.as_array().push_back(std::move(item));
    }
    root["accounts"] = std::move(arr);

    return write_file_secure(index_path(), root.dump(2) + "\n", error);
}

std::optional<AccountRecord> AccountStore::find_by_id(const std::string& id) const {
    for (const auto& a : accounts_) {
        if (a.id == id) return a;
    }
    return std::nullopt;
}

std::string AccountStore::active_account_id() const {
    for (const auto& a : accounts_) {
        if (a.is_active) return a.id;
    }
    return {};
}

std::optional<std::string> AccountStore::add_or_update_from_auth_json(
    const Json& auth_json,
    const std::string& preferred_alias,
    std::string* error,
    bool* was_updated) {
    if (was_updated) *was_updated = false;
    if (!ensure_vault_dir(error)) return std::nullopt;

    auto creds = parse_auth_json(auth_json, error);
    if (!creds) return std::nullopt;

    auto claims = extract_codex_jwt_claims(creds->id_token, creds->access_token);
    std::string email = claims.email;
    std::string account_id = !creds->account_id.empty() ? creds->account_id : claims.account_id;
    if (creds->account_id.empty() && !account_id.empty()) {
        creds->account_id = account_id;
    }

    int idx = find_matching_index(*creds, email);
    std::string clean_alias = trim_copy(preferred_alias);

    if (idx >= 0) {
        auto& rec = accounts_[static_cast<size_t>(idx)];
        if (!clean_alias.empty()) rec.alias = clean_alias;
        if (!email.empty()) rec.email = email;
        if (!account_id.empty()) rec.account_id = account_id;
        if (!claims.user_id.empty()) rec.user_id = claims.user_id;
        if (!claims.plan_type.empty()) rec.plan_type = claims.plan_type;
        rec.auth_mode = creds->auth_mode;
        rec.token_exp = claims.exp;
        rec.creds = std::move(*creds);

        if (!write_file_secure(account_auth_path(rec.id), rec.creds.raw_json.dump(2) + "\n", error)) {
            return std::nullopt;
        }
        if (!save_index(error)) return std::nullopt;
        sync_active_flags_from_disk(false);
        if (was_updated) *was_updated = true;
        return rec.id;
    }

    AccountRecord rec;
    rec.id = "acc_" + random_hex(6);
    rec.email = email;
    rec.account_id = account_id;
    rec.user_id = claims.user_id;
    rec.plan_type = !claims.plan_type.empty() ? claims.plan_type
                                              : (creds->is_api_key_mode() ? "api" : "");
    rec.auth_mode = creds->auth_mode;
    rec.alias = !clean_alias.empty()
                    ? clean_alias
                    : derive_default_alias(rec.email, rec.account_id, rec.auth_mode, accounts_.size() + 1);
    rec.added_at = now_iso8601_utc();
    rec.token_exp = claims.exp;
    rec.creds = std::move(*creds);

    if (!write_file_secure(account_auth_path(rec.id), rec.creds.raw_json.dump(2) + "\n", error)) {
        return std::nullopt;
    }

    std::string new_id = rec.id;
    accounts_.push_back(std::move(rec));
    if (!save_index(error)) return std::nullopt;
    sync_active_flags_from_disk(false);
    return new_id;
}

std::optional<std::string> AccountStore::import_from_file(
    const std::string& path,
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
    return add_or_update_from_auth_json(*j, preferred_alias, error, was_updated);
}

std::optional<std::string> AccountStore::import_current_active(
    const std::string& preferred_alias,
    std::string* error,
    bool* was_updated) {
    return import_from_file(active_auth_path().string(), preferred_alias, error, was_updated);
}

std::optional<std::string> AccountStore::add_manual(
    const std::string& alias,
    const std::string& input_or_access_token,
    const std::string& refresh_token,
    const std::string& account_id,
    std::string* error,
    bool* was_updated) {
    std::string trimmed = trim_copy(input_or_access_token);
    if (trimmed.empty()) {
        if (error) *error = "Token 或 auth.json 内容不能为空";
        return std::nullopt;
    }

    // If user pasted a full JSON object
    if (trimmed.front() == '{') {
        std::string parse_err;
        auto j = Json::parse(trimmed, &parse_err);
        if (!j) {
            if (error) *error = "JSON 格式无效: " + parse_err;
            return std::nullopt;
        }
        return add_or_update_from_auth_json(*j, alias, error, was_updated);
    }

    // If user pasted an API key (sk-...)
    if (trimmed.rfind("sk-", 0) == 0 && refresh_token.empty()) {
        Json root = Json::object();
        root["auth_mode"] = "apikey";
        root["OPENAI_API_KEY"] = trimmed;
        root["tokens"] = nullptr;
        root["last_refresh"] = now_iso8601_utc();
        return add_or_update_from_auth_json(root, alias, error, was_updated);
    }

    // Otherwise treat as OAuth access_token
    auto claims = extract_codex_jwt_claims("", trimmed);
    std::string acct = trim_copy(account_id);
    if (acct.empty()) acct = claims.account_id;

    Json auth_j = build_auth_json(trimmed, trim_copy(refresh_token), "", acct);
    return add_or_update_from_auth_json(auth_j, alias, error, was_updated);
}

bool AccountStore::switch_to_account(const std::string& id, std::string* error) {
    auto it = std::find_if(accounts_.begin(), accounts_.end(),
                           [&](const AccountRecord& a) { return a.id == id; });
    if (it == accounts_.end()) {
        if (error) *error = "未找到目标账号";
        return false;
    }

    if (!ensure_vault_dir(error)) return false;

    // Preserve any fresh tokens from the currently active ~/.codex/auth.json before overwriting
    sync_active_flags_from_disk(true);

    // Backup existing ~/.codex/auth.json safely
    std::error_code ec;
    if (std::filesystem::exists(active_auth_path(), ec)) {
        std::ifstream ifs(active_auth_path());
        if (ifs.is_open()) {
            std::ostringstream oss;
            oss << ifs.rdbuf();
            std::string existing_content = oss.str();
            if (!existing_content.empty()) {
                auto init_bak = vault_dir() / "initial_backup.auth.json";
                if (!std::filesystem::exists(init_bak, ec)) {
                    write_file_secure(init_bak, existing_content, nullptr);
                }
                write_file_secure(vault_dir() / "last_backup.auth.json", existing_content, nullptr);
            }
        }
    }

    // Atomically write target account credentials to ~/.codex/auth.json
    std::string payload = it->creds.raw_json.dump(2) + "\n";
    if (!write_file_secure(active_auth_path(), payload, error)) {
        return false;
    }

    for (auto& a : accounts_) {
        a.is_active = (a.id == id);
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
    std::error_code ec;
    std::filesystem::remove(account_auth_path(id), ec);
    accounts_.erase(it);
    return save_index(error);
}

bool AccountStore::update_account_tokens(const std::string& id,
                                         const std::string& new_access_token,
                                         const std::string& new_refresh_token,
                                         const std::string& new_id_token,
                                         std::string* error) {
    for (auto& rec : accounts_) {
        if (rec.id != id) continue;

        if (!new_access_token.empty()) rec.creds.access_token = new_access_token;
        if (!new_refresh_token.empty()) rec.creds.refresh_token = new_refresh_token;
        if (!new_id_token.empty()) rec.creds.id_token = new_id_token;
        rec.creds.last_refresh = now_iso8601_utc();

        // Update preserved raw_json in place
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

        auto claims = extract_codex_jwt_claims(rec.creds.id_token, rec.creds.access_token);
        if (!claims.email.empty()) rec.email = claims.email;
        if (!claims.plan_type.empty()) rec.plan_type = claims.plan_type;
        if (!claims.user_id.empty()) rec.user_id = claims.user_id;
        if (claims.exp > 0) rec.token_exp = claims.exp;

        std::string payload = rec.creds.raw_json.dump(2) + "\n";
        if (!write_file_secure(account_auth_path(rec.id), payload, error)) {
            return false;
        }
        // If this account is currently active, keep ~/.codex/auth.json in sync!
        if (rec.is_active) {
            write_file_secure(active_auth_path(), payload, nullptr);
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
                                           const std::string& account_id) {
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
        break;
    }
    if (changed) {
        save_index(nullptr);
    }
    return changed;
}

} // namespace codex
