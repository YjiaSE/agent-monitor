#include "app.hpp"
#include "crypto.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace codex {

namespace {

// Modern TokyoNight-inspired high-contrast palette
constexpr tui::Color kBgCanvas   = tui::Color::Rgb(18, 21, 31);
constexpr tui::Color kBgPanel    = tui::Color::Rgb(24, 28, 42);
constexpr tui::Color kBgHeader   = tui::Color::Rgb(28, 33, 50);
constexpr tui::Color kBgSelected = tui::Color::Rgb(42, 52, 79);
constexpr tui::Color kBgActive   = tui::Color::Rgb(25, 42, 42);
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

MonitorApp::MonitorApp(QuotaMonitor& monitor, int refresh_interval_sec)
    : monitor_(monitor),
      refresh_interval_sec_(std::max(10, refresh_interval_sec)),
      last_auto_refresh_(std::chrono::steady_clock::now()) {}

std::string MonitorApp::sort_mode_label(SortMode m) {
    switch (m) {
        case SortMode::Default: return "默认";
        case SortMode::ActiveFirst: return "激活优先";
        case SortMode::PrimaryDesc: return "5h余量↓";
        case SortMode::SecondaryDesc: return "周余量↓";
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

std::string MonitorApp::format_window_name(int64_t seconds, bool is_primary) {
    if (seconds == 18000) return "5小时窗口 (5h)";
    if (seconds == 604800) return "每周窗口 (7d)";
    if (seconds == 86400) return "24小时窗口 (1d)";
    if (seconds > 0) {
        if (seconds % 86400 == 0) {
            return std::to_string(seconds / 86400) + "天窗口";
        }
        if (seconds % 3600 == 0) {
            return std::to_string(seconds / 3600) + "小时窗口";
        }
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
    if (id.size() <= 14) return id;
    return id.substr(0, 6) + "…" + id.substr(id.size() - 6);
}

std::string MonitorApp::upper_plan(const std::string& plan) {
    if (plan.empty()) return "--";
    std::string p = plan;
    for (char& c : p) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    if (p == "ENTERPRISE") return "ENT";
    return p;
}

tui::Color MonitorApp::quota_color(double remaining_pct, bool limit_reached) {
    if (limit_reached || remaining_pct < 20.0) return kRed;
    if (remaining_pct < 50.0) return kYellow;
    return kGreen;
}

tui::Color MonitorApp::plan_color(const std::string& plan) {
    std::string p = upper_plan(plan);
    if (p == "PRO") return kPurple;
    if (p == "PLUS") return kBlue;
    if (p == "TEAM") return kCyan;
    if (p == "ENT") return kYellow;
    if (p == "API") return kLime;
    return kFgMuted;
}

std::vector<MonitoredAccount> MonitorApp::current_sorted_accounts() const {
    auto list = monitor_.snapshot_accounts();
    switch (sort_mode_) {
        case SortMode::Default:
            break;
        case SortMode::ActiveFirst:
            std::stable_sort(list.begin(), list.end(),
                             [](const MonitoredAccount& a, const MonitoredAccount& b) {
                                 return a.record.is_active && !b.record.is_active;
                             });
            break;
        case SortMode::PrimaryDesc:
            std::stable_sort(list.begin(), list.end(),
                             [](const MonitoredAccount& a, const MonitoredAccount& b) {
                                 double pa = a.is_available() ? a.primary_remaining() : -2.0;
                                 double pb = b.is_available() ? b.primary_remaining() : -2.0;
                                 return pa > pb;
                             });
            break;
        case SortMode::SecondaryDesc:
            std::stable_sort(list.begin(), list.end(),
                             [](const MonitoredAccount& a, const MonitoredAccount& b) {
                                 double sa = a.is_available() ? a.secondary_remaining() : -2.0;
                                 double sb = b.is_available() ? b.secondary_remaining() : -2.0;
                                 return sa > sb;
                             });
            break;
    }
    return list;
}

int MonitorApp::find_selected_index(const std::vector<MonitoredAccount>& list) const {
    if (list.empty()) return -1;
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].record.id == selected_id_) return static_cast<int>(i);
    }
    return 0;
}

void MonitorApp::ensure_selection_valid(const std::vector<MonitoredAccount>& list) {
    if (list.empty()) {
        selected_id_.clear();
        scroll_offset_ = 0;
        return;
    }
    for (const auto& a : list) {
        if (a.record.id == selected_id_) return;
    }
    // Default to active account if present, else first
    for (const auto& a : list) {
        if (a.record.is_active) {
            selected_id_ = a.record.id;
            return;
        }
    }
    selected_id_ = list.front().record.id;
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
        auto id = monitor_.add_from_auth_json(*snap.auth_json, snap.alias, &msg);
        oauth_->cancel();
        oauth_.reset();
        modal_ = ModalKind::None;
        modal_error_.clear();
        if (id) {
            selected_id_ = *id;
            show_toast(msg, ToastLevel::Success, 6);
        } else {
            show_toast(msg, ToastLevel::Error, 6);
        }
    }
}

int MonitorApp::run() {
    tui::Terminal term;
    if (!term.enter()) {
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
        show_toast("当前为演示模式 (--demo)，切换操作仅在内存中模拟，不会改动 ~/.codex/auth.json",
                   ToastLevel::Info, 8);
    }

    while (running_ && !tui::Terminal::terminate_requested()) {
        ++frame_tick_;
        poll_oauth_progress();

        // Auto-refresh timer
        auto now_tp = std::chrono::steady_clock::now();
        if (auto_refresh_enabled_ && modal_ == ModalKind::None) {
            auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now_tp - last_auto_refresh_).count();
            if (elapsed >= refresh_interval_sec_) {
                monitor_.refresh_all();
                last_auto_refresh_ = now_tp;
            }
        }

        auto list = current_sorted_accounts();
        ensure_selection_valid(list);

        if (w != canvas.width() || h != canvas.height()) {
            canvas.resize(w, h);
        }
        render_frame(canvas, list);
        term.flush(canvas.render_ansi());

        auto ev = term.poll_event(80);
        if (ev) {
            if (ev->code == tui::KeyCode::Resize) {
                term.query_size(w, h);
            } else {
                handle_event(*ev, list);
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
    auto list = current_sorted_accounts();
    ensure_selection_valid(list);
    render_frame(canvas, list);
    return canvas.render_ansi();
}

void MonitorApp::handle_event(const tui::InputEvent& ev, const std::vector<MonitoredAccount>& list) {
    if (ev.code == tui::KeyCode::CtrlC) {
        running_ = false;
        return;
    }
    if (modal_ != ModalKind::None) {
        handle_modal_event(ev);
    } else {
        handle_main_event(ev, list);
    }
}

void MonitorApp::handle_main_event(const tui::InputEvent& ev, const std::vector<MonitoredAccount>& list) {
    int sel = find_selected_index(list);

    auto move_sel = [&](int delta) {
        if (list.empty()) return;
        int next = std::clamp(sel + delta, 0, static_cast<int>(list.size()) - 1);
        selected_id_ = list[static_cast<size_t>(next)].record.id;
    };

    switch (ev.code) {
        case tui::KeyCode::Up:
        case tui::KeyCode::MouseWheelUp:
            move_sel(-1);
            return;
        case tui::KeyCode::Down:
        case tui::KeyCode::MouseWheelDown:
            move_sel(1);
            return;
        case tui::KeyCode::PageUp:
            move_sel(-5);
            return;
        case tui::KeyCode::PageDown:
            move_sel(5);
            return;
        case tui::KeyCode::Home:
            if (!list.empty()) selected_id_ = list.front().record.id;
            return;
        case tui::KeyCode::End:
            if (!list.empty()) selected_id_ = list.back().record.id;
            return;
        case tui::KeyCode::Enter: {
            if (sel >= 0 && sel < static_cast<int>(list.size())) {
                std::string msg;
                bool ok = monitor_.switch_to_account(list[static_cast<size_t>(sel)].record.id, &msg);
                show_toast(msg, ok ? ToastLevel::Success : ToastLevel::Error, 5);
            }
            return;
        }
        case tui::KeyCode::MouseClick: {
            if (ev.mouse_button == 0 && !list.empty() &&
                ev.mouse_x >= table_x_ && ev.mouse_x < table_x_ + table_w_ &&
                ev.mouse_y >= table_rows_y_ && ev.mouse_y < table_rows_y_ + table_visible_rows_) {
                int idx = scroll_offset_ + (ev.mouse_y - table_rows_y_);
                if (idx >= 0 && idx < static_cast<int>(list.size())) {
                    std::string clicked_id = list[static_cast<size_t>(idx)].record.id;
                    auto now_tp = std::chrono::steady_clock::now();
                    auto dt_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now_tp - last_click_time_).count();
                    if (clicked_id == last_click_id_ && dt_ms <= 450) {
                        std::string msg;
                        bool ok = monitor_.switch_to_account(clicked_id, &msg);
                        show_toast(msg, ok ? ToastLevel::Success : ToastLevel::Error, 5);
                        last_click_id_.clear();
                    } else {
                        selected_id_ = clicked_id;
                        last_click_id_ = clicked_id;
                        last_click_time_ = now_tp;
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
            if (ch == 's' || ch == 'S') {
                if (sel >= 0 && sel < static_cast<int>(list.size())) {
                    std::string msg;
                    bool ok = monitor_.switch_to_account(list[static_cast<size_t>(sel)].record.id, &msg);
                    show_toast(msg, ok ? ToastLevel::Success : ToastLevel::Error, 5);
                }
                return;
            }
            if (ch >= '1' && ch <= '9') {
                size_t idx = static_cast<size_t>(ch - '1');
                if (idx < list.size()) {
                    selected_id_ = list[idx].record.id;
                    std::string msg;
                    bool ok = monitor_.switch_to_account(list[idx].record.id, &msg);
                    show_toast(msg, ok ? ToastLevel::Success : ToastLevel::Error, 5);
                }
                return;
            }
            if (ch == 'b' || ch == 'B') {
                std::string msg;
                auto best_id = monitor_.switch_to_best_account(&msg);
                if (best_id) selected_id_ = *best_id;
                show_toast(msg, best_id ? ToastLevel::Success : ToastLevel::Warning, 5);
                return;
            }
            if (ch == 'r') {
                if (sel >= 0 && sel < static_cast<int>(list.size())) {
                    monitor_.refresh_account(list[static_cast<size_t>(sel)].record.id);
                    show_toast("正在刷新选中账号用量: " + list[static_cast<size_t>(sel)].record.alias,
                               ToastLevel::Info, 3);
                }
                return;
            }
            if (ch == 'R') {
                monitor_.refresh_all();
                last_auto_refresh_ = std::chrono::steady_clock::now();
                show_toast("已触发全部账号并发用量刷新", ToastLevel::Info, 3);
                return;
            }
            if (ch == 't' || ch == 'T') {
                if (sel >= 0 && sel < static_cast<int>(list.size())) {
                    monitor_.force_refresh_token(list[static_cast<size_t>(sel)].record.id);
                    show_toast("正在刷新 OAuth Token: " + list[static_cast<size_t>(sel)].record.alias,
                               ToastLevel::Info, 4);
                }
                return;
            }
            if (ch == 'p' || ch == 'P') {
                auto_refresh_enabled_ = !auto_refresh_enabled_;
                last_auto_refresh_ = std::chrono::steady_clock::now();
                show_toast(auto_refresh_enabled_ ? "已恢复自动轮询刷新" : "已暂停自动轮询刷新",
                           ToastLevel::Info, 3);
                return;
            }
            if (ch == '+' || ch == '=') {
                refresh_interval_sec_ = std::min(600, refresh_interval_sec_ + 15);
                show_toast("自动刷新间隔调整为 " + std::to_string(refresh_interval_sec_) + " 秒",
                           ToastLevel::Info, 3);
                return;
            }
            if (ch == '-') {
                refresh_interval_sec_ = std::max(15, refresh_interval_sec_ - 15);
                show_toast("自动刷新间隔调整为 " + std::to_string(refresh_interval_sec_) + " 秒",
                           ToastLevel::Info, 3);
                return;
            }
            if (ch == 'o' || ch == 'O') {
                sort_mode_ = static_cast<SortMode>((static_cast<int>(sort_mode_) + 1) % 4);
                show_toast("排序方式切换为: " + sort_mode_label(sort_mode_), ToastLevel::Info, 3);
                return;
            }
            if (ch == 'a' || ch == 'A') {
                modal_ = ModalKind::AddMenu;
                add_menu_idx_ = 0;
                modal_error_.clear();
                return;
            }
            if (ch == 'e' || ch == 'E') {
                if (sel >= 0 && sel < static_cast<int>(list.size())) {
                    modal_ = ModalKind::Rename;
                    field_alias_.set(list[static_cast<size_t>(sel)].record.alias);
                    modal_error_.clear();
                }
                return;
            }
            if (ch == 'd' || ch == 'D') {
                if (sel >= 0 && sel < static_cast<int>(list.size())) {
                    modal_ = ModalKind::DeleteConfirm;
                    delete_target_id_ = list[static_cast<size_t>(sel)].record.id;
                    delete_target_label_ = list[static_cast<size_t>(sel)].record.alias;
                    if (!list[static_cast<size_t>(sel)].record.email.empty()) {
                        delete_target_label_ += " (" + list[static_cast<size_t>(sel)].record.email + ")";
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

        case ModalKind::AddMenu: {
            auto open_choice = [&](int idx) {
                modal_error_.clear();
                form_focus_ = 0;
                field_alias_.clear();
                field_path_.set(monitor_.active_auth_path().string());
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
                if (c >= '1' && c <= '4') {
                    open_choice(c - '1');
                }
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
                oauth_->start(field_alias_.value, true);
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
                auto id = monitor_.import_current_active(field_alias_.value, &msg);
                if (id) {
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
            if (ev.code == tui::KeyCode::Tab || ev.code == tui::KeyCode::Down) {
                form_focus_ = (form_focus_ + 1) % 2;
                return;
            }
            if (ev.code == tui::KeyCode::BackTab || ev.code == tui::KeyCode::Up) {
                form_focus_ = (form_focus_ + 1) % 2;
                return;
            }
            if (ev.code == tui::KeyCode::Enter) {
                if (form_focus_ == 0 && !field_path_.value.empty()) {
                    form_focus_ = 1;
                    return;
                }
                std::string msg;
                auto id = monitor_.import_from_file(field_path_.value, field_alias_.value, &msg);
                if (id) {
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
                auto id = monitor_.add_manual(field_alias_.value, field_token_.value,
                                              field_refresh_.value, field_account_id_.value, &msg);
                if (id) {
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

void MonitorApp::render_frame(tui::Canvas& canvas, const std::vector<MonitoredAccount>& list) {
    canvas.clear(st(kFgPrimary, kBgCanvas));
    int w = canvas.width();
    int h = canvas.height();

    if (w < 60 || h < 16) {
        canvas.draw_text_center(0, h / 2 - 1, w, "终端窗口过小，请放大至至少 60×16", st(kYellow, kBgCanvas, true));
        canvas.draw_text_center(0, h / 2 + 1, w, "当前尺寸: " + std::to_string(w) + "×" + std::to_string(h), st(kFgMuted, kBgCanvas));
        return;
    }

    render_header(canvas, list);

    int body_y = 3;
    int body_h = std::max(8, h - 5);
    int sel_idx = find_selected_index(list);
    const MonitoredAccount* selected = (sel_idx >= 0 && sel_idx < static_cast<int>(list.size()))
                                           ? &list[static_cast<size_t>(sel_idx)]
                                           : nullptr;

    if (w >= 106) {
        int left_w = std::max(60, (w * 61) / 100);
        int right_w = w - left_w - 1;
        render_table(canvas, 0, body_y, left_w, body_h, list, sel_idx);
        render_inspector(canvas, left_w + 1, body_y, right_w, body_h, selected);
    } else {
        int top_h = std::max(7, (body_h * 56) / 100);
        int bot_h = body_h - top_h;
        render_table(canvas, 0, body_y, w, top_h, list, sel_idx);
        render_inspector(canvas, 0, body_y + top_h, w, bot_h, selected);
    }

    render_footer(canvas);

    if (modal_ != ModalKind::None) {
        render_modal(canvas);
    }
}

void MonitorApp::render_header(tui::Canvas& canvas, const std::vector<MonitoredAccount>& list) {
    int w = canvas.width();
    canvas.fill_rect(0, 0, w, 3, st(kFgPrimary, kBgHeader));
    canvas.draw_hline(0, 2, w, st(kBorder, kBgCanvas));

    // Title pill
    int x = 1;
    x += canvas.draw_text(x, 0, " ◆ CODEX QUOTA MONITOR ", st(kFgDark, kBlue, true));
    if (monitor_.is_demo_mode()) {
        x += 1;
        x += canvas.draw_text(x, 0, " DEMO ", st(kFgDark, kYellow, true));
    }

    // Active account info + pool stats
    std::string active_name = "未检测到激活账号";
    std::string active_plan;
    int avail_count = 0;
    double best_5h = -1.0;

    for (const auto& ma : list) {
        if (ma.record.is_active) {
            active_name = ma.record.alias;
            active_plan = upper_plan(ma.usage.plan_type.empty() ? ma.record.plan_type : ma.usage.plan_type);
        }
        if (ma.is_available() && ma.fetch_state == FetchState::Ok) {
            ++avail_count;
            best_5h = std::max(best_5h, ma.primary_remaining());
        }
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

    tui::Color refresh_fg = monitor_.any_refreshing() ? kCyan : (auto_refresh_enabled_ ? kGreen : kYellow);
    canvas.draw_text_right(x + 2, 0, w - x - 3, status_right, st(refresh_fg, kBgHeader, true));

    // Row 1: Summary strip
    int sx = 2;
    sx += canvas.draw_text(sx, 1, "★ 当前激活: ", st(kGreen, kBgHeader, true));
    sx += canvas.draw_text(sx, 1, tui::truncate_display(active_name, 22), st(kFgPrimary, kBgHeader, true));
    if (!active_plan.empty() && active_plan != "--") {
        sx += 1;
        sx += canvas.draw_text(sx, 1, "[" + active_plan + "]", st(plan_color(active_plan), kBgHeader, true));
    }

    sx += 3;
    sx += canvas.draw_text(sx, 1, "账号池: ", st(kFgMuted, kBgHeader));
    sx += canvas.draw_text(sx, 1, std::to_string(avail_count) + "/" + std::to_string(list.size()) + " 可用",
                           st(avail_count > 0 ? kCyan : kYellow, kBgHeader, true));

    if (best_5h >= 0.0 && sx + 20 < w) {
        sx += 3;
        sx += canvas.draw_text(sx, 1, "最高 5h 余量: ", st(kFgMuted, kBgHeader));
        int pct = static_cast<int>(std::round(best_5h));
        canvas.draw_text(sx, 1, std::to_string(pct) + "%",
                         st(quota_color(best_5h, false), kBgHeader, true));
    }
}

void MonitorApp::render_table(tui::Canvas& canvas, int x, int y, int w, int h,
                              const std::vector<MonitoredAccount>& list, int sel_idx) {
    std::string title = "多账号余量监控 (" + std::to_string(list.size()) + ")  ·  排序: " + sort_mode_label(sort_mode_);
    canvas.draw_box(x, y, w, h, st(kBorderAcc, kBgPanel), st(kFgPrimary, kBgPanel),
                    title, st(kBlue, kBgPanel, true));

    int inner_x = x + 1;
    int inner_w = w - 2;
    int hdr_y = y + 1;
    int sep_y = y + 2;
    int row_start_y = y + 3;
    int visible_rows = std::max(0, h - 4);

    // Save bounds for mouse interaction
    table_x_ = inner_x;
    table_y_ = y;
    table_w_ = inner_w;
    table_rows_y_ = row_start_y;
    table_visible_rows_ = visible_rows;

    if (list.empty()) {
        int cy = y + h / 2 - 2;
        canvas.draw_text_center(inner_x, cy, inner_w, "尚未发现 Codex 账号", st(kYellow, kBgPanel, true));
        canvas.draw_text_center(inner_x, cy + 2, inner_w,
                                "按 [a] 通过浏览器 OAuth 登录或导入 ~/.codex/auth.json 添加账号",
                                st(kFgSecond, kBgPanel));
        canvas.draw_text_center(inner_x, cy + 3, inner_w,
                                "也可以运行 codex-monitor --demo 预览多账号界面效果",
                                st(kFgMuted, kBgPanel));
        return;
    }

    // Responsive column widths
    const int col_idx = 4;      // "1★ "
    const int col_plan = 5;     // "PRO "
    const int col_stat = 8;     // "✗ 已限流" (display width 8)
    bool show_countdown = (inner_w >= 88);
    int bar_w = (inner_w >= 98) ? 10 : ((inner_w >= 78) ? 8 : 6);
    int col_5h = bar_w + 5 + (show_countdown ? 7 : 0);
    int col_7d = bar_w + 5 + (show_countdown ? 7 : 0);
    int fixed_w = col_idx + col_plan + col_5h + col_7d + col_stat + 6; // +1 left margin, +4 gaps, +1 right margin
    int col_name = std::max(10, inner_w - fixed_w);

    int cx = inner_x + 1;
    canvas.draw_text(cx, hdr_y, "#", st(kFgMuted, kBgPanel, true), col_idx);
    cx += col_idx;
    canvas.draw_text(cx, hdr_y, "账号 / 备注", st(kFgMuted, kBgPanel, true), col_name);
    cx += col_name + 1;
    canvas.draw_text(cx, hdr_y, "套餐", st(kFgMuted, kBgPanel, true), col_plan);
    cx += col_plan + 1;
    canvas.draw_text(cx, hdr_y, "5h 剩余", st(kFgMuted, kBgPanel, true), col_5h);
    cx += col_5h + 1;
    canvas.draw_text(cx, hdr_y, "7d 剩余", st(kFgMuted, kBgPanel, true), col_7d);
    cx += col_7d + 1;
    canvas.draw_text(cx, hdr_y, "状态", st(kFgMuted, kBgPanel, true), col_stat);

    canvas.draw_hline(inner_x, sep_y, inner_w, st(kBorder, kBgPanel));

    // Adjust scroll offset to keep sel_idx visible
    if (visible_rows > 0) {
        if (sel_idx < scroll_offset_) scroll_offset_ = std::max(0, sel_idx);
        if (sel_idx >= scroll_offset_ + visible_rows) scroll_offset_ = sel_idx - visible_rows + 1;
        int max_scroll = std::max(0, static_cast<int>(list.size()) - visible_rows);
        scroll_offset_ = std::clamp(scroll_offset_, 0, max_scroll);
    }

    for (int r = 0; r < visible_rows; ++r) {
        int idx = scroll_offset_ + r;
        if (idx >= static_cast<int>(list.size())) break;
        const auto& ma = list[static_cast<size_t>(idx)];
        int ry = row_start_y + r;

        bool is_sel = (idx == sel_idx);
        bool is_act = ma.record.is_active;
        tui::Color row_bg = is_sel ? kBgSelected : (is_act ? kBgActive : kBgPanel);
        canvas.fill_rect(inner_x, ry, inner_w, 1, st(kFgPrimary, row_bg));

        int rx = inner_x;
        // Selection indicator bar on left edge
        if (is_sel) {
            canvas.put_glyph(rx, ry, "▎", 1, st(kBlue, row_bg, true));
        }
        rx += 1;

        // Index + Active star
        std::string num_str = (idx < 9) ? std::to_string(idx + 1) : "·";
        canvas.draw_text(rx, ry, num_str, st(is_sel ? kBlue : kFgMuted, row_bg, is_sel), 2);
        if (is_act) {
            canvas.draw_text(rx + 2, ry, "★", st(kGreen, row_bg, true), 2);
        }
        rx += col_idx;

        // Alias (+ subtle email if wide enough)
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

        // Helper to draw a window column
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
                    canvas.draw_text(rx, ry, "无此窗口", st(kFgMuted, row_bg), col_w);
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

        // 5h primary window
        draw_win_col(ma.usage.primary_window, !ma.usage.limit_reached, col_5h);
        rx += col_5h + 1;

        // 7d secondary window
        draw_win_col(ma.usage.secondary_window, false, col_7d);
        rx += col_7d + 1;

        // Status pill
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

    // Scroll indicator on bottom border
    if (static_cast<int>(list.size()) > visible_rows && visible_rows > 0) {
        std::string pg = " " + std::to_string(sel_idx + 1) + "/" + std::to_string(list.size()) + " ";
        canvas.draw_text_right(x + 2, y + h - 1, w - 4, pg, st(kFgMuted, kBgPanel));
    }
}

void MonitorApp::render_inspector(tui::Canvas& canvas, int x, int y, int w, int h,
                                  const MonitoredAccount* sel) {
    canvas.draw_box(x, y, w, h, st(kBorder, kBgPanel), st(kFgPrimary, kBgPanel),
                    "账号详情与配额窗口", st(kCyan, kBgPanel, true));

    int ix = x + 2;
    int iw = w - 4;
    int cy = y + 1;
    int max_y = y + h - 2;

    if (!sel) {
        canvas.draw_text_center(ix, y + h / 2, iw, "选择左侧账号查看详细配额", st(kFgMuted, kBgPanel));
        return;
    }

    // Account heading + Active badge
    if (sel->record.is_active) {
        canvas.draw_text(ix, cy, " ★ 当前 Codex 生效中 ", st(kFgDark, kGreen, true), iw);
    } else {
        canvas.draw_text(ix, cy, " ○ 备用账号 · 按 [Enter] 一键切换 ", st(kBlue, kBgSelected, true), iw);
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

    std::string acct_id = !sel->usage.account_id.empty() ? sel->usage.account_id : sel->record.account_id;
    draw_kv("Account : ", mask_id(acct_id), kFgSecond);

    // Token status
    std::string tok_str;
    tui::Color tok_col = kFgSecond;
    if (sel->record.creds.is_api_key_mode()) {
        tok_str = "API Key 模式";
        tok_col = kLime;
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
        tok_str = sel->record.creds.refresh_token.empty() ? "仅 access_token" : "OAuth (支持自动刷新)";
    }
    draw_kv("凭证状态: ", tok_str, tok_col);
    draw_kv("最近同步: ", format_age(sel->usage.fetched_at), kFgMuted);

    if (cy < max_y) {
        canvas.draw_hline(ix, cy, iw, st(kBorder, kBgPanel));
        ++cy;
    }

    // Error / Warning box if applicable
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

    // Detailed rate limit gauges
    auto draw_gauge = [&](const std::string& label, const RateWindow& win, bool limit_hit) {
        if (cy + 2 > max_y) return;
        double rem = win.remaining_percent();
        tui::Color col = quota_color(rem, limit_hit && rem <= 0.1);
        int rem_i = static_cast<int>(std::round(rem));
        int used_i = static_cast<int>(std::round(win.used_percent));

        canvas.draw_text(ix, cy, label, st(kFgPrimary, kBgPanel, true), iw - 18);
        std::string pct_str = "余 " + std::to_string(rem_i) + "% (已用 " + std::to_string(used_i) + "%)";
        canvas.draw_text_right(ix, cy, iw, pct_str, st(col, kBgPanel, true));
        ++cy;

        int bw = std::max(8, iw);
        canvas.draw_progress_bar(ix, cy, bw, rem / 100.0, col, kBarEmpty, kBgPanel);
        ++cy;

        if (cy < max_y) {
            std::string reset_info = "重置: " + format_local_reset(win.reset_at) +
                                     " (倒计时 " + format_countdown(win.reset_at, win.reset_after_seconds, sel->usage.fetched_at) + ")";
            canvas.draw_text(ix, cy, tui::truncate_display(reset_info, iw), st(kFgMuted, kBgPanel), iw);
            cy += 2;
        }
    };

    if (sel->usage.valid && sel->usage.has_rate_limit) {
        if (sel->usage.primary_window.present) {
            draw_gauge(format_window_name(sel->usage.primary_window.limit_window_seconds, true),
                       sel->usage.primary_window, sel->usage.limit_reached);
        } else if (cy < max_y) {
            canvas.draw_text(ix, cy++, "主窗口: 100% 剩余 (当前周期尚未产生调用)", st(kGreen, kBgPanel), iw);
            ++cy;
        }

        if (sel->usage.secondary_window.present) {
            draw_gauge(format_window_name(sel->usage.secondary_window.limit_window_seconds, false),
                       sel->usage.secondary_window, sel->usage.limit_reached);
        }

        if (sel->usage.has_code_review && sel->usage.code_review_primary.present && cy + 2 <= max_y) {
            draw_gauge("代码审查限额 (Code Review)", sel->usage.code_review_primary, false);
        }

        for (const auto& al : sel->usage.additional_limits) {
            if (cy + 2 > max_y) break;
            if (al.primary_window.present) {
                draw_gauge("专项: " + al.title, al.primary_window, al.limit_reached);
            } else if (al.secondary_window.present) {
                draw_gauge("专项: " + al.title, al.secondary_window, al.limit_reached);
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

    // Bottom quick actions strip inside inspector
    int act_y = y + h - 2;
    if (act_y >= cy) {
        std::string actions = "[Enter]切换  [r]刷新  [t]刷Token  [e]改名  [d]删除";
        canvas.draw_text(ix, act_y, tui::truncate_display(actions, iw), st(kFgMuted, kBgPanel), iw);
    }
}

void MonitorApp::render_footer(tui::Canvas& canvas) {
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
        std::string hint = "Codex 凭证路径: " + monitor_.active_auth_path().string() +
                           "  |  账号库: " + monitor_.vault_dir().string();
        canvas.draw_text(1, toast_y, tui::truncate_display(hint, w - 2), st(kFgMuted, kBgCanvas), w - 2);
    }

    // Keybinding legend
    struct KeyHint { const char* key; const char* desc; };
    const KeyHint hints[] = {
        {"↑↓", "选择"},
        {"Enter/s", "一键切换"},
        {"1-9", "直切"},
        {"b", "切最高余量"},
        {"a", "添加账号"},
        {"R", "全部刷新"},
        {"p", "暂停/继续"},
        {"o", "排序"},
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

    switch (modal_) {
        case ModalKind::AddMenu: {
            int mw = std::min(68, w - 4);
            int mh = 13;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderAcc, kBgModal), st(kFgPrimary, kBgModal),
                            "添加 Codex 账号", st(kBlue, kBgModal, true));

            const char* opts[] = {
                "1. 浏览器 OAuth 登录添加 (推荐 · 支持新号独立保存)",
                "2. 导入当前生效的 ~/.codex/auth.json",
                "3. 从本地 auth.json 文件路径导入",
                "4. 手动粘贴 auth.json 或 Access Token",
            };
            const char* descs[] = {
                "   自动拉起 OpenAI 登录并捕获 localhost:1455 回调，不覆盖当前激活号",
                "   将 Codex CLI / Desktop 当前登录态加入多账号池",
                "   导入任意备份路径中的 Codex auth.json 文件",
                "   粘贴完整 auth.json 文本或直接输入 Bearer Token",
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
            int mw = std::min(64, w - 4);
            int mh = 10;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderAcc, kBgModal), st(kFgPrimary, kBgModal),
                            "浏览器 OAuth 登录添加", st(kCyan, kBgModal, true));
            canvas.draw_text(mx + 3, my + 2, "按下 Enter 后将自动打开默认浏览器进行 OpenAI 授权。",
                             st(kFgSecond, kBgModal), mw - 6);
            draw_input_field(mx + 3, my + 4, mw - 6, "账号备注名称 (可留空自动读取邮箱前缀):",
                             field_alias_, true, "例如: 主号 Pro / 公司 Team");
            if (!modal_error_.empty()) {
                canvas.draw_text(mx + 3, my + 7, tui::truncate_display(modal_error_, mw - 6),
                                 st(kRed, kBgModal), mw - 6);
            }
            canvas.draw_text(mx + 3, my + mh - 2, "[Enter] 启动浏览器登录   [Esc] 返回",
                             st(kFgMuted, kBgModal), mw - 6);
            break;
        }

        case ModalKind::AddOAuthWait: {
            int mw = std::min(78, w - 4);
            int mh = 16;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderOk, kBgModal), st(kFgPrimary, kBgModal),
                            "等待 OpenAI OAuth 授权", st(kGreen, kBgModal, true));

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
                             "远程/备选: 粘贴跳转后的回调 URL (localhost:1455/auth/callback?code=...):",
                             field_callback_, true, "http://localhost:1455/auth/callback?code=...");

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
            int mw = std::min(66, w - 4);
            int mh = 10;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderAcc, kBgModal), st(kFgPrimary, kBgModal),
                            "导入当前激活账号", st(kBlue, kBgModal, true));
            canvas.draw_text(mx + 3, my + 2,
                             tui::truncate_display("读取路径: " + monitor_.active_auth_path().string(), mw - 6),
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
            int mw = std::min(70, w - 4);
            int mh = 12;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderAcc, kBgModal), st(kFgPrimary, kBgModal),
                            "从 auth.json 文件导入", st(kBlue, kBgModal, true));
            draw_input_field(mx + 3, my + 2, mw - 6, "auth.json 文件路径 (支持 ~ 展开):",
                             field_path_, form_focus_ == 0, "~/.codex/auth.json");
            draw_input_field(mx + 3, my + 5, mw - 6, "账号备注名称 (可选):",
                             field_alias_, form_focus_ == 1, "例如: 备用 Plus");
            if (!modal_error_.empty()) {
                canvas.draw_text(mx + 3, my + 8, tui::truncate_display(modal_error_, mw - 6), st(kRed, kBgModal), mw - 6);
            }
            canvas.draw_text(mx + 3, my + mh - 2, "[Tab/↑↓] 切换输入框   [Enter] 导入   [Esc] 取消",
                             st(kFgMuted, kBgModal), mw - 6);
            break;
        }

        case ModalKind::AddManual: {
            int mw = std::min(74, w - 4);
            int mh = 17;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderAcc, kBgModal), st(kFgPrimary, kBgModal),
                            "手动添加 Token / auth.json", st(kBlue, kBgModal, true));
            draw_input_field(mx + 3, my + 2, mw - 6, "账号备注 (可选):",
                             field_alias_, form_focus_ == 0, "例如: 备用号-2");
            draw_input_field(mx + 3, my + 5, mw - 6, "完整 auth.json 文本 或 access_token (必填 · 支持直接粘贴):",
                             field_token_, form_focus_ == 1, "{\"tokens\":{...}} 或 eyJhbGci...");
            draw_input_field(mx + 3, my + 8, mw - 6, "refresh_token (可选，用于过期自动续期):",
                             field_refresh_, form_focus_ == 2, "rt_...");
            draw_input_field(mx + 3, my + 11, mw - 6, "ChatGPT-Account-Id (可选，留空自动从 JWT 提取):",
                             field_account_id_, form_focus_ == 3, "org-... 或 uuid");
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
            int mw = std::min(62, w - 4);
            int mh = 10;
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderErr, kBgModal), st(kFgPrimary, kBgModal),
                            "确认移除账号", st(kRed, kBgModal, true));
            canvas.draw_text(mx + 3, my + 2, "确定要从监测列表中移除以下账号吗？", st(kFgPrimary, kBgModal), mw - 6);
            canvas.draw_text(mx + 3, my + 4, tui::truncate_display("▸ " + delete_target_label_, mw - 6),
                             st(kYellow, kBgModal, true), mw - 6);
            canvas.draw_text(mx + 3, my + 6, "注: 仅从账号库移除，不会删除 ~/.codex/auth.json。",
                             st(kFgMuted, kBgModal), mw - 6);
            canvas.draw_text(mx + 3, my + mh - 2, "[y/Enter] 确认移除   [n/Esc] 取消",
                             st(kFgSecond, kBgModal, true), mw - 6);
            break;
        }

        case ModalKind::Help: {
            int mw = std::min(74, w - 4);
            int mh = std::min(21, h - 2);
            int mx = (w - mw) / 2;
            int my = (h - mh) / 2;
            canvas.draw_box(mx, my, mw, mh, st(kBorderAcc, kBgModal), st(kFgPrimary, kBgModal),
                            "快捷键与使用说明", st(kCyan, kBgModal, true));

            const std::pair<const char*, const char*> rows[] = {
                {"↑ / ↓ 或 j / k", "上下选择账号（也支持鼠标点击与滚轮）"},
                {"Enter 或 s 或 双击", "一键切换当前选中账号到 ~/.codex/auth.json"},
                {"数字键 1 - 9", "一键直达切换第 1~9 号账号"},
                {"b", "自动挑选并切换至当前余量最高的可用账号"},
                {"a", "添加新账号 (浏览器 OAuth / 导入文件 / 粘贴 Token)"},
                {"e / d", "修改账号备注名 / 从列表移除账号"},
                {"r / R", "立即刷新当前账号 / 并发刷新全部账号余量"},
                {"t", "强制刷新当前选中账号的 OAuth Token"},
                {"p / + / -", "暂停或恢复自动轮询 / 调整轮询间隔 (±15s)"},
                {"o", "切换排序 (默认 / 激活优先 / 5h余量↓ / 周余量↓)"},
                {"q / Ctrl+C", "安全退出并恢复终端"},
            };
            int ry = my + 2;
            for (const auto& [k, v] : rows) {
                if (ry >= my + mh - 4) break;
                canvas.draw_text(mx + 3, ry, k, st(kBlue, kBgModal, true), 20);
                canvas.draw_text(mx + 24, ry, tui::truncate_display(v, mw - 27), st(kFgPrimary, kBgModal), mw - 27);
                ++ry;
            }
            if (my + mh - 3 > ry) {
                canvas.draw_hline(mx + 2, my + mh - 4, mw - 4, st(kBorder, kBgModal));
                canvas.draw_text(mx + 3, my + mh - 3,
                                 tui::truncate_display("生效凭证: " + monitor_.active_auth_path().string(), mw - 6),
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
