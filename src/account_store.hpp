#pragma once

#include "json.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace codex {

enum class Provider {
    Codex,
    Gemini,
    Antigravity
};

std::string provider_to_string(Provider p);
std::string provider_display_name(Provider p);
std::string provider_short_tag(Provider p);
std::optional<Provider> provider_from_string(std::string_view s);

struct StorePaths {
    std::filesystem::path codex_home;
    std::filesystem::path gemini_home;
    std::filesystem::path antigravity_auth_file;
    std::filesystem::path vault_dir;
};

struct UiSettings {
    std::string active_tab = "all";        // "all" | "codex" | "gemini" | "antigravity"
    std::string sort_mode = "default";     // "default" | "active_first" | "primary_desc" | "secondary_desc"
    bool collapsed_codex = false;
    bool collapsed_gemini = false;
    bool collapsed_antigravity = false;
    int refresh_interval_sec = 60;
    bool auto_refresh_enabled = true;
};

struct AuthCredentials {
    Provider provider = Provider::Codex;
    std::string auth_mode;         // "chatgpt", "google_oauth", "apikey", etc.
    std::string api_key;           // OPENAI_API_KEY / GEMINI_API_KEY if set
    std::string id_token;
    std::string access_token;
    std::string refresh_token;
    std::string account_id;        // Codex ChatGPT-Account-Id
    std::string project_id;        // Google Cloud / cloudaicompanionProject ID
    std::string login_owner_id;
    std::string oauth_issuer;      // e.g. https://auth.openai.com or https://oauth2.googleapis.com
    std::string oauth_client_id;
    std::string oauth_client_secret;
    std::string scope;
    std::string last_refresh;
    int64_t expiry_unix = 0;       // Token expiration in Unix seconds
    Json raw_json;                 // Full original credential JSON preserved verbatim

    bool is_api_key_mode() const {
        return access_token.empty() && refresh_token.empty() && !api_key.empty();
    }
    bool is_local_cli_mode() const {
        return auth_mode == "local_cli";
    }
    bool has_oauth_tokens() const {
        return !access_token.empty() || !refresh_token.empty();
    }
};

struct AccountRecord {
    std::string id;                // Stable local vault ID
    Provider provider = Provider::Codex;
    std::string alias;             // User-editable display label
    std::string email;
    std::string account_id;        // Codex ChatGPT-Account-Id or Google sub
    std::string project_id;        // Google Cloud / Code Assist project ID
    std::string user_id;
    std::string plan_type;         // plus / pro / team / ultra / free / api
    std::string auth_mode;
    std::string added_at;
    std::string last_switched_at;
    int64_t token_exp = 0;         // Access token expiration (Unix seconds)
    bool is_active = false;        // Matches active credential file for this provider
    AuthCredentials creds;
};

class AccountStore {
public:
    explicit AccountStore(StorePaths paths = {});

    static std::filesystem::path default_codex_home();
    static std::filesystem::path default_gemini_home();
    static std::filesystem::path default_antigravity_auth_file(const std::filesystem::path& gemini_home);
    static std::string expand_tilde(const std::string& path);

    const std::filesystem::path& codex_home() const { return paths_.codex_home; }
    const std::filesystem::path& gemini_home() const { return paths_.gemini_home; }
    std::filesystem::path active_auth_path(Provider p = Provider::Codex) const;
    std::filesystem::path vault_dir() const { return paths_.vault_dir; }
    std::filesystem::path index_path() const { return paths_.vault_dir / "accounts.json"; }
    std::filesystem::path settings_path() const { return paths_.vault_dir / "settings.json"; }
    std::filesystem::path account_auth_path(const std::string& id) const {
        return paths_.vault_dir / (id + ".auth.json");
    }

    UiSettings load_ui_settings() const;
    bool save_ui_settings(const UiSettings& settings, std::string* error = nullptr) const;

    // Parse credential JSON for a specific provider
    static std::optional<AuthCredentials> parse_auth_json(
        const Json& j, Provider provider, std::string* error = nullptr);

    // Build provider-canonical credential JSONs
    static Json build_auth_json(const std::string& access_token,
                                const std::string& refresh_token,
                                const std::string& id_token,
                                const std::string& account_id,
                                const std::string& issuer = "https://auth.openai.com",
                                const std::string& client_id = "app_EMoamEEZ73f0CkXaXp7hrann");

    static Json build_google_oauth_json(const std::string& access_token,
                                        const std::string& refresh_token,
                                        const std::string& id_token,
                                        int64_t expiry_unix,
                                        const std::string& scope = "",
                                        const std::string& project_id = "",
                                        const std::string& client_id = "",
                                        const std::string& client_secret = "");

    // Load vault + auto-discover & sync Codex, Gemini CLI, and Antigravity active credentials
    bool load_and_sync(std::string* error = nullptr);
    bool save_index(std::string* error = nullptr) const;

    const std::vector<AccountRecord>& accounts() const { return accounts_; }
    std::optional<AccountRecord> find_by_id(const std::string& id) const;
    std::string active_account_id(Provider p = Provider::Codex) const;

    // Add / Import / Update
    std::optional<std::string> add_or_update_from_auth_json(
        const Json& auth_json,
        Provider provider,
        const std::string& preferred_alias,
        std::string* error = nullptr,
        bool* was_updated = nullptr);

    std::optional<std::string> import_from_file(
        const std::string& path,
        Provider provider,
        const std::string& preferred_alias,
        std::string* error = nullptr,
        bool* was_updated = nullptr);

    std::optional<std::string> import_current_active(
        Provider provider,
        const std::string& preferred_alias,
        std::string* error = nullptr,
        bool* was_updated = nullptr);

    std::optional<std::string> add_manual(
        Provider provider,
        const std::string& alias,
        const std::string& input_or_access_token,
        const std::string& refresh_token,
        const std::string& account_or_project_id,
        std::string* error = nullptr,
        bool* was_updated = nullptr);

    // One-key account switch: atomically writes provider's active credential file
    bool switch_to_account(const std::string& id, std::string* error = nullptr);

    // Account mutations
    bool rename_account(const std::string& id, const std::string& new_alias, std::string* error = nullptr);
    bool remove_account(const std::string& id, std::string* error = nullptr);

    // Persist refreshed OAuth tokens (and update active file if active)
    bool update_account_tokens(const std::string& id,
                               const std::string& new_access_token,
                               const std::string& new_refresh_token,
                               const std::string& new_id_token,
                               int64_t new_expiry_unix = 0,
                               std::string* error = nullptr);

    // Persist discovered metadata from usage API
    bool update_account_metadata(const std::string& id,
                                 const std::string& email,
                                 const std::string& plan_type,
                                 const std::string& user_id,
                                 const std::string& account_id,
                                 const std::string& project_id = "");

    bool refresh_active_status();

private:
    StorePaths paths_;
    std::vector<AccountRecord> accounts_;
    std::vector<std::string> dismissed_keys_;

    static std::vector<std::string> discovery_keys_for(
        Provider provider, const AuthCredentials& creds, const std::string& email);
    bool is_dismissed(const std::vector<std::string>& keys) const;
    void add_dismissed_keys(const std::vector<std::string>& keys);
    void clear_dismissed_keys(const std::vector<std::string>& keys);

    bool ensure_vault_dir(std::string* error) const;
    static bool write_file_secure(const std::filesystem::path& path,
                                  const std::string& content,
                                  std::string* error);
    static std::optional<Json> read_json_file(const std::filesystem::path& path,
                                              std::string* error);

    int find_matching_index(Provider provider, const AuthCredentials& creds, const std::string& email) const;
    void discover_provider_active(Provider provider);
    void sync_active_flags_from_disk(bool sync_back_tokens);
    void sync_provider_active_flag(Provider provider, bool sync_back_tokens);
    std::string read_gemini_active_email() const;
    void write_gemini_active_email(const std::string& email) const;

    static std::string derive_default_alias(Provider provider,
                                            const std::string& email,
                                            const std::string& account_id,
                                            const std::string& auth_mode,
                                            size_t ordinal);
};

} // namespace codex
