#include "app.hpp"
#include "crypto.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <time.h>

namespace codex {

namespace {

// Modern TokyoNight-inspired high-contrast palette
constexpr tui::Color kBgCanvas   = tui::Color::Rgb(18, 21, 31);
constexpr tui::Color kBgPanel    = tui::Color::Rgb(24, 28, 42);
constexpr tui::Color kBgHeader   = tui::Color::Rgb(28, 33, 50);
constexpr tui::Color kBgTabIdle  = tui::Color::Rgb(36, 43, 66);
constexpr tui::Color kBgGroup    = tui::Color::Rgb(30, 36, 56);
constexpr tui::Color kBgSelected = tui::Color::Rgb(46, 58, 90);
constexpr tui::Color kBgActive   = tui::Color::Rgb(24, 42, 42);
constexpr tui::Color kBgModal    = tui::Color::Rgb(28, 32, 48);
constexpr tui::Color kBgInput    = tui::Color::Rgb(17, 20, 30);
constexpr tui::Color kBgInputFoc = tui::Color::Rgb(34, 42, 66);
constexpr tui::Color kBgDim      = tui::Color::Rgb(11, 13, 20);

constexpr tui::Color kBorder     = tui::Color::Rgb(58, 69, 102);
constexpr tui::Color kBorderAcc  = tui::Color::Rgb(122, 162, 247);
constexpr tui::Color kBorderOk   = tui::Color::Rgb(115, 218, 202);
constexpr tui::Color kBorderErr  = tui::Color::Rgb(247, 118, 142);

constexpr tui::Color kFgPrimary  = tui::Color::Rgb(224, 232, 250);
constexpr tui::Color kFgSecond   = tui::Color::Rgb(150, 163, 198);
constexpr tui::Color kFgMuted    = tui::Color::Rgb(92, 104, 138);
constexpr tui::Color kFgDark     = tui::Color::Rgb(18, 21, 31);

constexpr tui::Color kBlue       = tui::Color::Rgb(122, 162, 247);
constexpr tui::Color kCyan       = tui::Color::Rgb(125, 207, 255);
constexpr tui::Color kPurple     = tui::Color::Rgb(187, 154, 247);
constexpr tui::Color kGreen      = tui::Color::Rgb(115, 218, 202);
constexpr tui::Color kLime       = tui::Color::Rgb(158, 206, 106);
constexpr tui::Color kYellow     = tui::Color::Rgb(224, 175, 104);
constexpr tui::Color kRed        = tui::Color::Rgb(247, 118, 142);
constexpr tui::Color kBarEmpty   = tui::Color::Rgb(52, 60, 86);

constexpr const char* kSpinnerFrames[] = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};

tui::Style st(tui::Color fg, tui::Color bg, bool bold = false, bool dim = false) {
    return tui::Style{fg, bg, bold, dim, false, false, false};
}

} // namespace

MonitorApp::MonitorApp(QuotaMonitor& monitor,
                       std::optional<int> override_interval_sec,
                       std::optional<Provider> override_filter)
    : monitor_(monitor),
      last_auto_refresh_(std::chrono::steady_clock::now()) {
    load_persisted_settings(override_interval_sec, override_filter);
}

void MonitorApp::load_persisted_settings(std::optional<int> override_interval_sec,
                                         std::optional<Provider> override_filter) {
    UiSettings s = monitor_.load_ui_settings();
    refresh_interval_sec_ = std::clamp(s.refresh_interval_sec, 10, 600);
    auto_refresh_enabled_ = s.auto_refresh_enabled;
    group_collapsed_[0] = s.collapsed_codex;
    group_collapsed_[1] = s.collapsed_gemini;
    group_collapsed_[2] = s.collapsed_antigravity;

    if (s.active_tab == "codex") active_tab_ = ProviderTab::Codex;
    else if (s.active_tab == "gemini") active_tab_ = ProviderTab::Gemini;
    else if (s.active_tab == "antigravity") active_tab_ = ProviderTab::Antigravity;
    else active_tab_ = ProviderTab::All;

    if (s.sort_mode == "active_first") sort_mode_ = SortMode::ActiveFirst;
    else if (s.sort_mode == "primary_desc") sort_mode_ = SortMode::PrimaryDesc;
    else if (s.sort_mode == "secondary_desc") sort_mode_ = SortMode::SecondaryDesc;
    else sort_mode_ = SortMode::Default;

    // Explicit CLI flags override saved defaults for this session
    if (override_interval_sec) {
        refresh_interval_sec_ = std::max(10, *override_interval_sec);
    }
    if (override_filter) {
        switch (*override_filter) {
            case Provider::Codex: active_tab_ = ProviderTab::Codex; break;
            case Provider::Gemini: active_tab_ = ProviderTab::Gemini; break;
            case Provider::Antigravity: active_tab_ = ProviderTab::Antigravity; break;
        }
    }
}

void MonitorApp::persist_ui_settings() const {
    UiSettings s;
    switch (active_tab_) {
        case ProviderTab::All: s.active_tab = "all"; break;
        case ProviderTab::Codex: s.active_tab = "codex"; break;
        case ProviderTab::Gemini: s.active_tab = "gemini"; break;
        case ProviderTab::Antigravity: s.active_tab = "antigravity"; break;
    }
    switch (sort_mode_) {
        case SortMode::Default: s.sort_mode = "default"; break;
        case SortMode::ActiveFirst: s.sort_mode = "active_first"; break;
        case SortMode::PrimaryDesc: s.sort_mode = "primary_desc"; break;
        case SortMode::SecondaryDesc: s.sort_mode = "secondary_desc"; break;
    }
    s.collapsed_codex = group_collapsed_[0];
    s.collapsed_gemini = group_collapsed_[1];
    s.collapsed_antigravity = group_collapsed_[2];
    s.refresh_interval_sec = refresh_interval_sec_;
    s.auto_refresh_enabled = auto_refresh_enabled_;
    monitor_.save_ui_settings(s);
}

size_t MonitorApp::provider_index(Provider p) {
    switch (p) {
        case Provider::Codex: return 0;
        case Provider::Gemini: return 1;
        case Provider::Antigravity: return 2;
    }
    return 0;
}

bool MonitorApp::is_group_collapsed(Provider p) const {
    return group_collapsed_[provider_index(p)];
}

void MonitorApp::set_group_collapsed(Provider p, bool collapsed) {
    size_t idx = provider_index(p);
    if (group_collapsed_[idx] != collapsed) {
        group_collapsed_[idx] = collapsed;
        persist_ui_settings();
    }
}

void MonitorApp::toggle_group_collapsed(Provider p) {
    size_t idx = provider_index(p);
    group_collapsed_[idx] = !group_collapsed_[idx];
    persist_ui_settings();
}

std::optional<Provider> MonitorApp::active_provider_filter() const {
    switch (active_tab_) {
        case ProviderTab::All: return std::nullopt;
        case ProviderTab::Codex: return Provider::Codex;
        case ProviderTab::Gemini: return Provider::Gemini;
        case ProviderTab::Antigravity: return Provider::Antigravity;
    }
    return std::nullopt;
}

std::string MonitorApp::sort_mode_label(SortMode m) {
    switch (m) {
        case SortMode::Default: return "默认";
        case SortMode::ActiveFirst: return "激活优先";
        case SortMode::PrimaryDesc: return "主余量↓";
        case SortMode::SecondaryDesc: return "次余量↓";
    }
    return "默认";
}

std::string MonitorApp::format_countdown(int64_t reset_at, int64_t fallback_after, int64_t fetched_at) {
    int64_t now = now_unix_seconds();
    int64_t target = reset_at;
    if (target <= 0 && fallback_after > 0 && fetched_at > 0) {
        target = fetched_at + fallback_after;
    }
    if (target <= 0) return "--";
    int64_t rem = target - now;
    if (rem <= 0) return "即将重置";

    int64_t days = rem / 86400;
    int64_t hours = (rem % 86400) / 3600;
    int64_t mins = (rem % 3600) / 60;
    int64_t secs = rem % 60;

    char buf[32];
    if (days > 0) {
        std::snprintf(buf, sizeof(buf), "%lldd%02lldh",
                      static_cast<long long>(days), static_cast<long long>(hours));
    } else if (hours > 0) {
        std::snprintf(buf, sizeof(buf), "%lldh%02lldm",
                      static_cast<long long>(hours), static_cast<long long>(mins));
    } else if (mins > 0) {
        std::snprintf(buf, sizeof(buf), "%lldm%02llds",
                      static_cast<long long>(mins), static_cast<long long>(secs));
    } else {
        std::snprintf(buf, sizeof(buf), "%llds", static_cast<long long>(secs));
    }
    return buf;
}

std::string MonitorApp::format_local_reset(int64_t reset_at) {
    if (reset_at <= 0) return "--";
    std::time_t tt = static_cast<std::time_t>(reset_at);
    std::time_t now_tt = static_cast<std::time_t>(now_unix_seconds());
    std::tm tm_target{};
    std::tm tm_now{};
    localtime_r(&tt, &tm_target);
    localtime_r(&now_tt, &tm_now);

    char buf[48];
    if (tm_target.tm_year == tm_now.tm_year && tm_target.tm_yday == tm_now.tm_yday) {
        std::snprintf(buf, sizeof(buf), "今天 %02d:%02d", tm_target.tm_hour, tm_target.tm_min);
    } else {
        std::snprintf(buf, sizeof(buf), "%02d-%02d %02d:%02d",
                      tm_target.tm_mon + 1, tm_target.tm_mday, tm_target.tm_hour, tm_target.tm_min);
    }
    return buf;
}

std::string MonitorApp::format_window_name(const RateWindow& win, Provider prov, bool is_primary) {
    if (!win.label.empty()) return win.label;
    int64_t seconds = win.limit_window_seconds;
    if (prov == Provider::Gemini) {
        return is_primary ? "Pro 模型配额" : "Flash 模型配额";
    }
    if (prov == Provider::Antigravity) {
        return is_primary ? "Gemini 5h 限额" : "每周 / 3P 限额";
    }
    if (seconds == 18000) return "5小时窗口 (5h)";
    if (seconds == 604800) return "每周窗口 (7d)";
    if (seconds == 86400) return "24小时窗口 (1d)";
    if (seconds > 0) {
        if (seconds % 86400 == 0) return std::to_string(seconds / 86400) + "天窗口";
        if (seconds % 3600 == 0) return std::to_string(seconds / 3600) + "小时窗口";
        return std::to_string(seconds / 60) + "分钟窗口";
    }
    return is_primary ? "主窗口 (5h)" : "次窗口 (7d)";
}

std::string MonitorApp::format_age(int64_t unix_sec) {
    if (unix_sec <= 0) return "尚未同步";
    int64_t diff = std::max<int64_t>(0, now_unix_seconds() - unix_sec);
    if (diff < 5) return "刚刚";
    if (diff < 60) return std::to_string(diff) + "秒前";
    if (diff < 3600) return std::to_string(diff / 60) + "分钟前";
    return std::to_string(diff / 3600) + "小时前";
}

std::string MonitorApp::mask_id(const std::string& id) {
    if (id.empty()) return "--";
    if (id.size() <= 16) return id;
    return id.substr(0, 7) + "…" + id.substr(id.size() - 6);
}

std::string MonitorApp::upper_plan(const std::string& plan) {
    if (plan.empty()) return "--";
    std::string p = plan;
    for (char& c : p) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    if (p == "ENTERPRISE") return "ENT";
    if (p == "STANDARD") return "STD";
    return p;
}

tui::Color MonitorApp::quota_color(double remaining_pct, bool limit_reached) {
    if (limit_reached || remaining_pct < 20.0) return kRed;
    if (remaining_pct < 50.0) return kYellow;
    return kGreen;
}

tui::Color MonitorApp::plan_color(const std::string& plan) {
    std::string p = upper_plan(plan);
    if (p == "ULTRA") return kYellow;
    if (p == "PRO") return kPurple;
    if (p == "PLUS") return kBlue;
    if (p == "TEAM") return kCyan;
    if (p == "ENT") return kYellow;
    if (p == "API" || p == "CLI") return kLime;
    return kFgMuted;
}

tui::Color MonitorApp::provider_color(Provider p) {
    switch (p) {
        case Provider::Codex: return kBlue;
        case Provider::Gemini: return kCyan;
        case Provider::Antigravity: return kPurple;
    }
    return kBlue;
}

std::vector<MonitorApp::DisplayRow> MonitorApp::build_display_rows(
    const std::vector<MonitoredAccount>& all_accounts) const {
    const Provider order[3] = {Provider::Codex, Provider::Gemini, Provider::Antigravity};
    auto filter = active_provider_filter();

    std::vector<DisplayRow> rows;
    int quick_counter = 1;

    for (Provider prov : order) {
        if (filter && *filter != prov) continue;

        std::vector<MonitoredAccount> members;
        for (const auto& ma : all_accounts) {
            if (ma.record.provider == prov) members.push_back(ma);
        }
        if (members.empty()) continue;

        // Sort accounts inside each agent group
        switch (sort_mode_) {
            case SortMode::Default:
                break;
            case SortMode::ActiveFirst:
                std::stable_sort(members.begin(), members.end(),
                                 [](const MonitoredAccount& a, const MonitoredAccount& b) {
                                     return a.record.is_active && !b.record.is_active;
                                 });
                break;
            case SortMode::PrimaryDesc:
                std::stable_sort(members.begin(), members.end(),
                                 [](const MonitoredAccount& a, const MonitoredAccount& b) {
                                     double pa = a.is_available() ? a.primary_remaining() : -2.0;
                                     double pb = b.is_available() ? b.primary_remaining() : -2.0;
                                     return pa > pb;
                                 });
                break;
            case SortMode::SecondaryDesc:
                std::stable_sort(members.begin(), members.end(),
                                 [](const MonitoredAccount& a, const MonitoredAccount& b) {
                                     double sa = a.is_available() ? a.secondary_remaining() : -2.0;
                                     double sb = b.is_available() ? b.secondary_remaining() : -2.0;
                                     return sa > sb;
                                 });
                break;
        }

        GroupSummary gs;
        gs.provider = prov;
        gs.total_count = static_cast<int>(members.size());
        for (const auto& ma : members) {
            if (ma.refreshing) gs.any_refreshing = true;
            if (ma.record.is_active) gs.active_alias = ma.record.alias;
            if (ma.is_available() && ma.fetch_state == FetchState::Ok) {
                ++gs.available_count;
                gs.best_primary = std::max(gs.best_primary, ma.primary_remaining());
                gs.best_secondary = std::max(gs.best_secondary, ma.secondary_remaining());
            }
        }
        gs.members = members;

        DisplayRow hdr;
        hdr.is_group = true;
        hdr.provider = prov;
        hdr.group = std::move(gs);
        rows.push_back(std::move(hdr));

        if (!is_group_collapsed(prov)) {
            for (size_t i = 0; i < members.size(); ++i) {
                DisplayRow item;
                item.is_group = false;
                item.provider = prov;
                item.is_last_in_group = (i + 1 == members.size());
                item.quick_num = (quick_counter <= 9) ? quick_counter++ : 0;
                item.account = members[i];
                rows.push_back(std::move(item));
            }
        }
    }

    return rows;
}

int MonitorApp::find_selected_row(const std::vector<DisplayRow>& rows) const {
    if (rows.empty()) return -1;
    if (selected_is_group_) {
        for (size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].is_group && rows[i].provider == selected_group_) {
                return static_cast<int>(i);
            }
        }
    } else if (!selected_id_.empty()) {
        for (size_t i = 0; i < rows.size(); ++i) {
            if (!rows[i].is_group && rows[i].account.record.id == selected_id_) {
                return static_cast<int>(i);
            }
        }
    }
    return 0;
}

void MonitorApp::select_row(const DisplayRow& row) {
    if (row.is_group) {
        selected_is_group_ = true;
        selected_group_ = row.provider;
    } else {
        selected_is_group_ = false;
        selected_group_ = row.provider;
        selected_id_ = row.account.record.id;
    }
}

void MonitorApp::ensure_selection_valid(const std::vector<DisplayRow>& rows) {
    if (rows.empty()) {
        selected_is_group_ = false;
        selected_id_.clear();
        scroll_offset_ = 0;
        return;
    }
    if (selected_is_group_) {
        for (const auto& r : rows) {
            if (r.is_group && r.provider == selected_group_) return;
        }
    } else if (!selected_id_.empty()) {
        for (const auto& r : rows) {
            if (!r.is_group && r.account.record.id == selected_id_) return;
        }
    }
    // Default to first active account row if visible, otherwise first row
    for (const auto& r : rows) {
        if (!r.is_group && r.account.record.is_active) {
            select_row(r);
            return;
        }
    }
    select_row(rows.front());
}

void MonitorApp::show_toast(const std::string& text, ToastLevel level, int seconds) {
    toast_text_ = text;
    toast_level_ = level;
    toast_expires_ = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
}

void MonitorApp::close_modal() {
    if (oauth_) {
        oauth_->cancel();
        oauth_.reset();
    }
    modal_ = ModalKind::None;
    modal_error_.clear();
}

void MonitorApp::poll_oauth_progress() {
    if (modal_ != ModalKind::AddOAuthWait || !oauth_) return;
    auto snap = oauth_->snapshot();
    if (snap.state == OAuthState::Succeeded && snap.auth_json) {
        std::string msg;
        auto id = monitor_.add_from_auth_json(*snap.auth_json, snap.provider, snap.alias, &msg);
        oauth_->cancel();
        oauth_.reset();
        modal_ = ModalKind::None;
        modal_error_.clear();
        if (id) {
            set_group_collapsed(snap.provider, false);
            selected_is_group_ = false;
            selected_group_ = snap.provider;
            selected_id_ = *id;
            show_toast(msg, ToastLevel::Success, 6);
        } else {
            show_toast(msg, ToastLevel::Error, 6);
        }
    }
}

int MonitorApp::run() {
    tui::Terminal term;
    if (!term.enter("agnet-monitor")) {
        std::fprintf(stderr, "错误: 当前标准输入/输出不是交互式终端 (TTY)。可使用 --status 查看纯文本用量。\n");
        return 1;
    }

    monitor_.start_workers(4);
    monitor_.refresh_all();
    last_auto_refresh_ = std::chrono::steady_clock::now();

    int w = 120, h = 36;
    term.query_size(w, h);
    tui::Canvas canvas(w, h);

    if (monitor_.is_demo_mode()) {
        show_toast("演示模式 (--demo)：按 Agent 分组展示，在分组行按 Enter/Space/点击 可折叠或展开，按 c 全部折叠/展开",
                   ToastLevel::Info, 8);
    }

    while (running_ && !tui::Terminal::terminate_requested()) {
        ++frame_tick_;
        poll_oauth_progress();

        auto now_tp = std::chrono::steady_clock::now();
        if (auto_refresh_enabled_ && modal_ == ModalKind::None) {
            auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now_tp - last_auto_refresh_).count();
            if (elapsed >= refresh_interval_sec_) {
                monitor_.refresh_all();
                last_auto_refresh_ = now_tp;
            }
        }

        auto all_accounts = monitor_.snapshot_accounts();
        auto rows = build_display_rows(all_accounts);
        ensure_selection_valid(rows);

        if (w != canvas.width() || h != canvas.height()) {
            canvas.resize(w, h);
        }
        render_frame(canvas, all_accounts, rows);
        term.flush(canvas.render_ansi());

        auto ev = term.poll_event(80);
        if (ev) {
            if (ev->code == tui::KeyCode::Resize) {
                term.query_size(w, h);
            } else {
                handle_event(*ev, rows);
            }
        }
    }

    close_modal();
    monitor_.stop_workers();
    term.leave();
    return 0;
}

std::string MonitorApp::render_single_frame(int width, int height) {
    tui::Canvas canvas(width, height);
    auto all_accounts = monitor_.snapshot_accounts();
    auto rows = build_display_rows(all_accounts);
    ensure_selection_valid(rows);
    render_frame(canvas, all_accounts, rows);
    return canvas.render_ansi();
}

void MonitorApp::handle_event(const tui::InputEvent& ev, const std::vector<DisplayRow>& rows) {
    if (ev.code == tui::KeyCode::CtrlC) {
        running_ = false;
        return;
    }
    if (modal_ != ModalKind::None) {
        handle_modal_event(ev);
    } else {
        handle_main_event(ev, rows);
    }
}

void MonitorApp::handle_main_event(const tui::InputEvent& ev, const std::vector<DisplayRow>& rows) {
    int sel = find_selected_row(rows);
    const DisplayRow* cur = (sel >= 0 && sel < static_cast<int>(rows.size()))
                                ? &rows[static_cast<size_t>(sel)]
                                : nullptr;

    auto move_sel = [&](int delta) {
        if (rows.empty()) return;
        int next = std::clamp(sel + delta, 0, static_cast<int>(rows.size()) - 1);
        select_row(rows[static_cast<size_t>(next)]);
    };

    auto cycle_tab = [&](int delta) {
        if (tab_boxes_.empty()) {
            active_tab_ = ProviderTab::All;
            return;
        }
        int cur_idx = 0;
        for (size_t i = 0; i < tab_boxes_.size(); ++i) {
            if (tab_boxes_[i].tab == active_tab_) {
                cur_idx = static_cast<int>(i);
                break;
            }
        }
        int n = static_cast<int>(tab_boxes_.size());
        int next_idx = (cur_idx + delta + n) % n;
        active_tab_ = tab_boxes_[static_cast<size_t>(next_idx)].tab;
        scroll_offset_ = 0;
        if (auto p = active_provider_filter()) {
            set_group_collapsed(*p, false);
        }
        persist_ui_settings();
    };

    auto collapse_current_group = [&]() {
        if (!cur) return;
        Provider p = cur->provider;
        set_group_collapsed(p, true);
        selected_is_group_ = true;
        selected_group_ = p;
    };

    auto expand_current_group = [&]() {
        if (!cur) return;
        if (cur->is_group) {
            if (is_group_collapsed(cur->provider)) {
                set_group_collapsed(cur->provider, false);
            } else if (sel + 1 < static_cast<int>(rows.size()) && !rows[static_cast<size_t>(sel + 1)].is_group) {
                select_row(rows[static_cast<size_t>(sel + 1)]);
            }
        }
    };

    switch (ev.code) {
        case tui::KeyCode::Tab:
            cycle_tab(1);
            return;
        case tui::KeyCode::BackTab:
            cycle_tab(-1);
            return;
        case tui::KeyCode::Up:
        case tui::KeyCode::MouseWheelUp:
            move_sel(-1);
            return;
        case tui::KeyCode::Down:
        case tui::KeyCode::MouseWheelDown:
            move_sel(1);
            return;
        case tui::KeyCode::Left:
            collapse_current_group();
            return;
        case tui::KeyCode::Right:
            expand_current_group();
            return;
        case tui::KeyCode::PageUp:
            move_sel(-6);
            return;
        case tui::KeyCode::PageDown:
            move_sel(6);
            return;
        case tui::KeyCode::Home:
            if (!rows.empty()) select_row(rows.front());
            return;
        case tui::KeyCode::End:
            if (!rows.empty()) select_row(rows.back());
            return;
        case tui::KeyCode::Enter: {
            if (!cur) return;
            if (cur->is_group) {
                toggle_group_collapsed(cur->provider);
                show_toast(provider_display_name(cur->provider) + " 分组已" +
                               (is_group_collapsed(cur->provider) ? "折叠" : "展开"),
                           ToastLevel::Info, 2);
            } else {
                std::string msg;
                bool ok = monitor_.switch_to_account(cur->account.record.id, &msg);
                show_toast(msg, ok ? ToastLevel::Success : ToastLevel::Error, 5);
            }
            return;
        }
        case tui::KeyCode::MouseClick: {
            if (ev.mouse_button == 0 && ev.mouse_y == 1) {
                for (const auto& tb : tab_boxes_) {
                    if (ev.mouse_x >= tb.x0 && ev.mouse_x < tb.x1) {
                        active_tab_ = tb.tab;
                        scroll_offset_ = 0;
                        if (auto p = active_provider_filter()) {
                            set_group_collapsed(*p, false);
                        }
                        persist_ui_settings();
                        return;
                    }
                }
            }
            if (ev.mouse_button == 0 && !rows.empty() &&
                ev.mouse_x >= table_x_ && ev.mouse_x < table_x_ + table_w_ &&
                ev.mouse_y >= table_rows_y_ && ev.mouse_y < table_rows_y_ + table_visible_rows_) {
                int idx = scroll_offset_ + (ev.mouse_y - table_rows_y_);
                if (idx >= 0 && idx < static_cast<int>(rows.size())) {
                    const auto& clicked = rows[static_cast<size_t>(idx)];
                    if (clicked.is_group) {
                        select_row(clicked);
                        toggle_group_collapsed(clicked.provider);
                        last_click_key_.clear();
                    } else {
                        std::string key = clicked.account.record.id;
                        auto now_tp = std::chrono::steady_clock::now();
                        auto dt_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now_tp - last_click_time_).count();
                        if (key == last_click_key_ && dt_ms <= 450) {
                            std::string msg;
                            bool ok = monitor_.switch_to_account(key, &msg);
                            show_toast(msg, ok ? ToastLevel::Success : ToastLevel::Error, 5);
                            last_click_key_.clear();
                        } else {
                            select_row(clicked);
                            last_click_key_ = key;
                            last_click_time_ = now_tp;
                        }
                    }
                }
            }
            return;
        }
        case tui::KeyCode::Char: {
            if (ev.text.empty()) return;
            char ch = ev.text[0];
            if (ch == 'q' || ch == 'Q') {
                running_ = false;
                return;
            }
            if (ch == 'j') { move_sel(1); return; }
            if (ch == 'k') { move_sel(-1); return; }
            if (ch == ' ') {
                if (cur) {
                    Provider p = cur->provider;
                    toggle_group_collapsed(p);
                    if (is_group_collapsed(p)) {
                        selected_is_group_ = true;
                        selected_group_ = p;
                    }
                }
                return;
            }
            if (ch == 'c' || ch == 'C' || ch == 'z' || ch == 'Z') {
                bool any_open = !group_collapsed_[0] || !group_collapsed_[1] || !group_collapsed_[2];
                for (auto& f : group_collapsed_) f = any_open;
                if (any_open && cur) {
                    selected_is_group_ = true;
                    selected_group_ = cur->provider;
                }
                persist_ui_settings();
                show_toast(any_open ? "已折叠所有 Agent 分组" : "已展开所有 Agent 分组", ToastLevel::Info, 2);
                return;
            }
            if (ch == ']' || ch == 'f' || ch == 'F') { cycle_tab(1); return; }
            if (ch == '[') { cycle_tab(-1); return; }
            if (ch == 's' || ch == 'S') {
                if (cur && !cur->is_group) {
                    std::string msg;
                    bool ok = monitor_.switch_to_account(cur->account.record.id, &msg);
                    show_toast(msg, ok ? ToastLevel::Success : ToastLevel::Error, 5);
                } else if (cur && cur->is_group) {
                    toggle_group_collapsed(cur->provider);
                }
                return;
            }
            if (ch >= '1' && ch <= '9') {
                int target_num = ch - '0';
                for (const auto& r : rows) {
                    if (!r.is_group && r.quick_num == target_num) {
                        select_row(r);
                        std::string msg;
                        bool ok = monitor_.switch_to_account(r.account.record.id, &msg);
                        show_toast(msg, ok ? ToastLevel::Success : ToastLevel::Error, 5);
                        return;
                    }
                }
                return;
            }
            if (ch == 'b' || ch == 'B') {
                std::optional<Provider> prov = active_provider_filter();
                if (!prov && cur) prov = cur->provider;
                std::string msg;
                auto best_id = monitor_.switch_to_best_account(prov, &msg);
                if (best_id) {
                    if (prov) set_group_collapsed(*prov, false);
                    selected_is_group_ = false;
                    selected_id_ = *best_id;
                }
                show_toast(msg, best_id ? ToastLevel::Success : ToastLevel::Warning, 5);
                return;
            }
            if (ch == 'r') {
                if (!cur) return;
                if (cur->is_group) {
                    monitor_.refresh_provider(cur->provider);
                    show_toast("正在并发刷新 " + provider_display_name(cur->provider) + " 组内全部账号",
                               ToastLevel::Info, 3);
                } else {
                    monitor_.refresh_account(cur->account.record.id);
                    show_toast("正在刷新选中账号用量: " + cur->account.record.alias, ToastLevel::Info, 3);
                }
                return;
            }
            if (ch == 'R') {
                monitor_.refresh_all();
                last_auto_refresh_ = std::chrono::steady_clock::now();
                show_toast("已触发全部 Agent 账号并发刷新", ToastLevel::Info, 3);
                return;
            }
            if (ch == 't' || ch == 'T') {
                if (cur && !cur->is_group) {
                    monitor_.force_refresh_token(cur->account.record.id);
                    show_toast("正在刷新 OAuth Token: " + cur->account.record.alias, ToastLevel::Info, 4);
                }
                return;
            }
            if (ch == 'p' || ch == 'P') {
                auto_refresh_enabled_ = !auto_refresh_enabled_;
                last_auto_refresh_ = std::chrono::steady_clock::now();
                persist_ui_settings();
                show_toast(auto_refresh_enabled_ ? "已恢复自动轮询刷新" : "已暂停自动轮询刷新",
                           ToastLevel::Info, 3);
                return;
            }
            if (ch == '+' || ch == '=') {
                refresh_interval_sec_ = std::min(600, refresh_interval_sec_ + 15);
                persist_ui_settings();
                show_toast("自动刷新间隔调整为 " + std::to_string(refresh_interval_sec_) + " 秒",
                           ToastLevel::Info, 3);
                return;
            }
            if (ch == '-') {
                refresh_interval_sec_ = std::max(15, refresh_interval_sec_ - 15);
                persist_ui_settings();
                show_toast("自动刷新间隔调整为 " + std::to_string(refresh_interval_sec_) + " 秒",
                           ToastLevel::Info, 3);
                return;
            }
            if (ch == 'o' || ch == 'O') {
                sort_mode_ = static_cast<SortMode>((static_cast<int>(sort_mode_) + 1) % 4);
                persist_ui_settings();
                show_toast("组内排序切换为: " + sort_mode_label(sort_mode_), ToastLevel::Info, 3);
                return;
            }
            if (ch == 'a' || ch == 'A') {
                modal_error_.clear();
                if (cur && cur->is_group) {
                    // Jump straight to AddMenu for this agent group!
                    add_provider_ = cur->provider;
                    add_menu_idx_ = 0;
                    modal_ = ModalKind::AddMenu;
                } else {
                    modal_ = ModalKind::AddProvider;
                    if (cur) {
                        add_provider_idx_ = static_cast<int>(provider_index(cur->provider));
                    } else if (auto p = active_provider_filter()) {
                        add_provider_idx_ = static_cast<int>(provider_index(*p));
                    } else {
                        add_provider_idx_ = 0;
                    }
                }
                return;
            }
            if (ch == 'e' || ch == 'E') {
                if (cur && !cur->is_group) {
                    modal_ = ModalKind::Rename;
                    field_alias_.set(cur->account.record.alias);
                    modal_error_.clear();
                }
                return;
            }
            if (ch == 'd' || ch == 'D') {
                if (cur && !cur->is_group) {
                    modal_ = ModalKind::DeleteConfirm;
                    delete_target_id_ = cur->account.record.id;
                    delete_target_label_ = "[" + provider_display_name(cur->account.record.provider) + "] " +
                                           cur->account.record.alias;
                    if (!cur->account.record.email.empty()) {
                        delete_target_label_ += " (" + cur->account.record.email + ")";
                    }
                    modal_error_.clear();
                }
                return;
            }
            if (ch == '?' || ch == 'h' || ch == 'H') {
                modal_ = ModalKind::Help;
                return;
            }
            return;
        }
        default:
            return;
    }
}

void MonitorApp::handle_modal_event(const tui::InputEvent& ev) {
    if (ev.code == tui::KeyCode::Esc) {
        close_modal();
        return;
    }

    switch (modal_) {
        case ModalKind::Help: {
            if (ev.code == tui::KeyCode::Enter ||
                (ev.code == tui::KeyCode::Char && (ev.text == "q" || ev.text == "?" || ev.text == "h"))) {
                close_modal();
            }
            return;
        }

        case ModalKind::DeleteConfirm: {
            if (ev.code == tui::KeyCode::Enter ||
                (ev.code == tui::KeyCode::Char && (ev.text == "y" || ev.text == "Y"))) {
                std::string err;
                if (monitor_.remove_account(delete_target_id_, &err)) {
                    if (auto f = active_provider_filter()) {
                        bool has_any = false;
                        for (const auto& a : monitor_.snapshot_accounts()) {
                            if (a.record.provider == *f) { has_any = true; break; }
                        }
                        if (!has_any) active_tab_ = ProviderTab::All;
                    }
                    show_toast("已从监测列表移除账号: " + delete_target_label_, ToastLevel::Warning, 4);
                    close_modal();
                } else {
                    modal_error_ = err;
                }
            } else if (ev.code == tui::KeyCode::Char && (ev.text == "n" || ev.text == "N")) {
                close_modal();
            }
            return;
        }

        case ModalKind::Rename: {
            if (ev.code == tui::KeyCode::Enter) {
                std::string err;
                if (monitor_.rename_account(selected_id_, field_alias_.value, &err)) {
                    show_toast("已更新账号备注为: " + field_alias_.value, ToastLevel::Success, 4);
                    close_modal();
                } else {
                    modal_error_ = err;
                }
                return;
            }
            field_alias_.handle_event(ev);
            return;
        }

        case ModalKind::AddProvider: {
            auto select_prov = [&](int idx) {
                if (idx == 0) add_provider_ = Provider::Codex;
                else if (idx == 1) add_provider_ = Provider::Gemini;
                else add_provider_ = Provider::Antigravity;
                add_menu_idx_ = 0;
                modal_error_.clear();
                modal_ = ModalKind::AddMenu;
            };
            if (ev.code == tui::KeyCode::Up || (ev.code == tui::KeyCode::Char && ev.text == "k")) {
                add_provider_idx_ = (add_provider_idx_ + 2) % 3;
            } else if (ev.code == tui::KeyCode::Down || (ev.code == tui::KeyCode::Char && ev.text == "j")) {
                add_provider_idx_ = (add_provider_idx_ + 1) % 3;
            } else if (ev.code == tui::KeyCode::Enter) {
                select_prov(add_provider_idx_);
            } else if (ev.code == tui::KeyCode::Char && ev.text.size() == 1) {
                char c = ev.text[0];
                if (c >= '1' && c <= '3') select_prov(c - '1');
            }
            return;
        }

        case ModalKind::AddMenu: {
            auto open_choice = [&](int idx) {
                modal_error_.clear();
                form_focus_ = 0;
                field_alias_.clear();
                auto def_path = monitor_.active_auth_path(add_provider_);
                std::error_code ec;
                if (add_provider_ == Provider::Antigravity && !std::filesystem::exists(def_path, ec)) {
                    auto gem_path = monitor_.active_auth_path(Provider::Gemini);
                    if (std::filesystem::exists(gem_path, ec)) {
                        def_path = gem_path;
                    }
                }
                field_path_.set(def_path.string());
                field_token_.clear();
                field_refresh_.clear();
                field_account_id_.clear();
                field_callback_.clear();
                if (idx == 0) modal_ = ModalKind::AddOAuthAlias;
                else if (idx == 1) modal_ = ModalKind::AddCurrent;
                else if (idx == 2) modal_ = ModalKind::AddFile;
                else if (idx == 3) modal_ = ModalKind::AddManual;
            };

            if (ev.code == tui::KeyCode::Up || (ev.code == tui::KeyCode::Char && ev.text == "k")) {
                add_menu_idx_ = (add_menu_idx_ + 3) % 4;
            } else if (ev.code == tui::KeyCode::Down || (ev.code == tui::KeyCode::Char && ev.text == "j")) {
                add_menu_idx_ = (add_menu_idx_ + 1) % 4;
            } else if (ev.code == tui::KeyCode::Enter) {
                open_choice(add_menu_idx_);
            } else if (ev.code == tui::KeyCode::Char && ev.text.size() == 1) {
                char c = ev.text[0];
                if (c >= '1' && c <= '4') open_choice(c - '1');
            }
            return;
        }

        case ModalKind::AddOAuthAlias: {
            if (ev.code == tui::KeyCode::Enter) {
                if (monitor_.is_demo_mode()) {
                    modal_error_ = "演示模式下不执行真实 OAuth 登录，请不带 --demo 运行";
                    return;
                }
                oauth_ = std::make_unique<OAuthLoginSession>();
                oauth_->start(add_provider_, field_alias_.value, true);
                field_callback_.clear();
                modal_error_.clear();
                modal_ = ModalKind::AddOAuthWait;
                return;
            }
            field_alias_.handle_event(ev);
            return;
        }

        case ModalKind::AddOAuthWait: {
            if (ev.code == tui::KeyCode::Enter) {
                if (!field_callback_.value.empty() && oauth_) {
                    if (!oauth_->submit_callback_url(field_callback_.value)) {
                        modal_error_ = oauth_->snapshot().error_message;
                    } else {
                        modal_error_.clear();
                    }
                }
                return;
            }
            if (ev.code == tui::KeyCode::CtrlR && oauth_) {
                auto snap = oauth_->snapshot();
                if (!snap.authorize_url.empty()) {
                    OAuthLoginSession::open_url_in_browser(snap.authorize_url);
                    show_toast("已重新打开浏览器授权页面", ToastLevel::Info, 3);
                }
                return;
            }
            field_callback_.handle_event(ev);
            return;
        }

        case ModalKind::AddCurrent: {
            if (ev.code == tui::KeyCode::Enter) {
                std::string msg;
                auto id = monitor_.import_current_active(add_provider_, field_alias_.value, &msg);
                if (id) {
                    set_group_collapsed(add_provider_, false);
                    selected_is_group_ = false;
                    selected_group_ = add_provider_;
                    selected_id_ = *id;
                    show_toast(msg, ToastLevel::Success, 5);
                    close_modal();
                } else {
                    modal_error_ = msg;
                }
                return;
            }
            field_alias_.handle_event(ev);
            return;
        }

        case ModalKind::AddFile: {
            if (ev.code == tui::KeyCode::Tab || ev.code == tui::KeyCode::Down ||
                ev.code == tui::KeyCode::BackTab || ev.code == tui::KeyCode::Up) {
                form_focus_ = (form_focus_ + 1) % 2;
                return;
            }
            if (ev.code == tui::KeyCode::Enter) {
                if (form_focus_ == 0 && !field_path_.value.empty()) {
                    form_focus_ = 1;
                    return;
                }
                std::string msg;
                auto id = monitor_.import_from_file(field_path_.value, add_provider_, field_alias_.value, &msg);
                if (id) {
                    set_group_collapsed(add_provider_, false);
                    selected_is_group_ = false;
                    selected_group_ = add_provider_;
                    selected_id_ = *id;
                    show_toast(msg, ToastLevel::Success, 5);
                    close_modal();
                } else {
                    modal_error_ = msg;
                }
                return;
            }
            if (form_focus_ == 0) field_path_.handle_event(ev);
            else field_alias_.handle_event(ev);
            return;
        }

        case ModalKind::AddManual: {
            if (ev.code == tui::KeyCode::Tab || ev.code == tui::KeyCode::Down) {
                form_focus_ = (form_focus_ + 1) % 4;
                return;
            }
            if (ev.code == tui::KeyCode::BackTab || ev.code == tui::KeyCode::Up) {
                form_focus_ = (form_focus_ + 3) % 4;
                return;
            }
            if (ev.code == tui::KeyCode::Enter) {
                if (form_focus_ < 1) {
                    form_focus_++;
                    return;
                }
                std::string msg;
                auto id = monitor_.add_manual(add_provider_, field_alias_.value, field_token_.value,
                                              field_refresh_.value, field_account_id_.value, &msg);
                if (id) {
                    set_group_collapsed(add_provider_, false);
                    selected_is_group_ = false;
                    selected_group_ = add_provider_;
                    selected_id_ = *id;
                    show_toast(msg, ToastLevel::Success, 5);
                    close_modal();
                } else {
                    modal_error_ = msg;
                }
                return;
            }
            if (form_focus_ == 0) field_alias_.handle_event(ev);
            else if (form_focus_ == 1) field_token_.handle_event(ev);
            else if (form_focus_ == 2) field_refresh_.handle_event(ev);
            else field_account_id_.handle_event(ev);
            return;
        }

        case ModalKind::None:
            return;
    }
}

void MonitorApp::render_frame(tui::Canvas& canvas,
                              const std::vector<MonitoredAccount>& all_accounts,
                              const std::vector<DisplayRow>& rows) {
    canvas.clear(st(kFgPrimary, kBgCanvas));
    int w = canvas.width();
    int h = canvas.height();

    if (w < 64 || h < 16) {
        canvas.draw_text_center(0, h / 2 - 1, w, "终端窗口过小，请放大至至少 64×16", st(kYellow, kBgCanvas, true));
        canvas.draw_text_center(0, h / 2 + 1, w, "当前尺寸: " + std::to_string(w) + "×" + std::to_string(h), st(kFgMuted, kBgCanvas));
        return;
    }

    render_header(canvas, all_accounts);

    int body_y = 3;
    int body_h = std::max(8, h - 5);
    int sel_idx = find_selected_row(rows);
    const DisplayRow* selected_row = (sel_idx >= 0 && sel_idx < static_cast<int>(rows.size()))
                                         ? &rows[static_cast<size_t>(sel_idx)]
                                         : nullptr;

    if (w >= 106) {
        int left_w = std::max(62, (w * 61) / 100);
        int right_w = w - left_w - 1;
        render_table(canvas, 0, body_y, left_w, body_h, rows, sel_idx);
        render_inspector(canvas, left_w + 1, body_y, right_w, body_h, selected_row);
    } else {
        int top_h = std::max(7, (body_h * 56) / 100);
        int bot_h = body_h - top_h;
        render_table(canvas, 0, body_y, w, top_h, rows, sel_idx);
        render_inspector(canvas, 0, body_y + top_h, w, bot_h, selected_row);
    }

    render_footer(canvas, selected_row);

    if (modal_ != ModalKind::None) {
        render_modal(canvas);
    }
}

void MonitorApp::render_header(tui::Canvas& canvas,
                               const std::vector<MonitoredAccount>& all_accounts) {
    int w = canvas.width();
    canvas.fill_rect(0, 0, w, 3, st(kFgPrimary, kBgHeader));
    canvas.draw_hline(0, 2, w, st(kBorder, kBgCanvas));

    int cnt_cdx = 0, cnt_gem = 0, cnt_agy = 0;
    int avail_total = 0;
    double best_primary = -1.0;
    std::string act_cdx, act_gem, act_agy;
    auto filter = active_provider_filter();
    int scope_total = 0;

    for (const auto& ma : all_accounts) {
        if (ma.record.provider == Provider::Codex) {
            ++cnt_cdx;
            if (ma.record.is_active) act_cdx = ma.record.alias;
        } else if (ma.record.provider == Provider::Gemini) {
            ++cnt_gem;
            if (ma.record.is_active) act_gem = ma.record.alias;
        } else {
            ++cnt_agy;
            if (ma.record.is_active) act_agy = ma.record.alias;
        }
        if (!filter || ma.record.provider == *filter) {
            ++scope_total;
            if (ma.is_available() && ma.fetch_state == FetchState::Ok) {
                ++avail_total;
                best_primary = std::max(best_primary, ma.primary_remaining());
            }
        }
    }

    // Row 0: Brand pill + active-per-provider summary + sync status
    int x = 1;
    x += canvas.draw_text(x, 0, " ◆ agnet-monitor ", st(kFgDark, kBlue, true));
    if (monitor_.is_demo_mode()) {
        x += 1;
        x += canvas.draw_text(x, 0, " DEMO ", st(kFgDark, kYellow, true));
    }

    std::string status_right;
    if (monitor_.any_refreshing()) {
        status_right = std::string(kSpinnerFrames[(frame_tick_ / 2) % 10]) + " 正在同步余量…";
    } else if (auto_refresh_enabled_) {
        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::steady_clock::now() - last_auto_refresh_)
                           .count();
        int rem = std::max(0, refresh_interval_sec_ - static_cast<int>(elapsed));
        status_right = "● 自动刷新 " + std::to_string(rem) + "s";
    } else {
        status_right = "❚❚ 自动刷新已暂停";
    }
    int right_w = tui::display_width(status_right) + 2;

    int mid_limit = w - right_w - 2;
    auto draw_act_pill = [&](const char* tag, tui::Color col, const std::string& name) {
        if (name.empty() || x + 12 >= mid_limit) return;
        x += 2;
        x += canvas.draw_text(x, 0, std::string(tag) + ":", st(col, kBgHeader, true), mid_limit - x);
        x += canvas.draw_text(x, 0, tui::truncate_display(name, std::min(14, std::max(4, mid_limit - x))),
                              st(kFgSecond, kBgHeader), mid_limit - x);
    };
    draw_act_pill("CDX", kBlue, act_cdx);
    draw_act_pill("GEM", kCyan, act_gem);
    draw_act_pill("AGY", kPurple, act_agy);

    tui::Color refresh_fg = monitor_.any_refreshing() ? kCyan : (auto_refresh_enabled_ ? kGreen : kYellow);
    canvas.draw_text_right(0, 0, w - 1, status_right, st(refresh_fg, kBgHeader, true));

    // If active filter tab's provider has no accounts left, fall back to All
    if (auto f = active_provider_filter()) {
        int cnt = (*f == Provider::Codex) ? cnt_cdx : ((*f == Provider::Gemini) ? cnt_gem : cnt_agy);
        if (cnt == 0) active_tab_ = ProviderTab::All;
    }

    // Row 1: Interactive Provider Filter Tabs (omit empty provider groups) + pool stats
    tab_boxes_.clear();
    struct TabDef {
        ProviderTab tab;
        std::string label;
        tui::Color accent;
        bool visible;
    };
    const TabDef tabs[] = {
        {ProviderTab::All, " 全部(" + std::to_string(all_accounts.size()) + ") ", kBlue, true},
        {ProviderTab::Codex, " Codex(" + std::to_string(cnt_cdx) + ") ", kBlue, cnt_cdx > 0},
        {ProviderTab::Gemini, " Gemini(" + std::to_string(cnt_gem) + ") ", kCyan, cnt_gem > 0},
        {ProviderTab::Antigravity, " Antigravity(" + std::to_string(cnt_agy) + ") ", kPurple, cnt_agy > 0},
    };

    int tx = 1;
    for (const auto& td : tabs) {
        if (!td.visible) continue;
        bool sel = (td.tab == active_tab_);
        int tw = tui::display_width(td.label);
        if (tx + tw >= w - 2) break;
        tui::Style ts = sel ? st(kFgDark, td.accent, true) : st(kFgSecond, kBgTabIdle, false);
        canvas.draw_text(tx, 1, td.label, ts, tw);
        tab_boxes_.push_back(TabHitBox{td.tab, tx, tx + tw});
        tx += tw + 1;
    }

    if (tx + 18 < w) {
        std::string stats = "可用 " + std::to_string(avail_total) + "/" + std::to_string(scope_total);
        if (best_primary >= 0.0) {
            stats += "  ·  最高主余量 " + std::to_string(static_cast<int>(std::round(best_primary))) + "%";
        }
        stats += "  [Space/c 折叠]";
        canvas.draw_text_right(tx + 1, 1, w - tx - 2, stats, st(kFgSecond, kBgHeader));
    }
}

void MonitorApp::render_table(tui::Canvas& canvas, int x, int y, int w, int h,
                              const std::vector<DisplayRow>& rows, int sel_idx) {
    std::string scope = "Agent 分组监控";
    if (active_tab_ == ProviderTab::Codex) scope = "Codex 分组监控";
    else if (active_tab_ == ProviderTab::Gemini) scope = "Gemini 分组监控";
    else if (active_tab_ == ProviderTab::Antigravity) scope = "Antigravity 分组监控";

    std::string title = scope + "  ·  组内排序: " + sort_mode_label(sort_mode_);
    tui::Color border_col = kBorderAcc;
    if (active_tab_ == ProviderTab::Gemini) border_col = kCyan;
    else if (active_tab_ == ProviderTab::Antigravity) border_col = kPurple;

    canvas.draw_box(x, y, w, h, st(border_col, kBgPanel), st(kFgPrimary, kBgPanel),
                    title, st(border_col, kBgPanel, true));

    int inner_x = x + 1;
    int inner_w = w - 2;
    int hdr_y = y + 1;
    int sep_y = y + 2;
    int row_start_y = y + 3;
    int visible_rows = std::max(0, h - 4);

    table_x_ = inner_x;
    table_y_ = y;
    table_w_ = inner_w;
    table_rows_y_ = row_start_y;
    table_visible_rows_ = visible_rows;

    if (rows.empty()) {
        int cy = y + h / 2 - 2;
        canvas.draw_text_center(inner_x, cy, inner_w, "当前暂无监控账号", st(kYellow, kBgPanel, true));
        canvas.draw_text_center(inner_x, cy + 2, inner_w,
                                "按 [a] 添加 Codex / Gemini / Antigravity 账号",
                                st(kFgSecond, kBgPanel));
        canvas.draw_text_center(inner_x, cy + 3, inner_w,
                                "也可以运行 cw --demo 预览三平台多账号看板",
                                st(kFgMuted, kBgPanel));
        return;
    }

    // Column geometry (shared by both group headers and account child rows for crisp vertical alignment!)
    const int col_tree = 5;     // "├─1★" or "▼ CDX"
    const int col_plan = 5;     // "ULTRA" / "PRO"
    const int col_stat = 8;     // "✗ 已限流"
    bool show_countdown = (inner_w >= 90);
    int bar_w = (inner_w >= 98) ? 10 : ((inner_w >= 80) ? 8 : 6);
    int col_p = bar_w + 5 + (show_countdown ? 7 : 0);
    int col_s = bar_w + 5 + (show_countdown ? 7 : 0);
    int fixed_w = col_tree + col_plan + col_p + col_s + col_stat + 7;
    int col_name = std::max(10, inner_w - fixed_w);

    const char* hdr_p = "主配额/5h";
    const char* hdr_s = "次配额/7d";
    if (active_tab_ == ProviderTab::Codex) { hdr_p = "5h 剩余"; hdr_s = "7d 剩余"; }
    else if (active_tab_ == ProviderTab::Gemini) { hdr_p = "Pro 剩余"; hdr_s = "Flash 剩余"; }
    else if (active_tab_ == ProviderTab::Antigravity) { hdr_p = "Gemini 5h"; hdr_s = "周 / 3P"; }

    int cx = inner_x + 1;
    canvas.draw_text(cx, hdr_y, "分组", st(kFgMuted, kBgPanel, true), col_tree);
    cx += col_tree + 1;
    canvas.draw_text(cx, hdr_y, "Agent / 账号备注", st(kFgMuted, kBgPanel, true), col_name);
    cx += col_name + 1;
    canvas.draw_text(cx, hdr_y, "套餐", st(kFgMuted, kBgPanel, true), col_plan);
    cx += col_plan + 1;
    canvas.draw_text(cx, hdr_y, hdr_p, st(kFgMuted, kBgPanel, true), col_p);
    cx += col_p + 1;
    canvas.draw_text(cx, hdr_y, hdr_s, st(kFgMuted, kBgPanel, true), col_s);
    cx += col_s + 1;
    canvas.draw_text(cx, hdr_y, "状态", st(kFgMuted, kBgPanel, true), col_stat);

    canvas.draw_hline(inner_x, sep_y, inner_w, st(kBorder, kBgPanel));

    if (visible_rows > 0) {
        if (sel_idx < scroll_offset_) scroll_offset_ = std::max(0, sel_idx);
        if (sel_idx >= scroll_offset_ + visible_rows) scroll_offset_ = sel_idx - visible_rows + 1;
        int max_scroll = std::max(0, static_cast<int>(rows.size()) - visible_rows);
        scroll_offset_ = std::clamp(scroll_offset_, 0, max_scroll);
    }

    for (int r = 0; r < visible_rows; ++r) {
        int idx = scroll_offset_ + r;
        if (idx >= static_cast<int>(rows.size())) break;
        const auto& row = rows[static_cast<size_t>(idx)];
        int ry = row_start_y + r;
        bool is_sel = (idx == sel_idx);

        if (row.is_group) {
            const auto& gs = row.group;
            bool collapsed = is_group_collapsed(gs.provider);
            tui::Color pcol = provider_color(gs.provider);
            tui::Color row_bg = is_sel ? kBgSelected : kBgGroup;
            canvas.fill_rect(inner_x, ry, inner_w, 1, st(kFgPrimary, row_bg));

            int rx = inner_x;
            if (is_sel) {
                canvas.put_glyph(rx, ry, "▎", 1, st(pcol, row_bg, true));
            }
            rx += 1;

            // Chevron + short tag
            std::string chev = collapsed ? "▸ " : "▼ ";
            canvas.draw_text(rx, ry, chev, st(pcol, row_bg, true), 2);
            canvas.draw_text(rx + 2, ry, provider_short_tag(gs.provider), st(pcol, row_bg, true), 3);
            rx += col_tree + 1;

            // Group title + count + active hint
            std::string gtitle = provider_display_name(gs.provider) + " (" + std::to_string(gs.total_count) + ")";
            if (!gs.active_alias.empty() && col_name >= 20) {
                gtitle += " · ★" + gs.active_alias;
            } else if (gs.total_count == 0) {
                gtitle += " · 按[a]添加";
            }
            canvas.draw_text(rx, ry, tui::truncate_display(gtitle, col_name),
                             st(pcol, row_bg, true), col_name);
            rx += col_name + 1;

            // Availability ratio in Plan column
            std::string avail_str = std::to_string(gs.available_count) + "/" + std::to_string(gs.total_count);
            canvas.draw_text(rx, ry, avail_str,
                             st(gs.available_count > 0 ? kGreen : kFgMuted, row_bg, true), col_plan);
            rx += col_plan + 1;

            // Group summary primary bar (best remaining across group)
            auto draw_group_bar = [&](double pct, int col_w) {
                if (pct < 0.0) {
                    canvas.draw_text(rx, ry, collapsed ? "已折叠" : "--", st(kFgMuted, row_bg), col_w);
                    return;
                }
                tui::Color bc = quota_color(pct, pct <= 0.1);
                canvas.draw_progress_bar(rx, ry, bar_w, pct / 100.0, bc, kBarEmpty, row_bg);
                char pbuf[16];
                std::snprintf(pbuf, sizeof(pbuf), "%3d%%", static_cast<int>(std::round(pct)));
                canvas.draw_text(rx + bar_w + 1, ry, pbuf, st(bc, row_bg, true), 4);
                if (show_countdown) {
                    canvas.draw_text(rx + bar_w + 6, ry, "最高", st(kFgMuted, row_bg), 6);
                }
            };

            draw_group_bar(gs.best_primary, col_p);
            rx += col_p + 1;

            draw_group_bar(gs.best_secondary, col_s);
            rx += col_s + 1;

            // Group state badge
            std::string gstat;
            tui::Color gstat_col = kFgMuted;
            if (gs.any_refreshing) {
                gstat = std::string(kSpinnerFrames[(frame_tick_ / 2) % 10]) + " 同步";
                gstat_col = kCyan;
            } else if (collapsed) {
                gstat = "▸ 折叠";
                gstat_col = kFgSecond;
            } else if (gs.total_count == 0) {
                gstat = "○ 空组";
                gstat_col = kFgMuted;
            } else {
                gstat = "▼ 展开";
                gstat_col = pcol;
            }
            canvas.draw_text(rx, ry, tui::truncate_display(gstat, col_stat), st(gstat_col, row_bg, true), col_stat);
            continue;
        }

        // --- Account child row ---
        const auto& ma = row.account;
        bool is_act = ma.record.is_active;
        tui::Color row_bg = is_sel ? kBgSelected : (is_act ? kBgActive : kBgPanel);
        canvas.fill_rect(inner_x, ry, inner_w, 1, st(kFgPrimary, row_bg));

        int rx = inner_x;
        if (is_sel) {
            canvas.put_glyph(rx, ry, "▎", 1, st(provider_color(ma.record.provider), row_bg, true));
        }
        rx += 1;

        // Tree branch connector + quick index + active star
        std::string branch = row.is_last_in_group ? "└─" : "├─";
        canvas.draw_text(rx, ry, branch, st(kFgMuted, row_bg), 2);
        std::string num_str = (row.quick_num > 0) ? std::to_string(row.quick_num) : "·";
        canvas.draw_text(rx + 2, ry, num_str, st(is_sel ? kBlue : kFgMuted, row_bg, is_sel), 1);
        if (is_act) {
            canvas.draw_text(rx + 3, ry, "★", st(kGreen, row_bg, true), 2);
        }
        rx += col_tree + 1;

        // Alias (+ subtle email)
        std::string label = ma.record.alias;
        if (col_name >= 24 && !ma.record.email.empty() && ma.record.email.find(label) == std::string::npos) {
            label += " · " + ma.record.email;
        }
        canvas.draw_text(rx, ry, tui::truncate_display(label, col_name),
                         st(is_act ? kGreen : kFgPrimary, row_bg, is_sel || is_act), col_name);
        rx += col_name + 1;

        // Plan
        std::string plan = upper_plan(ma.usage.plan_type.empty() ? ma.record.plan_type : ma.usage.plan_type);
        canvas.draw_text(rx, ry, tui::truncate_display(plan, col_plan),
                         st(plan_color(plan), row_bg, true), col_plan);
        rx += col_plan + 1;

        auto draw_win_col = [&](const RateWindow& win, bool available_quota, int col_w) {
            if (ma.fetch_state == FetchState::Loading && !ma.usage.valid) {
                std::string sp = std::string(kSpinnerFrames[(frame_tick_ / 2) % 10]) + " 查询中";
                canvas.draw_text(rx, ry, sp, st(kCyan, row_bg), col_w);
                return;
            }
            if (ma.fetch_state == FetchState::ApiKeyMode) {
                canvas.draw_text(rx, ry, "按量计费", st(kFgMuted, row_bg), col_w);
                return;
            }
            if (!ma.usage.valid || !ma.usage.has_rate_limit) {
                canvas.draw_text(rx, ry, "--", st(kFgMuted, row_bg), col_w);
                return;
            }
            if (!win.present) {
                if (available_quota) {
                    canvas.draw_progress_bar(rx, ry, bar_w, 1.0, kGreen, kBarEmpty, row_bg);
                    canvas.draw_text(rx + bar_w + 1, ry, "100%", st(kGreen, row_bg), 4);
                } else {
                    canvas.draw_text(rx, ry, "--", st(kFgMuted, row_bg), col_w);
                }
                return;
            }
            double rem = win.remaining_percent();
            bool hit = ma.usage.limit_reached && rem <= 0.1;
            tui::Color bar_c = quota_color(rem, hit);
            canvas.draw_progress_bar(rx, ry, bar_w, rem / 100.0, bar_c, kBarEmpty, row_bg);
            char pbuf[16];
            std::snprintf(pbuf, sizeof(pbuf), "%3d%%", static_cast<int>(std::round(rem)));
            canvas.draw_text(rx + bar_w + 1, ry, pbuf, st(bar_c, row_bg, true), 4);
            if (show_countdown) {
                std::string cd = format_countdown(win.reset_at, win.reset_after_seconds, ma.usage.fetched_at);
                canvas.draw_text(rx + bar_w + 6, ry, tui::truncate_display(cd, 6, ""),
                                 st(kFgMuted, row_bg), 6);
            }
        };

        draw_win_col(ma.usage.primary_window, !ma.usage.limit_reached, col_p);
        rx += col_p + 1;

        draw_win_col(ma.usage.secondary_window, false, col_s);
        rx += col_s + 1;

        std::string stat_text;
        tui::Color stat_col = kFgMuted;
        if (ma.refreshing) {
            stat_text = std::string(kSpinnerFrames[(frame_tick_ / 2) % 10]) + " 刷新中";
            stat_col = kCyan;
        } else if (ma.fetch_state == FetchState::ApiKeyMode) {
            stat_text = "◆ API";
            stat_col = kLime;
        } else if (ma.fetch_state == FetchState::AuthExpired) {
            stat_text = "! 需重登";
            stat_col = kPurple;
        } else if (ma.fetch_state == FetchState::Error) {
            stat_text = "✗ 异常";
            stat_col = kRed;
        } else if (!ma.usage.valid) {
            stat_text = "○ 待检测";
            stat_col = kFgMuted;
        } else if (ma.usage.limit_reached || !ma.usage.allowed || ma.primary_remaining() <= 0.1) {
            stat_text = "✗ 已限流";
            stat_col = kRed;
        } else if (ma.primary_remaining() < 20.0 || (ma.secondary_remaining() >= 0.0 && ma.secondary_remaining() < 20.0)) {
            stat_text = "▲ 偏低";
            stat_col = kYellow;
        } else {
            stat_text = "● 正常";
            stat_col = kGreen;
        }
        canvas.draw_text(rx, ry, tui::truncate_display(stat_text, col_stat), st(stat_col, row_bg, true), col_stat);
    }

    if (static_cast<int>(rows.size()) > visible_rows && visible_rows > 0) {
        std::string pg = " " + std::to_string(sel_idx + 1) + "/" + std::to_string(rows.size()) + " ";
        canvas.draw_text_right(x + 2, y + h - 1, w - 4, pg, st(kFgMuted, kBgPanel));
    }
}

void MonitorApp::render_group_inspector(tui::Canvas& canvas, int x, int y, int w, int h,
                                        const GroupSummary& gs) {
    tui::Color pcol = provider_color(gs.provider);
    canvas.draw_box(x, y, w, h, st(pcol, kBgPanel), st(kFgPrimary, kBgPanel),
                    provider_display_name(gs.provider) + " 分组概览", st(pcol, kBgPanel, true));

    int ix = x + 2;
    int iw = w - 4;
    int cy = y + 1;
    int max_y = y + h - 2;

    bool collapsed = is_group_collapsed(gs.provider);
    std::string pbadge = " " + provider_display_name(gs.provider) + " ";
    int bw_pill = canvas.draw_text(ix, cy, pbadge, st(kFgDark, pcol, true), iw);
    if (iw - bw_pill - 1 > 6) {
        std::string state_pill = collapsed ? " ▸ 已折叠 · 按 Enter 展开 " : " ▼ 已展开 · 按 Enter 折叠 ";
        canvas.draw_text(ix + bw_pill + 1, cy, state_pill,
                         st(collapsed ? kYellow : kGreen, kBgSelected, true), iw - bw_pill - 1);
    }
    cy += 2;

    auto draw_kv = [&](std::string_view k, std::string_view v, tui::Color val_color = kFgPrimary) {
        if (cy >= max_y) return;
        int kw = canvas.draw_text(ix, cy, k, st(kFgMuted, kBgPanel), 14);
        canvas.draw_text(ix + std::max(kw, 10), cy, tui::truncate_display(v, iw - std::max(kw, 10)),
                         st(val_color, kBgPanel, val_color != kFgSecond), iw - std::max(kw, 10));
        ++cy;
    };

    draw_kv("组内账号: ", std::to_string(gs.total_count) + " 个 (可用 " + std::to_string(gs.available_count) + ")",
            gs.available_count > 0 ? kGreen : kYellow);
    draw_kv("当前激活: ", gs.active_alias.empty() ? "无" : ("★ " + gs.active_alias),
            gs.active_alias.empty() ? kFgMuted : kGreen);
    draw_kv("凭证路径: ", monitor_.active_auth_path(gs.provider).string(), kFgSecond);

    if (cy < max_y) {
        canvas.draw_hline(ix, cy, iw, st(kBorder, kBgPanel));
        ++cy;
    }

    if (gs.members.empty()) {
        if (cy < max_y) {
            canvas.draw_text(ix, cy++, "该 Agent 分组下暂无账号。", st(kYellow, kBgPanel), iw);
        }
        if (cy < max_y) {
            canvas.draw_text(ix, cy++, "直接按 [a] 即可添加 " + provider_display_name(gs.provider) + " 账号。",
                             st(kFgSecond, kBgPanel), iw);
        }
    } else {
        if (cy < max_y) {
            canvas.draw_text(ix, cy++, "组内账号余量一览:", st(kFgMuted, kBgPanel, true), iw);
        }
        for (const auto& ma : gs.members) {
            if (cy + 2 > max_y) break;
            std::string name = (ma.record.is_active ? "★ " : "○ ") + ma.record.alias;
            canvas.draw_text(ix, cy, tui::truncate_display(name, iw - 12),
                             st(ma.record.is_active ? kGreen : kFgPrimary, kBgPanel, ma.record.is_active), iw - 12);

            double rem = ma.primary_remaining();
            if (rem >= 0.0) {
                int ri = static_cast<int>(std::round(rem));
                tui::Color c = quota_color(rem, ma.usage.limit_reached);
                canvas.draw_text_right(ix, cy, iw, "余 " + std::to_string(ri) + "%", st(c, kBgPanel, true));
                ++cy;
                canvas.draw_progress_bar(ix, cy, std::max(8, iw), rem / 100.0, c, kBarEmpty, kBgPanel);
                ++cy;
            } else {
                std::string st_txt = (ma.fetch_state == FetchState::AuthExpired) ? "! 需重登"
                                     : (ma.fetch_state == FetchState::Error ? "✗ 异常" : "--");
                canvas.draw_text_right(ix, cy, iw, st_txt, st(kRed, kBgPanel, true));
                cy += 2;
            }
        }
    }

    int act_y = y + h - 2;
    if (act_y >= cy) {
        std::string actions = "[Enter/Space]折展  [b]切组内最高  [r]刷新本组  [a]添加本组账号";
        canvas.draw_text(ix, act_y, tui::truncate_display(actions, iw), st(kFgMuted, kBgPanel), iw);
    }
}

void MonitorApp::render_inspector(tui::Canvas& canvas, int x, int y, int w, int h,
                                  const DisplayRow* selected_row) {
    if (selected_row && selected_row->is_group) {
        render_group_inspector(canvas, x, y, w, h, selected_row->group);
        return;
    }

    canvas.draw_box(x, y, w, h, st(kBorder, kBgPanel), st(kFgPrimary, kBgPanel),
                    "账号详情与配额窗口", st(kCyan, kBgPanel, true));

    int ix = x + 2;
    int iw = w - 4;
    int cy = y + 1;
    int max_y = y + h - 2;

    if (!selected_row) {
        canvas.draw_text_center(ix, y + h / 2, iw, "选择左侧账号查看详细配额", st(kFgMuted, kBgPanel));
        return;
    }

    const MonitoredAccount* sel = &selected_row->account;
    Provider prov = sel->record.provider;
    std::string pbadge = " " + provider_display_name(prov) + " ";
    int bw_pill = canvas.draw_text(ix, cy, pbadge, st(kFgDark, provider_color(prov), true), iw);
    if (iw - bw_pill - 1 > 6) {
        if (sel->record.is_active) {
            canvas.draw_text(ix + bw_pill + 1, cy, " ★ 当前生效中 ", st(kFgDark, kGreen, true), iw - bw_pill - 1);
        } else {
            canvas.draw_text(ix + bw_pill + 1, cy, " ○ 备用 · Enter一键切换 ",
                             st(kBlue, kBgSelected, true), iw - bw_pill - 1);
        }
    }
    cy += 2;

    auto draw_kv = [&](std::string_view k, std::string_view v, tui::Color val_color = kFgPrimary) {
        if (cy >= max_y) return;
        int kw = canvas.draw_text(ix, cy, k, st(kFgMuted, kBgPanel), 14);
        canvas.draw_text(ix + std::max(kw, 10), cy, tui::truncate_display(v, iw - std::max(kw, 10)),
                         st(val_color, kBgPanel, val_color != kFgSecond), iw - std::max(kw, 10));
        ++cy;
    };

    draw_kv("备注名称: ", sel->record.alias, kFgPrimary);
    std::string email = !sel->usage.email.empty() ? sel->usage.email : sel->record.email;
    draw_kv("账号邮箱: ", email.empty() ? "--" : email, kFgSecond);

    std::string plan = upper_plan(!sel->usage.plan_type.empty() ? sel->usage.plan_type : sel->record.plan_type);
    draw_kv("订阅套餐: ", plan, plan_color(plan));

    if (prov == Provider::Codex) {
        std::string acct_id = !sel->usage.account_id.empty() ? sel->usage.account_id : sel->record.account_id;
        draw_kv("Account : ", mask_id(acct_id), kFgSecond);
    } else {
        std::string proj = !sel->usage.project_id.empty() ? sel->usage.project_id : sel->record.project_id;
        draw_kv("Project : ", mask_id(proj), kFgSecond);
    }

    std::string tok_str;
    tui::Color tok_col = kFgSecond;
    if (sel->record.creds.is_api_key_mode()) {
        tok_str = "API Key 模式";
        tok_col = kLime;
    } else if (sel->record.creds.is_local_cli_mode()) {
        tok_str = "本机 CLI 会话 (agy/codexbar)";
        tok_col = kGreen;
    } else if (sel->record.token_exp > 0) {
        int64_t rem = sel->record.token_exp - now_unix_seconds();
        if (rem <= 0) {
            tok_str = sel->record.creds.refresh_token.empty() ? "已过期 (无 refresh_token)" : "已过期 (可自动刷新)";
            tok_col = kYellow;
        } else {
            tok_str = "有效 (余 " + format_countdown(sel->record.token_exp, 0, 0) + ")";
            tok_col = kGreen;
        }
    } else {
        tok_str = sel->record.creds.refresh_token.empty() ? "仅 access_token" : "OAuth (支持续期)";
    }
    draw_kv("凭证状态: ", tok_str, tok_col);
    draw_kv("最近同步: ", format_age(sel->usage.fetched_at), kFgMuted);

    if (cy < max_y) {
        canvas.draw_hline(ix, cy, iw, st(kBorder, kBgPanel));
        ++cy;
    }

    if (!sel->last_error.empty() &&
        (sel->fetch_state == FetchState::Error || sel->fetch_state == FetchState::AuthExpired ||
         sel->fetch_state == FetchState::ApiKeyMode)) {
        tui::Color ec = (sel->fetch_state == FetchState::ApiKeyMode) ? kCyan : kRed;
        auto lines = tui::wrap_display(sel->last_error, iw);
        for (const auto& line : lines) {
            if (cy >= max_y - 1) break;
            canvas.draw_text(ix, cy++, line, st(ec, kBgPanel), iw);
        }
        ++cy;
    }

    auto draw_gauge = [&](const std::string& label, const RateWindow& win, bool limit_hit, bool compact) {
        int need_rows = compact ? 2 : 3;
        if (cy + need_rows > max_y) return;
        double rem = win.remaining_percent();
        tui::Color col = quota_color(rem, limit_hit && rem <= 0.1);
        int rem_i = static_cast<int>(std::round(rem));
        int used_i = static_cast<int>(std::round(win.used_percent));

        canvas.draw_text(ix, cy, tui::truncate_display(label, iw - 18), st(kFgPrimary, kBgPanel, !compact), iw - 18);
        std::string pct_str = compact
                                  ? ("余 " + std::to_string(rem_i) + "%  " +
                                     format_countdown(win.reset_at, win.reset_after_seconds, sel->usage.fetched_at))
                                  : ("余 " + std::to_string(rem_i) + "% (已用 " + std::to_string(used_i) + "%)");
        canvas.draw_text_right(ix, cy, iw, pct_str, st(col, kBgPanel, true));
        ++cy;

        int bw = std::max(8, iw);
        canvas.draw_progress_bar(ix, cy, bw, rem / 100.0, col, kBarEmpty, kBgPanel);
        ++cy;

        if (!compact && cy < max_y) {
            std::string reset_info = "重置: " + format_local_reset(win.reset_at) +
                                     " (倒计时 " + format_countdown(win.reset_at, win.reset_after_seconds, sel->usage.fetched_at) + ")";
            canvas.draw_text(ix, cy, tui::truncate_display(reset_info, iw), st(kFgMuted, kBgPanel), iw);
            cy += 2;
        }
    };

    if (sel->usage.valid && sel->usage.has_rate_limit) {
        bool compact_extras = (sel->usage.additional_limits.size() >= 2 || (max_y - cy) < 16);

        if (sel->usage.primary_window.present) {
            draw_gauge(format_window_name(sel->usage.primary_window, prov, true),
                       sel->usage.primary_window, sel->usage.limit_reached, false);
        } else if (cy < max_y) {
            canvas.draw_text(ix, cy++, "主窗口: 100% 剩余 (当前周期尚未产生调用)", st(kGreen, kBgPanel), iw);
            ++cy;
        }

        if (sel->usage.secondary_window.present) {
            draw_gauge(format_window_name(sel->usage.secondary_window, prov, false),
                       sel->usage.secondary_window, sel->usage.limit_reached, false);
        }

        if (sel->usage.has_code_review && sel->usage.code_review_primary.present && cy + 2 <= max_y) {
            draw_gauge("代码审查 (Code Review)", sel->usage.code_review_primary, false, compact_extras);
        }

        if (!sel->usage.additional_limits.empty() && cy + 2 <= max_y) {
            const char* sub_hdr = (prov == Provider::Codex) ? "专项模型限额:" : "分模型 / 分组明细:";
            canvas.draw_text(ix, cy++, sub_hdr, st(kFgMuted, kBgPanel, true), iw);
            for (const auto& al : sel->usage.additional_limits) {
                if (cy + 2 > max_y) break;
                const RateWindow& w_use = al.primary_window.present ? al.primary_window : al.secondary_window;
                if (w_use.present) {
                    draw_gauge(al.title, w_use, al.limit_reached, true);
                }
            }
        }

        if (sel->usage.credits.present && cy < max_y - 1) {
            std::string cr_str;
            if (sel->usage.credits.unlimited) cr_str = "无限制 (Unlimited)";
            else if (sel->usage.credits.has_credits && !sel->usage.credits.balance.empty())
                cr_str = "余额 " + sel->usage.credits.balance;
            else
                cr_str = "无额外 Credits";
            draw_kv("Credits : ", cr_str, sel->usage.credits.has_credits ? kLime : kFgMuted);
        }
    }

    int act_y = y + h - 2;
    if (act_y >= cy) {
        std::string actions = "[Enter]切换  [←]折叠本组  [r]刷新  [t]刷Token  [e]改名  [d]删除";
        canvas.draw_text(ix, act_y, tui::truncate_display(actions, iw), st(kFgMuted, kBgPanel), iw);
    }
}

void MonitorApp::render_footer(tui::Canvas& canvas, const DisplayRow* selected_row) {
    int w = canvas.width();
    int h = canvas.height();
    int toast_y = h - 2;
    int keys_y = h - 1;

    canvas.fill_rect(0, toast_y, w, 1, st(kFgSecond, kBgCanvas));
    canvas.fill_rect(0, keys_y, w, 1, st(kFgPrimary, kBgHeader));

    bool has_toast = !toast_text_.empty() && std::chrono::steady_clock::now() < toast_expires_;
    if (has_toast) {
        tui::Color tc = kCyan;
        std::string prefix = "● ";
        if (toast_level_ == ToastLevel::Success) { tc = kGreen; prefix = "✓ "; }
        else if (toast_level_ == ToastLevel::Warning) { tc = kYellow; prefix = "▲ "; }
        else if (toast_level_ == ToastLevel::Error) { tc = kRed; prefix = "✗ "; }
        canvas.draw_text(1, toast_y, tui::truncate_display(prefix + toast_text_, w - 2),
                         st(tc, kBgCanvas, true), w - 2);
    } else {
        Provider p = selected_row ? selected_row->provider
                                  : active_provider_filter().value_or(Provider::Codex);
        std::string hint = provider_display_name(p) + " 凭证: " + monitor_.active_auth_path(p).string() +
                           "  |  多账号库: " + monitor_.vault_dir().string();
        canvas.draw_text(1, toast_y, tui::truncate_display(hint, w - 2), st(kFgMuted, kBgCanvas), w - 2);
    }

    struct KeyHint { const char* key; const char* desc; };
    const KeyHint hints[] = {
        {"↑↓", "选择"},
        {"Enter", "切换/折展"},
        {"Space/←→", "折叠组"},
        {"c", "全折展"},
        {"1-9", "直切"},
        {"b", "最高余量"},
        {"a", "添加"},
        {"R", "全刷"},
        {"?", "帮助"},
        {"q", "退出"},
    };
    int kx = 1;
    for (const auto& kh : hints) {
        int need = tui::display_width(kh.key) + tui::display_width(kh.desc) + 4;
        if (kx + need >= w) break;
        kx += canvas.draw_text(kx, keys_y, " " + std::string(kh.key) + " ", st(kFgDark, kBlue, true));
        kx += canvas.draw_text(kx, keys_y, std::string(kh.desc) + " ", st(kFgSecond, kBgHeader));
    }
}

void MonitorApp::render_modal(tui::Canvas& canvas) {
    canvas.dim_backdrop(kBgDim);
    int w = canvas.width();
    int h = canvas.height();

    auto draw_input_field = [&](int fx, int fy, int fw, const std::string& label,
                                const tui::TextInput& inp, bool focused, const std::string& placeholder) {
        canvas.draw_text(fx, fy, label, st(focused ? kBlue : kFgSecond, kBgModal, focused), fw);
        tui::Color ibg = focused ? kBgInputFoc : kBgInput;
        inp.render(canvas, fx, fy + 1, fw, focused, placeholder,
                   st(kFgPrimary, ibg, false), st(kFgMuted, ibg), st(kFgPrimary, ibg));
    };

    std::string pname = provider_display_name(add_provider_);
    tui::Color pcol = provider_color(add_provider_);

    switch (modal_) {
        case ModalKind::AddProvider: {
            int mw = std::min(68, w - 4);
            int mh = 12;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderAcc, kBgModal), st(kFgPrimary, kBgModal),
                            "选择要添加的 Agent 分组", st(kBlue, kBgModal, true));

            struct ProvOpt { const char* title; const char* desc; tui::Color col; };
            const ProvOpt opts[] = {
                {"1. OpenAI Codex", "   监测 5h/7d 与 Code Review 余量，一键切换 ~/.codex/auth.json", kBlue},
                {"2. Google Gemini CLI", "   监测 Pro / Flash 各模型配额，一键切换 ~/.gemini/oauth_creds.json", kCyan},
                {"3. Google Antigravity", "   监测 Gemini 5h/7d 与 Claude/GPT 组配额及分模型余量", kPurple},
            };
            int ry = my + 2;
            for (int i = 0; i < 3; ++i) {
                bool sel = (i == add_provider_idx_);
                tui::Color bg = sel ? kBgSelected : kBgModal;
                canvas.fill_rect(mx + 2, ry, mw - 4, 2, st(kFgPrimary, bg));
                canvas.draw_text(mx + 3, ry, tui::truncate_display(opts[i].title, mw - 6),
                                 st(sel ? opts[i].col : kFgPrimary, bg, sel), mw - 6);
                canvas.draw_text(mx + 3, ry + 1, tui::truncate_display(opts[i].desc, mw - 6),
                                 st(kFgMuted, bg), mw - 6);
                ry += 2;
            }
            canvas.draw_text(mx + 3, my + mh - 2, "[↑↓/1-3] 选择平台   [Enter] 下一步   [Esc] 取消",
                             st(kFgMuted, kBgModal), mw - 6);
            break;
        }

        case ModalKind::AddMenu: {
            int mw = std::min(70, w - 4);
            int mh = 13;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(pcol, kBgModal), st(kFgPrimary, kBgModal),
                            "添加 " + pname + " 账号", st(pcol, kBgModal, true));

            std::string cur_path = monitor_.active_auth_path(add_provider_).string();
            std::string port_str = (add_provider_ == Provider::Codex) ? "1455" : "1456";
            std::string opts[4] = {
                "1. 浏览器 OAuth 登录添加 (自动回调 localhost:" + port_str + ")",
                "2. 导入当前激活凭证 (" + monitor_.active_auth_path(add_provider_).filename().string() + ")",
                "3. 从本地 JSON 凭证文件路径导入",
                "4. 手动粘贴凭证 JSON 或 Access Token",
            };
            std::string descs[4] = {
                "   打开浏览器授权并独立入库，不覆盖当前生效账号",
                "   直接读取 " + cur_path,
                (add_provider_ == Provider::Antigravity)
                    ? "   可导入 Antigravity 或 ~/.gemini/oauth_creds.json 凭证文件"
                    : "   导入任意路径备份的凭证 JSON 文件",
                "   支持 Bracketed Paste 直接粘贴完整 JSON 或 Bearer Token",
            };
            int ry = my + 2;
            for (int i = 0; i < 4; ++i) {
                bool sel = (i == add_menu_idx_);
                tui::Color bg = sel ? kBgSelected : kBgModal;
                canvas.fill_rect(mx + 2, ry, mw - 4, 2, st(kFgPrimary, bg));
                canvas.draw_text(mx + 3, ry, tui::truncate_display(opts[i], mw - 6),
                                 st(sel ? kGreen : kFgPrimary, bg, sel), mw - 6);
                canvas.draw_text(mx + 3, ry + 1, tui::truncate_display(descs[i], mw - 6),
                                 st(kFgMuted, bg), mw - 6);
                ry += 2;
            }
            canvas.draw_text(mx + 3, my + mh - 2, "[↑↓/1-4] 选择方式   [Enter] 下一步   [Esc] 取消",
                             st(kFgMuted, kBgModal), mw - 6);
            break;
        }

        case ModalKind::AddOAuthAlias: {
            int mw = std::min(66, w - 4);
            int mh = 10;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(pcol, kBgModal), st(kFgPrimary, kBgModal),
                            pname + " 浏览器 OAuth 登录", st(pcol, kBgModal, true));
            canvas.draw_text(mx + 3, my + 2,
                             "按下 Enter 后将自动打开浏览器进行 " + pname + " 账号授权。",
                             st(kFgSecond, kBgModal), mw - 6);
            draw_input_field(mx + 3, my + 4, mw - 6, "账号备注名称 (可留空自动读取邮箱前缀):",
                             field_alias_, true, "例如: 主号 / 公司号 / 备用号");
            if (!modal_error_.empty()) {
                canvas.draw_text(mx + 3, my + 7, tui::truncate_display(modal_error_, mw - 6),
                                 st(kRed, kBgModal), mw - 6);
            }
            canvas.draw_text(mx + 3, my + mh - 2, "[Enter] 启动浏览器登录   [Esc] 取消",
                             st(kFgMuted, kBgModal), mw - 6);
            break;
        }

        case ModalKind::AddOAuthWait: {
            int mw = std::min(78, w - 4);
            int mh = 16;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderOk, kBgModal), st(kFgPrimary, kBgModal),
                            "等待 " + pname + " OAuth 授权", st(kGreen, kBgModal, true));

            OAuthSnapshot snap = oauth_ ? oauth_->snapshot() : OAuthSnapshot{};
            std::string sp = std::string(kSpinnerFrames[(frame_tick_ / 2) % 10]) + " ";
            tui::Color st_col = (snap.state == OAuthState::Failed) ? kRed : kCyan;
            std::string msg = (snap.state == OAuthState::Failed) ? snap.error_message : (sp + snap.status_message);
            canvas.draw_text(mx + 3, my + 2, tui::truncate_display(msg, mw - 6), st(st_col, kBgModal, true), mw - 6);

            canvas.draw_text(mx + 3, my + 4, "授权链接 (若浏览器未自动打开或远程 SSH，可复制访问):",
                             st(kFgMuted, kBgModal), mw - 6);
            auto url_lines = tui::wrap_display(snap.authorize_url, mw - 6);
            for (int i = 0; i < 3 && i < static_cast<int>(url_lines.size()); ++i) {
                canvas.draw_text(mx + 3, my + 5 + i, url_lines[static_cast<size_t>(i)],
                                 st(kBlue, kBgInput), mw - 6);
            }

            draw_input_field(mx + 3, my + 9, mw - 6,
                             "远程/备选: 粘贴跳转后的回调 URL (" + snap.redirect_uri + "?code=...):",
                             field_callback_, true, snap.redirect_uri + "?code=...");

            std::string err = !modal_error_.empty() ? modal_error_ : snap.error_message;
            if (!err.empty()) {
                canvas.draw_text(mx + 3, my + 12, tui::truncate_display(err, mw - 6), st(kRed, kBgModal), mw - 6);
            }
            canvas.draw_text(mx + 3, my + mh - 2,
                             "[Ctrl+R] 重新打开浏览器   [Enter] 提交手动回调URL   [Esc] 取消",
                             st(kFgMuted, kBgModal), mw - 6);
            break;
        }

        case ModalKind::AddCurrent: {
            int mw = std::min(68, w - 4);
            int mh = 10;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(pcol, kBgModal), st(kFgPrimary, kBgModal),
                            "导入当前激活 " + pname + " 账号", st(pcol, kBgModal, true));
            canvas.draw_text(mx + 3, my + 2,
                             tui::truncate_display("读取路径: " + monitor_.active_auth_path(add_provider_).string(), mw - 6),
                             st(kFgSecond, kBgModal), mw - 6);
            draw_input_field(mx + 3, my + 4, mw - 6, "账号备注名称 (可选):",
                             field_alias_, true, "留空则自动使用邮箱前缀");
            if (!modal_error_.empty()) {
                canvas.draw_text(mx + 3, my + 7, tui::truncate_display(modal_error_, mw - 6), st(kRed, kBgModal), mw - 6);
            }
            canvas.draw_text(mx + 3, my + mh - 2, "[Enter] 确认导入   [Esc] 取消", st(kFgMuted, kBgModal), mw - 6);
            break;
        }

        case ModalKind::AddFile: {
            int mw = std::min(72, w - 4);
            int mh = 12;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(pcol, kBgModal), st(kFgPrimary, kBgModal),
                            "从文件导入 " + pname + " 账号", st(pcol, kBgModal, true));
            draw_input_field(mx + 3, my + 2, mw - 6, "凭证 JSON 文件路径 (支持 ~ 展开):",
                             field_path_, form_focus_ == 0, "~/.gemini/oauth_creds.json");
            draw_input_field(mx + 3, my + 5, mw - 6, "账号备注名称 (可选):",
                             field_alias_, form_focus_ == 1, "例如: 备用 Pro");
            if (!modal_error_.empty()) {
                canvas.draw_text(mx + 3, my + 8, tui::truncate_display(modal_error_, mw - 6), st(kRed, kBgModal), mw - 6);
            }
            canvas.draw_text(mx + 3, my + mh - 2, "[Tab/↑↓] 切换输入框   [Enter] 导入   [Esc] 取消",
                             st(kFgMuted, kBgModal), mw - 6);
            break;
        }

        case ModalKind::AddManual: {
            int mw = std::min(76, w - 4);
            int mh = 17;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(pcol, kBgModal), st(kFgPrimary, kBgModal),
                            "手动添加 " + pname + " 凭证", st(pcol, kBgModal, true));
            draw_input_field(mx + 3, my + 2, mw - 6, "账号备注 (可选):",
                             field_alias_, form_focus_ == 0, "例如: " + pname + " 备用号");
            draw_input_field(mx + 3, my + 5, mw - 6, "完整凭证 JSON 或 access_token (必填 · 支持直接粘贴):",
                             field_token_, form_focus_ == 1,
                             (add_provider_ == Provider::Codex) ? "{\"tokens\":{...}} 或 eyJhbGci..." : "{\"access_token\":...} 或 ya29....");
            draw_input_field(mx + 3, my + 8, mw - 6, "refresh_token (可选，用于过期自动续期):",
                             field_refresh_, form_focus_ == 2,
                             (add_provider_ == Provider::Codex) ? "rt_..." : "1//0...");
            draw_input_field(mx + 3, my + 11, mw - 6,
                             (add_provider_ == Provider::Codex)
                                 ? "ChatGPT-Account-Id (可选，留空自动从 JWT 提取):"
                                 : "Google Cloud Project ID (可选，留空自动查询):",
                             field_account_id_, form_focus_ == 3,
                             (add_provider_ == Provider::Codex) ? "org-... 或 uuid" : "gen-lang-client-...");
            if (!modal_error_.empty()) {
                canvas.draw_text(mx + 3, my + 14, tui::truncate_display(modal_error_, mw - 6), st(kRed, kBgModal), mw - 6);
            }
            canvas.draw_text(mx + 3, my + mh - 2, "[Tab/↑↓] 切换字段   [Enter] 保存并检测余量   [Esc] 取消",
                             st(kFgMuted, kBgModal), mw - 6);
            break;
        }

        case ModalKind::Rename: {
            int mw = std::min(58, w - 4);
            int mh = 9;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderAcc, kBgModal), st(kFgPrimary, kBgModal),
                            "修改账号备注", st(kBlue, kBgModal, true));
            draw_input_field(mx + 3, my + 2, mw - 6, "新的备注名称:",
                             field_alias_, true, "输入备注名称");
            if (!modal_error_.empty()) {
                canvas.draw_text(mx + 3, my + 5, tui::truncate_display(modal_error_, mw - 6), st(kRed, kBgModal), mw - 6);
            }
            canvas.draw_text(mx + 3, my + mh - 2, "[Enter] 保存   [Esc] 取消", st(kFgMuted, kBgModal), mw - 6);
            break;
        }

        case ModalKind::DeleteConfirm: {
            int mw = std::min(64, w - 4);
            int mh = 10;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderErr, kBgModal), st(kFgPrimary, kBgModal),
                            "确认移除账号", st(kRed, kBgModal, true));
            canvas.draw_text(mx + 3, my + 2, "确定要从监测列表中移除以下账号吗？", st(kFgPrimary, kBgModal), mw - 6);
            canvas.draw_text(mx + 3, my + 4, tui::truncate_display("▸ " + delete_target_label_, mw - 6),
                             st(kYellow, kBgModal, true), mw - 6);
            canvas.draw_text(mx + 3, my + 6, "注: 仅从账号库移除，不会删除系统生效凭证文件。",
                             st(kFgMuted, kBgModal), mw - 6);
            canvas.draw_text(mx + 3, my + mh - 2, "[y/Enter] 确认移除   [n/Esc] 取消",
                             st(kFgSecond, kBgModal, true), mw - 6);
            break;
        }

        case ModalKind::Help: {
            int mw = std::min(76, w - 4);
            int mh = std::min(23, h - 2);
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderAcc, kBgModal), st(kFgPrimary, kBgModal),
                            "快捷键与分组说明 (agnet-monitor)", st(kCyan, kBgModal, true));

            const std::pair<const char*, const char*> rows[] = {
                {"↑ / ↓ 或 j / k", "在分组行与账号行间上下移动（支持鼠标点击/滚轮）"},
                {"Enter (分组行/账号行)", "分组行：展开或折叠该组；账号行：一键切换生效账号"},
                {"Space / ← / →", "折叠或展开当前所属 Agent 分组"},
                {"c (或 z)", "一键全部折叠 / 全部展开所有 Agent 分组"},
                {"Tab / Shift+Tab", "切换顶部平台过滤视图 (全部 / Codex / Gemini / AGY)"},
                {"数字键 1 - 9", "一键直达切换当前已展开列表的第 1~9 号账号"},
                {"b", "自动切换至当前 Agent 分组内余量最高的可用账号"},
                {"a", "添加账号（在分组行按 a 直接添加该 Agent 账号）"},
                {"r / R / t", "刷新当前账号或分组 / 全刷 / 强制刷新 Token"},
                {"e / d / o / p / q", "改名 / 删除 / 组内排序 / 暂停轮询 / 退出"},
            };
            int ry = my + 2;
            for (const auto& [k, v] : rows) {
                if (ry >= my + mh - 5) break;
                canvas.draw_text(mx + 3, ry, k, st(kBlue, kBgModal, true), 22);
                canvas.draw_text(mx + 26, ry, tui::truncate_display(v, mw - 29), st(kFgPrimary, kBgModal), mw - 29);
                ++ry;
            }
            if (my + mh - 5 > ry) {
                canvas.draw_hline(mx + 2, my + mh - 5, mw - 4, st(kBorder, kBgModal));
                canvas.draw_text(mx + 3, my + mh - 4,
                                 tui::truncate_display("Codex: " + monitor_.active_auth_path(Provider::Codex).string() +
                                                       "  |  Gemini: " + monitor_.active_auth_path(Provider::Gemini).string(), mw - 6),
                                 st(kFgMuted, kBgModal), mw - 6);
                canvas.draw_text(mx + 3, my + mh - 3,
                                 tui::truncate_display("AGY  : " + monitor_.active_auth_path(Provider::Antigravity).string(), mw - 6),
                                 st(kFgMuted, kBgModal), mw - 6);
            }
            canvas.draw_text(mx + 3, my + mh - 2, "[Enter / Esc / ?] 关闭帮助", st(kFgMuted, kBgModal), mw - 6);
            break;
        }

        case ModalKind::None:
            break;
    }
}

} // namespace codex
