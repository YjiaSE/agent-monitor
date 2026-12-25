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

QuotaMonitor::QuotaMonitor(std::filesystem::path codex_home, bool demo_mode)
    : demo_mode_(demo_mode), store_(std::move(codex_home)) {}

QuotaMonitor::~QuotaMonitor() {
    stop_workers();
}

std::filesystem::path QuotaMonitor::codex_home() const {
    std::lock_guard<std::mutex> lock(mu_);
    return store_.codex_home();
}

std::filesystem::path QuotaMonitor::active_auth_path() const {
    std::lock_guard<std::mutex> lock(mu_);
    return store_.active_auth_path();
}

std::filesystem::path QuotaMonitor::vault_dir() const {
    std::lock_guard<std::mutex> lock(mu_);
    return store_.vault_dir();
}

void QuotaMonitor::populate_demo_data() {
    demo_accounts_.clear();
    int64_t now = now_unix_seconds();

    auto make_demo = [&](std::string id, std::string alias, std::string email, std::string plan,
                         bool active, double p_used, int64_t p_reset_s,
                         bool has_sec, double s_used, int64_t s_reset_s,
                         bool limit_reached, FetchState fstate, std::string err,
                         bool has_cr, double cr_used, bool has_spark, double spark_used) {
        MonitoredAccount ma;
        ma.record.id = std::move(id);
        ma.record.alias = std::move(alias);
        ma.record.email = std::move(email);
        ma.record.account_id = "org_" + ma.record.id + "_demo";
        ma.record.user_id = "user_" + ma.record.id;
        ma.record.plan_type = plan;
        ma.record.auth_mode = (plan == "api") ? "apikey" : "chatgpt";
        ma.record.added_at = now_iso8601_utc();
        ma.record.token_exp = now + 86400 * 6;
        ma.record.is_active = active;
        ma.fetch_state = fstate;
        ma.last_error = std::move(err);

        if (fstate == FetchState::Ok) {
            ma.usage.valid = true;
            ma.usage.email = ma.record.email;
            ma.usage.plan_type = plan;
            ma.usage.account_id = ma.record.account_id;
            ma.usage.fetched_at = now;
            ma.usage.http_status = 200;
            ma.usage.has_rate_limit = true;
            ma.usage.allowed = !limit_reached;
            ma.usage.limit_reached = limit_reached;

            ma.usage.primary_window.present = true;
            ma.usage.primary_window.used_percent = p_used;
            ma.usage.primary_window.limit_window_seconds = 18000;
            ma.usage.primary_window.reset_after_seconds = p_reset_s;
            ma.usage.primary_window.reset_at = now + p_reset_s;

            if (has_sec) {
                ma.usage.secondary_window.present = true;
                ma.usage.secondary_window.used_percent = s_used;
                ma.usage.secondary_window.limit_window_seconds = 604800;
                ma.usage.secondary_window.reset_after_seconds = s_reset_s;
                ma.usage.secondary_window.reset_at = now + s_reset_s;
            }
            if (has_cr) {
                ma.usage.has_code_review = true;
                ma.usage.code_review_primary.present = true;
                ma.usage.code_review_primary.used_percent = cr_used;
                ma.usage.code_review_primary.limit_window_seconds = 604800;
                ma.usage.code_review_primary.reset_after_seconds = 86400 * 3 + 7200;
                ma.usage.code_review_primary.reset_at = now + 86400 * 3 + 7200;
            }
            if (has_spark) {
                AdditionalLimit al;
                al.id = "codex-spark";
                al.title = "Codex Spark";
                al.primary_window.present = true;
                al.primary_window.used_percent = spark_used;
                al.primary_window.limit_window_seconds = 18000;
                al.primary_window.reset_after_seconds = 11200;
                al.primary_window.reset_at = now + 11200;
                ma.usage.additional_limits.push_back(al);
            }
            ma.usage.credits.present = true;
            ma.usage.credits.has_credits = (plan == "pro");
            ma.usage.credits.unlimited = false;
            ma.usage.credits.balance = (plan == "pro") ? "42.50" : "0";
        }
        demo_accounts_.push_back(std::move(ma));
    };

    make_demo("demo_1", "主号 Pro", "alex.dev@example.com", "pro",
              true, 22.0, 9840, true, 18.0, 412000, false, FetchState::Ok, "", true, 12.0, true, 35.0);
    make_demo("demo_2", "公司 Team", "alex@acme-corp.io", "team",
              false, 8.0, 15200, true, 9.0, 520000, false, FetchState::Ok, "", true, 5.0, false, 0.0);
    make_demo("demo_3", "备用 Plus-A", "backup1@example.com", "plus",
              false, 68.0, 4320, true, 54.0, 192000, false, FetchState::Ok, "", false, 0.0, false, 0.0);
    make_demo("demo_4", "备用 Plus-B", "backup2@example.com", "plus",
              false, 100.0, 1980, true, 87.0, 84000, true, FetchState::Ok, "", false, 0.0, false, 0.0);
    make_demo("demo_5", "测试号 (过期)", "expired@example.com", "plus",
              false, 0.0, 0, false, 0.0, 0, false, FetchState::AuthExpired, "HTTP 401: 登录凭证已过期，请按 [t] 刷新或重新登录", false, 0.0, false, 0.0);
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
    stop_.store(false);
    int n = std::max(1, std::min(num_workers, 8));
    for (int i = 0; i < n; ++i) {
        workers_.emplace_back([this]() { worker_loop(); });
    }
}

void QuotaMonitor::stop_workers() {
    stop_.store(true);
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

void QuotaMonitor::refresh_account(const std::string& id) {
    enqueue_job(id, JobKind::FetchUsage);
}

void QuotaMonitor::force_refresh_token(const std::string& id) {
    enqueue_job(id, JobKind::ForceTokenRefresh);
}

void QuotaMonitor::refresh_all_sync() {
    std::vector<std::string> ids;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (demo_mode_) return;
        for (const auto& a : store_.accounts()) {
            ids.push_back(a.id);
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
        error_map_[job.account_id] = "API Key 模式（按量计费，无 ChatGPT 5h/周限额窗口）";
        refreshing_map_[job.account_id] = false;
        return;
    }

    AuthCredentials creds = rec->creds;
    int64_t now = now_unix_seconds();
    bool need_pre_refresh = (job.kind == JobKind::ForceTokenRefresh) ||
                            (creds.access_token.empty() && !creds.refresh_token.empty()) ||
                            (rec->token_exp > 0 && rec->token_exp <= now + 120 && !creds.refresh_token.empty());

    if (need_pre_refresh && !creds.refresh_token.empty()) {
        auto tr = CodexApi::refresh_token(creds);
        if (tr.ok) {
            creds.access_token = tr.access_token;
            if (!tr.refresh_token.empty()) creds.refresh_token = tr.refresh_token;
            if (!tr.id_token.empty()) creds.id_token = tr.id_token;
            std::lock_guard<std::mutex> lock(mu_);
            store_.update_account_tokens(job.account_id, tr.access_token, tr.refresh_token, tr.id_token);
        } else if (job.kind == JobKind::ForceTokenRefresh) {
            std::lock_guard<std::mutex> lock(mu_);
            state_map_[job.account_id] = FetchState::AuthExpired;
            error_map_[job.account_id] = "Token 刷新失败: " + tr.error;
            refreshing_map_[job.account_id] = false;
            return;
        }
    }

    UsageSnapshot snap = CodexApi::fetch_usage(creds);

    // Retry once after automatic OAuth token refresh on HTTP 401
    if (!snap.valid && snap.http_status == 401 && !creds.refresh_token.empty() && !need_pre_refresh) {
        auto tr = CodexApi::refresh_token(creds);
        if (tr.ok) {
            creds.access_token = tr.access_token;
            if (!tr.refresh_token.empty()) creds.refresh_token = tr.refresh_token;
            if (!tr.id_token.empty()) creds.id_token = tr.id_token;
            {
                std::lock_guard<std::mutex> lock(mu_);
                store_.update_account_tokens(job.account_id, tr.access_token, tr.refresh_token, tr.id_token);
            }
            snap = CodexApi::fetch_usage(creds);
        } else {
            snap.error = "凭证已过期且自动刷新失败: " + tr.error;
        }
    }

    std::lock_guard<std::mutex> lock(mu_);
    if (snap.valid) {
        usage_map_[job.account_id] = snap;
        state_map_[job.account_id] = FetchState::Ok;
        error_map_[job.account_id].clear();
        store_.update_account_metadata(job.account_id, snap.email, snap.plan_type,
                                       snap.user_id, snap.account_id);
    } else if (snap.http_status == 401 || snap.http_status == 403) {
        state_map_[job.account_id] = FetchState::AuthExpired;
        error_map_[job.account_id] = snap.error.empty() ? "认证失效 (HTTP " + std::to_string(snap.http_status) + ")" : snap.error;
    } else {
        state_map_[job.account_id] = FetchState::Error;
        error_map_[job.account_id] = snap.error.empty() ? "查询失败" : snap.error;
    }
    refreshing_map_[job.account_id] = false;
}

bool QuotaMonitor::switch_to_account(const std::string& id, std::string* message) {
    std::lock_guard<std::mutex> lock(mu_);
    if (demo_mode_) {
        bool found = false;
        std::string alias;
        for (auto& ma : demo_accounts_) {
            if (ma.record.id == id) {
                ma.record.is_active = true;
                found = true;
                alias = ma.record.alias;
            } else {
                ma.record.is_active = false;
            }
        }
        if (found) {
            if (message) *message = "[演示模式] 已一键切换至账号: " + alias;
            return true;
        }
        if (message) *message = "未找到目标账号";
        return false;
    }

    std::string err;
    auto rec = store_.find_by_id(id);
    if (!store_.switch_to_account(id, &err)) {
        if (message) *message = "切换失败: " + err;
        return false;
    }
    if (message) {
        *message = "已切换激活账号 → " + (rec ? rec->alias : id) + " (已写入 ~/.codex/auth.json)";
    }
    return true;
}

std::optional<std::string> QuotaMonitor::switch_to_best_account(std::string* message) {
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
        // Prioritize primary (5h) remaining strongly, tie-break by weekly remaining
        return p * 0.7 + s * 0.3;
    };

    const MonitoredAccount* best = nullptr;
    double best_score = -9999.0;
    for (const auto& ma : list) {
        double sc = score(ma);
        if (sc > best_score) {
            best_score = sc;
            best = &ma;
        }
    }

    if (!best || best_score < -500.0) {
        if (message) *message = "没有找到余量充足的可用账号";
        return std::nullopt;
    }

    if (best->record.is_active) {
        if (message) *message = "当前账号「" + best->record.alias + "」已是余量最高账号";
        return best->record.id;
    }

    std::string sw_msg;
    if (!switch_to_account(best->record.id, &sw_msg)) {
        if (message) *message = sw_msg;
        return std::nullopt;
    }
    if (message) {
        int p = static_cast<int>(std::round(std::max(0.0, best->primary_remaining())));
        *message = "已自动切至最高余量账号 → " + best->record.alias + " (5h 剩余 " + std::to_string(p) + "%)";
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
        id = store_.add_or_update_from_auth_json(auth_json, alias, &err, &updated);
    }
    if (!id) {
        if (message) *message = "添加失败: " + err;
        return std::nullopt;
    }
    enqueue_job(*id, JobKind::FetchUsage);
    if (message) {
        *message = updated ? "已更新已有账号凭证并开始刷新用量" : "已成功添加新账号并开始监测用量";
    }
    return id;
}

std::optional<std::string> QuotaMonitor::import_from_file(const std::string& path,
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
        id = store_.import_from_file(path, alias, &err, &updated);
    }
    if (!id) {
        if (message) *message = "导入失败: " + err;
        return std::nullopt;
    }
    enqueue_job(*id, JobKind::FetchUsage);
    if (message) {
        *message = updated ? "已从文件更新账号凭证" : "已从文件成功导入账号";
    }
    return id;
}

std::optional<std::string> QuotaMonitor::import_current_active(const std::string& alias,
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
        id = store_.import_current_active(alias, &err, &updated);
    }
    if (!id) {
        if (message) *message = "导入当前账号失败: " + err;
        return std::nullopt;
    }
    enqueue_job(*id, JobKind::FetchUsage);
    if (message) {
        *message = updated ? "已同步更新当前激活账号" : "已导入当前 ~/.codex/auth.json 账号";
    }
    return id;
}

std::optional<std::string> QuotaMonitor::add_manual(const std::string& alias,
                                                    const std::string& token_or_json,
                                                    const std::string& refresh_token,
                                                    const std::string& account_id,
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
        id = store_.add_manual(alias, token_or_json, refresh_token, account_id, &err, &updated);
    }
    if (!id) {
        if (message) *message = "手动添加失败: " + err;
        return std::nullopt;
    }
    enqueue_job(*id, JobKind::FetchUsage);
    if (message) {
        *message = updated ? "已更新匹配账号的 Token" : "已手动添加账号并开始检测余量";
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
