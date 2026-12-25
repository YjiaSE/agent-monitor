#include "monitor.hpp"
#include "crypto.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace codex {

double MonitoredAccount::primary_remaining() const {
    if (!usage.valid || !usage.has_rate_limit) return -1.0;
    if (!usage.primary_window.present) {
        return usage.limit_reached ? 0.0 : 100.0;
    }
    return usage.primary_window.remaining_percent();
}

double MonitoredAccount::secondary_remaining() const {
    if (!usage.valid || !usage.has_rate_limit) return -1.0;
    if (!usage.secondary_window.present) {
        return -1.0;
    }
    return usage.secondary_window.remaining_percent();
}

bool MonitoredAccount::is_available() const {
    if (fetch_state == FetchState::AuthExpired || fetch_state == FetchState::Error) return false;
    if (usage.valid && usage.has_rate_limit) {
        if (!usage.allowed || usage.limit_reached) return false;
    }
    return true;
}

QuotaMonitor::QuotaMonitor(StorePaths paths, bool demo_mode)
    : demo_mode_(demo_mode), store_(std::move(paths)) {}

QuotaMonitor::~QuotaMonitor() {
    stop_workers();
}

std::filesystem::path QuotaMonitor::codex_home() const {
    std::lock_guard<std::mutex> lock(mu_);
    return store_.codex_home();
}

std::filesystem::path QuotaMonitor::gemini_home() const {
    std::lock_guard<std::mutex> lock(mu_);
    return store_.gemini_home();
}

std::filesystem::path QuotaMonitor::active_auth_path(Provider p) const {
    std::lock_guard<std::mutex> lock(mu_);
    return store_.active_auth_path(p);
}

std::filesystem::path QuotaMonitor::vault_dir() const {
    std::lock_guard<std::mutex> lock(mu_);
    return store_.vault_dir();
}

UiSettings QuotaMonitor::load_ui_settings() const {
    std::lock_guard<std::mutex> lock(mu_);
    if (demo_mode_) return UiSettings{};
    return store_.load_ui_settings();
}

bool QuotaMonitor::save_ui_settings(const UiSettings& settings) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (demo_mode_) return true;
    return store_.save_ui_settings(settings, nullptr);
}

void QuotaMonitor::populate_demo_data() {
    demo_accounts_.clear();
    int64_t now = now_unix_seconds();

    auto make_win = [&](const std::string& label, double used_pct, int64_t win_sec, int64_t reset_in) {
        RateWindow w;
        w.present = true;
        w.label = label;
        w.used_percent = used_pct;
        w.limit_window_seconds = win_sec;
        w.reset_after_seconds = reset_in;
        w.reset_at = now + reset_in;
        return w;
    };

    auto make_extra = [&](const std::string& id, const std::string& title,
                          double used_pct, int64_t win_sec, int64_t reset_in) {
        AdditionalLimit al;
        al.id = id;
        al.title = title;
        al.primary_window = make_win(title, used_pct, win_sec, reset_in);
        al.limit_reached = (used_pct >= 99.9);
        al.allowed = !al.limit_reached;
        return al;
    };

    // --- CODEX DEMO ACCOUNTS ---
    {
        MonitoredAccount ma;
        ma.record.id = "demo_cdx_1";
        ma.record.provider = Provider::Codex;
        ma.record.alias = "Codex 主号 Pro";
        ma.record.email = "alex.dev@example.com";
        ma.record.account_id = "org_codex_pro_01";
        ma.record.plan_type = "pro";
        ma.record.auth_mode = "chatgpt";
        ma.record.token_exp = now + 86400 * 6;
        ma.record.is_active = true;
        ma.fetch_state = FetchState::Ok;
        ma.usage.valid = true;
        ma.usage.provider = Provider::Codex;
        ma.usage.email = ma.record.email;
        ma.usage.plan_type = "pro";
        ma.usage.account_id = ma.record.account_id;
        ma.usage.fetched_at = now;
        ma.usage.has_rate_limit = true;
        ma.usage.primary_window = make_win("5小时窗口 (5h)", 22.0, 18000, 9840);
        ma.usage.secondary_window = make_win("每周窗口 (7d)", 18.0, 604800, 412000);
        ma.usage.has_code_review = true;
        ma.usage.code_review_primary = make_win("代码审查限额", 12.0, 604800, 266400);
        ma.usage.additional_limits.push_back(make_extra("codex-spark", "Codex Spark", 35.0, 18000, 11200));
        ma.usage.credits = CreditStatus{true, true, false, false, "42.50"};
        demo_accounts_.push_back(std::move(ma));
    }
    {
        MonitoredAccount ma;
        ma.record.id = "demo_cdx_2";
        ma.record.provider = Provider::Codex;
        ma.record.alias = "Codex 公司 Team";
        ma.record.email = "alex@acme-corp.io";
        ma.record.account_id = "org_codex_team_02";
        ma.record.plan_type = "team";
        ma.record.auth_mode = "chatgpt";
        ma.record.token_exp = now + 86400 * 5;
        ma.record.is_active = false;
        ma.fetch_state = FetchState::Ok;
        ma.usage.valid = true;
        ma.usage.provider = Provider::Codex;
        ma.usage.email = ma.record.email;
        ma.usage.plan_type = "team";
        ma.usage.account_id = ma.record.account_id;
        ma.usage.fetched_at = now;
        ma.usage.has_rate_limit = true;
        ma.usage.primary_window = make_win("5小时窗口 (5h)", 8.0, 18000, 15200);
        ma.usage.secondary_window = make_win("每周窗口 (7d)", 9.0, 604800, 520000);
        demo_accounts_.push_back(std::move(ma));
    }
    {
        MonitoredAccount ma;
        ma.record.id = "demo_cdx_3";
        ma.record.provider = Provider::Codex;
        ma.record.alias = "Codex 备用 Plus";
        ma.record.email = "backup@example.com";
        ma.record.account_id = "org_codex_plus_03";
        ma.record.plan_type = "plus";
        ma.record.auth_mode = "chatgpt";
        ma.record.token_exp = now + 86400 * 4;
        ma.record.is_active = false;
        ma.fetch_state = FetchState::Ok;
        ma.usage.valid = true;
        ma.usage.provider = Provider::Codex;
        ma.usage.email = ma.record.email;
        ma.usage.plan_type = "plus";
        ma.usage.account_id = ma.record.account_id;
        ma.usage.fetched_at = now;
        ma.usage.has_rate_limit = true;
        ma.usage.allowed = false;
        ma.usage.limit_reached = true;
        ma.usage.primary_window = make_win("5小时窗口 (5h)", 100.0, 18000, 1980);
        ma.usage.secondary_window = make_win("每周窗口 (7d)", 87.0, 604800, 84000);
        demo_accounts_.push_back(std::move(ma));
    }

    // --- GEMINI CLI DEMO ACCOUNTS ---
    {
        MonitoredAccount ma;
        ma.record.id = "demo_gem_1";
        ma.record.provider = Provider::Gemini;
        ma.record.alias = "Gemini 个人 Pro";
        ma.record.email = "yij.dev@gmail.com";
        ma.record.project_id = "gen-lang-client-018492";
        ma.record.plan_type = "pro";
        ma.record.auth_mode = "google_oauth";
        ma.record.token_exp = now + 3100;
        ma.record.is_active = true;
        ma.fetch_state = FetchState::Ok;
        ma.usage.valid = true;
        ma.usage.provider = Provider::Gemini;
        ma.usage.email = ma.record.email;
        ma.usage.project_id = ma.record.project_id;
        ma.usage.plan_type = "pro";
        ma.usage.fetched_at = now;
        ma.usage.has_rate_limit = true;
        ma.usage.primary_window = make_win("Pro 模型配额", 14.0, 86400, 34200);
        ma.usage.secondary_window = make_win("Flash 模型配额", 5.0, 86400, 34200);
        ma.usage.additional_limits.push_back(make_extra("gemini-2.5-pro", "gemini-2.5-pro", 14.0, 86400, 34200));
        ma.usage.additional_limits.push_back(make_extra("gemini-2.5-flash", "gemini-2.5-flash", 5.0, 86400, 34200));
        ma.usage.additional_limits.push_back(make_extra("gemini-2.5-flash-lite", "gemini-2.5-flash-lite", 2.0, 86400, 34200));
        demo_accounts_.push_back(std::move(ma));
    }
    {
        MonitoredAccount ma;
        ma.record.id = "demo_gem_2";
        ma.record.provider = Provider::Gemini;
        ma.record.alias = "Gemini 备用 Free";
        ma.record.email = "side.project@gmail.com";
        ma.record.project_id = "side-cli-proj-4410";
        ma.record.plan_type = "free";
        ma.record.auth_mode = "google_oauth";
        ma.record.token_exp = now + 2400;
        ma.record.is_active = false;
        ma.fetch_state = FetchState::Ok;
        ma.usage.valid = true;
        ma.usage.provider = Provider::Gemini;
        ma.usage.email = ma.record.email;
        ma.usage.project_id = ma.record.project_id;
        ma.usage.plan_type = "free";
        ma.usage.fetched_at = now;
        ma.usage.has_rate_limit = true;
        ma.usage.primary_window = make_win("Pro 模型配额", 56.0, 86400, 19400);
        ma.usage.secondary_window = make_win("Flash 模型配额", 28.0, 86400, 19400);
        ma.usage.additional_limits.push_back(make_extra("gemini-2.5-pro", "gemini-2.5-pro", 56.0, 86400, 19400));
        ma.usage.additional_limits.push_back(make_extra("gemini-2.5-flash", "gemini-2.5-flash", 28.0, 86400, 19400));
        demo_accounts_.push_back(std::move(ma));
    }

    // --- ANTIGRAVITY DEMO ACCOUNTS ---
    {
        MonitoredAccount ma;
        ma.record.id = "demo_agy_1";
        ma.record.provider = Provider::Antigravity;
        ma.record.alias = "AGY 主号 Ultra";
        ma.record.email = "yij.dev@gmail.com";
        ma.record.project_id = "antigravity-ultra-prod";
        ma.record.plan_type = "ultra";
        ma.record.auth_mode = "google_oauth";
        ma.record.token_exp = now + 3500;
        ma.record.is_active = true;
        ma.fetch_state = FetchState::Ok;
        ma.usage.valid = true;
        ma.usage.provider = Provider::Antigravity;
        ma.usage.email = ma.record.email;
        ma.usage.project_id = ma.record.project_id;
        ma.usage.plan_type = "ultra";
        ma.usage.fetched_at = now;
        ma.usage.has_rate_limit = true;
        ma.usage.primary_window = make_win("Gemini 5h 限额", 12.0, 18000, 11700);
        ma.usage.secondary_window = make_win("Gemini 周限额", 21.0, 604800, 441000);
        ma.usage.additional_limits.push_back(make_extra("neon", "Gemini 4 Neon", 12.0, 18000, 11700));
        ma.usage.additional_limits.push_back(make_extra("carbon", "Gemini 4 Carbon", 8.0, 18000, 11700));
        ma.usage.additional_limits.push_back(make_extra("hydrogen", "Gemini 4 Hydrogen", 3.0, 18000, 11700));
        ma.usage.additional_limits.push_back(make_extra("3p-5h", "Claude / GPT · 5h", 34.0, 18000, 8200));
        demo_accounts_.push_back(std::move(ma));
    }
    {
        MonitoredAccount ma;
        ma.record.id = "demo_agy_2";
        ma.record.provider = Provider::Antigravity;
        ma.record.alias = "AGY 团队 Team";
        ma.record.email = "alex@acme-corp.io";
        ma.record.project_id = "acme-antigravity-team";
        ma.record.plan_type = "team";
        ma.record.auth_mode = "google_oauth";
        ma.record.token_exp = now + 3300;
        ma.record.is_active = false;
        ma.fetch_state = FetchState::Ok;
        ma.usage.valid = true;
        ma.usage.provider = Provider::Antigravity;
        ma.usage.email = ma.record.email;
        ma.usage.project_id = ma.record.project_id;
        ma.usage.plan_type = "team";
        ma.usage.fetched_at = now;
        ma.usage.has_rate_limit = true;
        ma.usage.primary_window = make_win("Gemini 5h 限额", 4.0, 18000, 16500);
        ma.usage.secondary_window = make_win("Gemini 周限额", 6.0, 604800, 560000);
        ma.usage.additional_limits.push_back(make_extra("neon", "Gemini 4 Neon", 4.0, 18000, 16500));
        ma.usage.additional_limits.push_back(make_extra("3p-5h", "Claude / GPT · 5h", 10.0, 18000, 16500));
        demo_accounts_.push_back(std::move(ma));
    }
    {
        MonitoredAccount ma;
        ma.record.id = "demo_agy_3";
        ma.record.provider = Provider::Antigravity;
        ma.record.alias = "AGY 备用号 (过期)";
        ma.record.email = "expired.agy@gmail.com";
        ma.record.plan_type = "pro";
        ma.record.auth_mode = "google_oauth";
        ma.record.is_active = false;
        ma.fetch_state = FetchState::AuthExpired;
        ma.last_error = "HTTP 401: Google OAuth 凭证已过期，请按 [t] 刷新或按 [a] 重新登录";
        demo_accounts_.push_back(std::move(ma));
    }
}

bool QuotaMonitor::init(std::string* error) {
    std::lock_guard<std::mutex> lock(mu_);
    if (demo_mode_) {
        populate_demo_data();
        return true;
    }
    return store_.load_and_sync(error);
}

void QuotaMonitor::start_workers(int num_workers) {
    if (demo_mode_) return;
    CodexApi::set_abort_flag(false);
    stop_.store(false);
    int n = std::max(1, std::min(num_workers, 8));
    for (int i = 0; i < n; ++i) {
        workers_.emplace_back([this]() { worker_loop(); });
    }
}

void QuotaMonitor::stop_workers() {
    stop_.store(true);
    CodexApi::set_abort_flag(true);
    q_cv_.notify_all();
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    workers_.clear();
}

std::vector<MonitoredAccount> QuotaMonitor::snapshot_accounts() const {
    std::lock_guard<std::mutex> lock(mu_);
    if (demo_mode_) {
        return demo_accounts_;
    }

    std::vector<MonitoredAccount> result;
    const auto& recs = store_.accounts();
    result.reserve(recs.size());
    for (const auto& rec : recs) {
        MonitoredAccount ma;
        ma.record = rec;
        if (auto it = usage_map_.find(rec.id); it != usage_map_.end()) {
            ma.usage = it->second;
        }
        if (auto it = state_map_.find(rec.id); it != state_map_.end()) {
            ma.fetch_state = it->second;
        } else if (rec.creds.is_api_key_mode()) {
            ma.fetch_state = FetchState::ApiKeyMode;
        }
        if (auto it = error_map_.find(rec.id); it != error_map_.end()) {
            ma.last_error = it->second;
        }
        if (auto it = refreshing_map_.find(rec.id); it != refreshing_map_.end()) {
            ma.refreshing = it->second;
        }
        result.push_back(std::move(ma));
    }
    return result;
}

bool QuotaMonitor::any_refreshing() const {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& [_, flag] : refreshing_map_) {
        if (flag) return true;
    }
    return false;
}

void QuotaMonitor::enqueue_job(const std::string& id, JobKind kind) {
    if (demo_mode_) {
        std::lock_guard<std::mutex> lock(mu_);
        int64_t now = now_unix_seconds();
        for (auto& ma : demo_accounts_) {
            if (ma.record.id == id && ma.fetch_state == FetchState::Ok) {
                ma.usage.fetched_at = now;
            }
        }
        return;
    }

    {
        std::lock_guard<std::mutex> lock(mu_);
        if (refreshing_map_[id] && kind == JobKind::FetchUsage) {
            return;
        }
        refreshing_map_[id] = true;
        if (state_map_[id] == FetchState::Idle) {
            state_map_[id] = FetchState::Loading;
        }
    }
    {
        std::lock_guard<std::mutex> qlock(q_mu_);
        queue_.push_back(Job{id, kind});
    }
    q_cv_.notify_one();
}

void QuotaMonitor::refresh_all() {
    std::vector<std::string> ids;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (demo_mode_) {
            int64_t now = now_unix_seconds();
            for (auto& ma : demo_accounts_) {
                if (ma.fetch_state == FetchState::Ok) ma.usage.fetched_at = now;
            }
            return;
        }
        store_.refresh_active_status();
        for (const auto& a : store_.accounts()) {
            ids.push_back(a.id);
        }
    }
    for (const auto& id : ids) {
        enqueue_job(id, JobKind::FetchUsage);
    }
}

void QuotaMonitor::refresh_provider(Provider p) {
    std::vector<std::string> ids;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (demo_mode_) {
            int64_t now = now_unix_seconds();
            for (auto& ma : demo_accounts_) {
                if (ma.record.provider == p && ma.fetch_state == FetchState::Ok) {
                    ma.usage.fetched_at = now;
                }
            }
            return;
        }
        store_.refresh_active_status();
        for (const auto& a : store_.accounts()) {
            if (a.provider == p) ids.push_back(a.id);
        }
    }
    for (const auto& id : ids) {
        enqueue_job(id, JobKind::FetchUsage);
    }
}

void QuotaMonitor::refresh_account(const std::string& id) {
    enqueue_job(id, JobKind::FetchUsage);
}

void QuotaMonitor::force_refresh_token(const std::string& id) {
    enqueue_job(id, JobKind::ForceTokenRefresh);
}

void QuotaMonitor::refresh_all_sync(std::optional<Provider> provider_filter) {
    std::vector<std::string> ids;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (demo_mode_) return;
        for (const auto& a : store_.accounts()) {
            if (!provider_filter || a.provider == *provider_filter) {
                ids.push_back(a.id);
            }
        }
    }
    for (const auto& id : ids) {
        execute_job(Job{id, JobKind::FetchUsage});
    }
}

void QuotaMonitor::worker_loop() {
    while (true) {
        Job job;
        {
            std::unique_lock<std::mutex> qlock(q_mu_);
            q_cv_.wait(qlock, [this]() { return stop_.load() || !queue_.empty(); });
            if (stop_.load()) return;
            job = queue_.front();
            queue_.pop_front();
        }
        execute_job(job);
    }
}

void QuotaMonitor::execute_job(const Job& job) {
    std::optional<AccountRecord> rec;
    {
        std::lock_guard<std::mutex> lock(mu_);
        rec = store_.find_by_id(job.account_id);
    }
    if (!rec) {
        std::lock_guard<std::mutex> lock(mu_);
        refreshing_map_[job.account_id] = false;
        return;
    }

    if (rec->creds.is_api_key_mode()) {
        std::lock_guard<std::mutex> lock(mu_);
        state_map_[job.account_id] = FetchState::ApiKeyMode;
        error_map_[job.account_id] = "API Key 模式（按量计费，无个人订阅配额窗口）";
        refreshing_map_[job.account_id] = false;
        return;
    }

    AuthCredentials creds = rec->creds;
    int64_t now = now_unix_seconds();
    bool need_pre_refresh = !creds.is_local_cli_mode() &&
                            ((job.kind == JobKind::ForceTokenRefresh) ||
                             (creds.access_token.empty() && !creds.refresh_token.empty()) ||
                             (rec->token_exp > 0 && rec->token_exp <= now + 120 && !creds.refresh_token.empty()));

    std::string pre_refresh_error;
    if (need_pre_refresh && !creds.refresh_token.empty()) {
        auto tr = CodexApi::refresh_token(creds);
        if (tr.ok) {
            creds.access_token = tr.access_token;
            if (!tr.refresh_token.empty()) creds.refresh_token = tr.refresh_token;
            if (!tr.id_token.empty()) creds.id_token = tr.id_token;
            int64_t new_exp = (tr.expires_in > 0) ? (now_unix_seconds() + tr.expires_in) : 0;
            std::lock_guard<std::mutex> lock(mu_);
            store_.update_account_tokens(job.account_id, tr.access_token, tr.refresh_token, tr.id_token, new_exp);
        } else {
            pre_refresh_error = tr.error;
            if (job.kind == JobKind::ForceTokenRefresh) {
                std::lock_guard<std::mutex> lock(mu_);
                state_map_[job.account_id] = FetchState::AuthExpired;
                error_map_[job.account_id] = "Token 刷新失败: " + tr.error;
                refreshing_map_[job.account_id] = false;
                return;
            }
        }
    }

    UsageSnapshot snap = CodexApi::fetch_usage(creds);

    // Retry once after automatic OAuth token refresh on HTTP 401
    if (!snap.valid && snap.http_status == 401 && !creds.is_local_cli_mode() &&
        !creds.refresh_token.empty() && !need_pre_refresh) {
        auto tr = CodexApi::refresh_token(creds);
        if (tr.ok) {
            creds.access_token = tr.access_token;
            if (!tr.refresh_token.empty()) creds.refresh_token = tr.refresh_token;
            if (!tr.id_token.empty()) creds.id_token = tr.id_token;
            int64_t new_exp = (tr.expires_in > 0) ? (now_unix_seconds() + tr.expires_in) : 0;
            {
                std::lock_guard<std::mutex> lock(mu_);
                store_.update_account_tokens(job.account_id, tr.access_token, tr.refresh_token, tr.id_token, new_exp);
            }
            snap = CodexApi::fetch_usage(creds);
        } else {
            pre_refresh_error = tr.error;
        }
    }

    // Fallback to local CLI (codexbar / agy) if native Google OAuth returned 401
    if (!snap.valid && (snap.http_status == 401 || snap.http_status == 403) &&
        (creds.provider == Provider::Gemini || creds.provider == Provider::Antigravity) &&
        !creds.is_local_cli_mode()) {
        auto cli_snap = CodexApi::fetch_via_local_cli(creds.provider);
        if (cli_snap.valid) {
            snap = std::move(cli_snap);
        } else if (!pre_refresh_error.empty()) {
            snap.error = pre_refresh_error;
        }
    } else if (!snap.valid && !pre_refresh_error.empty() &&
               (snap.http_status == 401 || snap.http_status == 403)) {
        snap.error = pre_refresh_error;
    }

    std::lock_guard<std::mutex> lock(mu_);
    if (snap.valid) {
        usage_map_[job.account_id] = snap;
        state_map_[job.account_id] = FetchState::Ok;
        error_map_[job.account_id].clear();
        store_.update_account_metadata(job.account_id, snap.email, snap.plan_type,
                                       snap.user_id, snap.account_id, snap.project_id);
    } else if (snap.http_status == 401 || snap.http_status == 403) {
        state_map_[job.account_id] = FetchState::AuthExpired;
        error_map_[job.account_id] = snap.error.empty()
                                         ? ("认证失效 (HTTP " + std::to_string(snap.http_status) + ")")
                                         : snap.error;
    } else {
        state_map_[job.account_id] = FetchState::Error;
        error_map_[job.account_id] = snap.error.empty() ? "查询失败" : snap.error;
    }
    refreshing_map_[job.account_id] = false;
}

bool QuotaMonitor::switch_to_account(const std::string& id, std::string* message) {
    std::lock_guard<std::mutex> lock(mu_);
    if (demo_mode_) {
        Provider target_prov = Provider::Codex;
        bool found = false;
        std::string alias;
        for (const auto& ma : demo_accounts_) {
            if (ma.record.id == id) {
                found = true;
                target_prov = ma.record.provider;
                alias = ma.record.alias;
                break;
            }
        }
        if (!found) {
            if (message) *message = "未找到目标账号";
            return false;
        }
        for (auto& ma : demo_accounts_) {
            if (ma.record.provider == target_prov) {
                ma.record.is_active = (ma.record.id == id);
            }
        }
        if (message) {
            *message = "[演示模式] 已一键切换 " + provider_display_name(target_prov) + " 激活账号 → " + alias;
        }
        return true;
    }

    std::string err;
    auto rec = store_.find_by_id(id);
    if (!store_.switch_to_account(id, &err)) {
        if (message) *message = "切换失败: " + err;
        return false;
    }
    if (message && rec) {
        *message = "已切换 " + provider_display_name(rec->provider) + " 激活账号 → " + rec->alias +
                   " (已写入 " + store_.active_auth_path(rec->provider).filename().string() + ")";
    }
    return true;
}

std::optional<std::string> QuotaMonitor::switch_to_best_account(
    std::optional<Provider> provider_filter, std::string* message) {
    auto list = snapshot_accounts();
    if (list.empty()) {
        if (message) *message = "当前没有可切换的账号";
        return std::nullopt;
    }

    auto score = [](const MonitoredAccount& ma) -> double {
        if (!ma.is_available()) return -1000.0;
        if (ma.fetch_state == FetchState::ApiKeyMode) return -10.0;
        double p = ma.primary_remaining();
        double s = ma.secondary_remaining();
        if (p < 0.0 && s < 0.0) return 0.0;
        if (p < 0.0) return s;
        if (s < 0.0) return p;
        return p * 0.7 + s * 0.3;
    };

    const MonitoredAccount* best = nullptr;
    double best_score = -9999.0;
    for (const auto& ma : list) {
        if (provider_filter && ma.record.provider != *provider_filter) continue;
        double sc = score(ma);
        if (sc > best_score) {
            best_score = sc;
            best = &ma;
        }
    }

    if (!best || best_score < -500.0) {
        std::string pname = provider_filter ? provider_display_name(*provider_filter) : "";
        if (message) *message = "没有找到余量充足的可用 " + pname + " 账号";
        return std::nullopt;
    }

    if (best->record.is_active) {
        if (message) {
            *message = provider_display_name(best->record.provider) + " 当前账号「" +
                       best->record.alias + "」已是余量最高账号";
        }
        return best->record.id;
    }

    std::string sw_msg;
    if (!switch_to_account(best->record.id, &sw_msg)) {
        if (message) *message = sw_msg;
        return std::nullopt;
    }
    if (message) {
        int p = static_cast<int>(std::round(std::max(0.0, best->primary_remaining())));
        *message = "已自动切至最高余量 " + provider_display_name(best->record.provider) +
                   " 账号 → " + best->record.alias + " (主配额剩余 " + std::to_string(p) + "%)";
    }
    return best->record.id;
}

bool QuotaMonitor::rename_account(const std::string& id, const std::string& alias, std::string* error) {
    std::lock_guard<std::mutex> lock(mu_);
    if (demo_mode_) {
        for (auto& ma : demo_accounts_) {
            if (ma.record.id == id) {
                ma.record.alias = alias;
                return true;
            }
        }
        if (error) *error = "未找到账号";
        return false;
    }
    return store_.rename_account(id, alias, error);
}

bool QuotaMonitor::remove_account(const std::string& id, std::string* error) {
    std::lock_guard<std::mutex> lock(mu_);
    if (demo_mode_) {
        auto it = std::remove_if(demo_accounts_.begin(), demo_accounts_.end(),
                                 [&](const MonitoredAccount& m) { return m.record.id == id; });
        if (it == demo_accounts_.end()) {
            if (error) *error = "未找到账号";
            return false;
        }
        demo_accounts_.erase(it, demo_accounts_.end());
        return true;
    }
    if (!store_.remove_account(id, error)) return false;
    usage_map_.erase(id);
    state_map_.erase(id);
    error_map_.erase(id);
    refreshing_map_.erase(id);
    return true;
}

std::optional<std::string> QuotaMonitor::add_from_auth_json(const Json& auth_json,
                                                            Provider provider,
                                                            const std::string& alias,
                                                            std::string* message) {
    std::string err;
    bool updated = false;
    std::optional<std::string> id;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (demo_mode_) {
            if (message) *message = "演示模式暂不写入真实账号库，请不带 --demo 运行";
            return std::nullopt;
        }
        id = store_.add_or_update_from_auth_json(auth_json, provider, alias, &err, &updated);
    }
    if (!id) {
        if (message) *message = "添加失败: " + err;
        return std::nullopt;
    }
    enqueue_job(*id, JobKind::FetchUsage);
    if (message) {
        std::string pn = provider_display_name(provider);
        *message = updated ? ("已更新 " + pn + " 账号凭证并开始刷新用量")
                           : ("已成功添加 " + pn + " 新账号并开始监测用量");
    }
    return id;
}

std::optional<std::string> QuotaMonitor::import_from_file(const std::string& path,
                                                          Provider provider,
                                                          const std::string& alias,
                                                          std::string* message) {
    std::string err;
    bool updated = false;
    std::optional<std::string> id;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (demo_mode_) {
            if (message) *message = "演示模式暂不写入真实账号库";
            return std::nullopt;
        }
        id = store_.import_from_file(path, provider, alias, &err, &updated);
    }
    if (!id) {
        if (message) *message = "导入失败: " + err;
        return std::nullopt;
    }
    enqueue_job(*id, JobKind::FetchUsage);
    if (message) {
        std::string pn = provider_display_name(provider);
        *message = updated ? ("已从文件更新 " + pn + " 账号凭证") : ("已从文件成功导入 " + pn + " 账号");
    }
    return id;
}

std::optional<std::string> QuotaMonitor::import_current_active(Provider provider,
                                                               const std::string& alias,
                                                               std::string* message) {
    std::string err;
    bool updated = false;
    std::optional<std::string> id;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (demo_mode_) {
            if (message) *message = "演示模式暂不写入真实账号库";
            return std::nullopt;
        }
        id = store_.import_current_active(provider, alias, &err, &updated);
    }
    if (!id) {
        if (message) *message = "导入当前 " + provider_display_name(provider) + " 账号失败: " + err;
        return std::nullopt;
    }
    enqueue_job(*id, JobKind::FetchUsage);
    if (message) {
        std::string pn = provider_display_name(provider);
        *message = updated ? ("已同步更新当前激活 " + pn + " 账号") : ("已导入当前激活 " + pn + " 账号");
    }
    return id;
}

std::optional<std::string> QuotaMonitor::add_manual(Provider provider,
                                                    const std::string& alias,
                                                    const std::string& token_or_json,
                                                    const std::string& refresh_token,
                                                    const std::string& account_or_project_id,
                                                    std::string* message) {
    std::string err;
    bool updated = false;
    std::optional<std::string> id;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (demo_mode_) {
            if (message) *message = "演示模式暂不写入真实账号库";
            return std::nullopt;
        }
        id = store_.add_manual(provider, alias, token_or_json, refresh_token, account_or_project_id, &err, &updated);
    }
    if (!id) {
        if (message) *message = "手动添加失败: " + err;
        return std::nullopt;
    }
    enqueue_job(*id, JobKind::FetchUsage);
    if (message) {
        std::string pn = provider_display_name(provider);
        *message = updated ? ("已更新匹配 " + pn + " 账号的 Token") : ("已手动添加 " + pn + " 账号并开始检测余量");
    }
    return id;
}

void QuotaMonitor::sync_external_active_change() {
    std::lock_guard<std::mutex> lock(mu_);
    if (!demo_mode_) {
        store_.refresh_active_status();
    }
}

} // namespace codex
