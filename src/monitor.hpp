#pragma once

#include "account_store.hpp"
#include "codex_api.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace codex {

enum class FetchState {
    Idle,
    Loading,
    Ok,
    ApiKeyMode,
    AuthExpired,
    Error
};

struct MonitoredAccount {
    AccountRecord record;
    UsageSnapshot usage;
    FetchState fetch_state = FetchState::Idle;
    std::string last_error;
    bool refreshing = false;

    double primary_remaining() const;
    double secondary_remaining() const;
    bool is_available() const;
};

class QuotaMonitor {
public:
    explicit QuotaMonitor(StorePaths paths = {}, bool demo_mode = false);
    ~QuotaMonitor();

    QuotaMonitor(const QuotaMonitor&) = delete;
    QuotaMonitor& operator=(const QuotaMonitor&) = delete;

    bool init(std::string* error = nullptr);
    void start_workers(int num_workers = 4);
    void stop_workers();

    bool is_demo_mode() const { return demo_mode_; }
    std::filesystem::path codex_home() const;
    std::filesystem::path gemini_home() const;
    std::filesystem::path active_auth_path(Provider p = Provider::Codex) const;
    std::filesystem::path vault_dir() const;

    UiSettings load_ui_settings() const;
    bool save_ui_settings(const UiSettings& settings) const;

    // Thread-safe snapshot of all monitored accounts
    std::vector<MonitoredAccount> snapshot_accounts() const;
    bool any_refreshing() const;

    // Trigger async refreshes
    void refresh_all();
    void refresh_provider(Provider p);
    void refresh_account(const std::string& id);
    void force_refresh_token(const std::string& id);

    // Synchronous refresh (for CLI --status mode)
    void refresh_all_sync(std::optional<Provider> provider_filter = std::nullopt);

    // Account actions (thread-safe)
    bool switch_to_account(const std::string& id, std::string* message = nullptr);
    std::optional<std::string> switch_to_best_account(
        std::optional<Provider> provider_filter = std::nullopt,
        std::string* message = nullptr);
    bool rename_account(const std::string& id, const std::string& alias, std::string* error = nullptr);
    bool remove_account(const std::string& id, std::string* error = nullptr);

    std::optional<std::string> add_from_auth_json(const Json& auth_json,
                                                  Provider provider,
                                                  const std::string& alias,
                                                  std::string* message = nullptr);
    std::optional<std::string> import_from_file(const std::string& path,
                                                Provider provider,
                                                const std::string& alias,
                                                std::string* message = nullptr);
    std::optional<std::string> import_current_active(Provider provider,
                                                     const std::string& alias,
                                                     std::string* message = nullptr);
    std::optional<std::string> add_manual(Provider provider,
                                          const std::string& alias,
                                          const std::string& token_or_json,
                                          const std::string& refresh_token,
                                          const std::string& account_or_project_id,
                                          std::string* message = nullptr);

    void sync_external_active_change();

private:
    enum class JobKind {
        FetchUsage,
        ForceTokenRefresh
    };
    struct Job {
        std::string account_id;
        JobKind kind = JobKind::FetchUsage;
    };

    bool demo_mode_ = false;
    mutable std::mutex mu_;
    AccountStore store_;
    std::vector<MonitoredAccount> demo_accounts_;
    std::unordered_map<std::string, UsageSnapshot> usage_map_;
    std::unordered_map<std::string, FetchState> state_map_;
    std::unordered_map<std::string, std::string> error_map_;
    std::unordered_map<std::string, bool> refreshing_map_;

    std::mutex q_mu_;
    std::condition_variable q_cv_;
    std::deque<Job> queue_;
    std::atomic<bool> stop_{false};
    std::vector<std::thread> workers_;

    void populate_demo_data();
    void enqueue_job(const std::string& id, JobKind kind);
    void worker_loop();
    void execute_job(const Job& job);
};

} // namespace codex
