#pragma once

#include "json.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace codex {

struct AuthCredentials {
    std::string auth_mode;       // "chatgpt", "apikey", etc.
    std::string api_key;         // OPENAI_API_KEY if set
    std::string id_token;
    std::string access_token;
    std::string refresh_token;
    std::string account_id;
    std::string login_owner_id;
    std::string oauth_issuer;    // e.g. https://auth.openai.com
    std::string oauth_client_id; // e.g. app_EMoamEEZ73f0CkXaXp7hrann
    std::string last_refresh;
    Json raw_json;               // Full original auth.json preserved verbatim

    bool is_api_key_mode() const {
        return access_token.empty() && refresh_token.empty() && !api_key.empty();
    }
    bool has_oauth_tokens() const {
        return !access_token.empty() || !refresh_token.empty();
    }
};

struct AccountRecord {
    std::string id;              // Stable local vault ID
    std::string alias;           // User-editable display label
    std::string email;
    std::string account_id;      // ChatGPT-Account-Id
    std::string user_id;
    std::string plan_type;       // plus / pro / team / enterprise / free / api
    std::string auth_mode;
    std::string added_at;
    std::string last_switched_at;
    int64_t token_exp = 0;       // Access token JWT expiration (Unix seconds)
    bool is_active = false;      // Matches current ~/.codex/auth.json
    AuthCredentials creds;
};

class AccountStore {
public:
    explicit AccountStore(std::filesystem::path codex_home = {});

    static std::filesystem::path default_codex_home();
    static std::string expand_tilde(const std::string& path);

    const std::filesystem::path& codex_home() const { return codex_home_; }
    std::filesystem::path active_auth_path() const { return codex_home_ / "auth.json"; }
    std::filesystem::path vault_dir() const { return codex_home_ / "monitor_accounts"; }
    std::filesystem::path index_path() const { return vault_dir() / "accounts.json"; }
    std::filesystem::path account_auth_path(const std::string& id) const {
        return vault_dir() / (id + ".auth.json");
    }

    // Parse Codex auth.json into structured credentials + JWT metadata
    static std::optional<AuthCredentials> parse_auth_json(const Json& j, std::string* error = nullptr);
    static Json build_auth_json(const std::string& access_token,
                                const std::string& refresh_token,
                                const std::string& id_token,
                                const std::string& account_id,
                                const std::string& issuer = "https://auth.openai.com",
                                const std::string& client_id = "app_EMoamEEZ73f0CkXaXp7hrann");

    // Load vault + auto-discover & sync ~/.codex/auth.json
    bool load_and_sync(std::string* error = nullptr);
    bool save_index(std::string* error = nullptr) const;

    const std::vector<AccountRecord>& accounts() const { return accounts_; }
    std::optional<AccountRecord> find_by_id(const std::string& id) const;
    std::string active_account_id() const;

    // Add / Import / Update
    std::optional<std::string> add_or_update_from_auth_json(
        const Json& auth_json,
        const std::string& preferred_alias,
        std::string* error = nullptr,
        bool* was_updated = nullptr);

    std::optional<std::string> import_from_file(
        const std::string& path,
        const std::string& preferred_alias,
        std::string* error = nullptr,
        bool* was_updated = nullptr);

    std::optional<std::string> import_current_active(
        const std::string& preferred_alias,
        std::string* error = nullptr,
        bool* was_updated = nullptr);

    std::optional<std::string> add_manual(
        const std::string& alias,
        const std::string& input_or_access_token,
        const std::string& refresh_token,
        const std::string& account_id,
        std::string* error = nullptr,
        bool* was_updated = nullptr);

    // One-key account switch: atomically writes ~/.codex/auth.json
    bool switch_to_account(const std::string& id, std::string* error = nullptr);

    // Account mutations
    bool rename_account(const std::string& id, const std::string& new_alias, std::string* error = nullptr);
    bool remove_account(const std::string& id, std::string* error = nullptr);

    // Persist refreshed OAuth tokens (and update active ~/.codex/auth.json if active)
    bool update_account_tokens(const std::string& id,
                               const std::string& new_access_token,
                               const std::string& new_refresh_token,
                               const std::string& new_id_token,
                               std::string* error = nullptr);

    // Persist discovered metadata from wham/usage (email, plan_type, user_id, account_id)
    bool update_account_metadata(const std::string& id,
                                 const std::string& email,
                                 const std::string& plan_type,
                                 const std::string& user_id,
                                 const std::string& account_id);

    // Re-check ~/.codex/auth.json in case Codex CLI/Desktop changed it externally
    bool refresh_active_status();

private:
    std::filesystem::path codex_home_;
    std::vector<AccountRecord> accounts_;

    bool ensure_vault_dir(std::string* error) const;
    static bool write_file_secure(const std::filesystem::path& path,
                                  const std::string& content,
                                  std::string* error);
    static std::optional<Json> read_json_file(const std::filesystem::path& path,
                                              std::string* error);

    int find_matching_index(const AuthCredentials& creds, const std::string& email) const;
    void sync_active_flags_from_disk(bool sync_back_tokens);
    static std::string derive_default_alias(const std::string& email,
                                            const std::string& account_id,
                                            const std::string& auth_mode,
                                            size_t ordinal);
};

} // namespace codex
