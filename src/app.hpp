#pragma once

#include "monitor.hpp"
#include "oauth_login.hpp"
#include "tui.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace codex {

class MonitorApp {
public:
    MonitorApp(QuotaMonitor& monitor, int refresh_interval_sec = 60);

    // Run full interactive TUI loop
    int run();

    // Render a single frame to an offscreen canvas (for testing / snapshot verification)
    std::string render_single_frame(int width, int height);

private:
    enum class SortMode {
        Default,
        ActiveFirst,
        PrimaryDesc,
        SecondaryDesc
    };

    enum class ModalKind {
        None,
        AddMenu,
        AddOAuthAlias,
        AddOAuthWait,
        AddCurrent,
        AddFile,
        AddManual,
        Rename,
        DeleteConfirm,
        Help
    };

    enum class ToastLevel {
        Info,
        Success,
        Warning,
        Error
    };

    QuotaMonitor& monitor_;
    int refresh_interval_sec_ = 60;
    bool auto_refresh_enabled_ = true;
    bool running_ = true;

    SortMode sort_mode_ = SortMode::Default;
    std::string selected_id_;
    int scroll_offset_ = 0;
    uint64_t frame_tick_ = 0;

    std::chrono::steady_clock::time_point last_auto_refresh_;
    std::chrono::steady_clock::time_point last_click_time_;
    std::string last_click_id_;

    // Toast notification
    std::string toast_text_;
    ToastLevel toast_level_ = ToastLevel::Info;
    std::chrono::steady_clock::time_point toast_expires_;

    // Modal state
    ModalKind modal_ = ModalKind::None;
    int add_menu_idx_ = 0;
    int form_focus_ = 0;
    tui::TextInput field_alias_;
    tui::TextInput field_path_;
    tui::TextInput field_token_;
    tui::TextInput field_refresh_;
    tui::TextInput field_account_id_;
    tui::TextInput field_callback_;
    std::string modal_error_;
    std::string delete_target_id_;
    std::string delete_target_label_;
    std::unique_ptr<OAuthLoginSession> oauth_;

    // Cached layout hit-test bounds for mouse clicks
    int table_x_ = 0;
    int table_y_ = 0;
    int table_w_ = 0;
    int table_rows_y_ = 0;
    int table_visible_rows_ = 0;

    std::vector<MonitoredAccount> current_sorted_accounts() const;
    int find_selected_index(const std::vector<MonitoredAccount>& list) const;
    void ensure_selection_valid(const std::vector<MonitoredAccount>& list);

    void show_toast(const std::string& text, ToastLevel level, int seconds = 5);
    void close_modal();
    void poll_oauth_progress();

    // Event handling
    void handle_event(const tui::InputEvent& ev, const std::vector<MonitoredAccount>& list);
    void handle_main_event(const tui::InputEvent& ev, const std::vector<MonitoredAccount>& list);
    void handle_modal_event(const tui::InputEvent& ev);

    // Rendering
    void render_frame(tui::Canvas& canvas, const std::vector<MonitoredAccount>& list);
    void render_header(tui::Canvas& canvas, const std::vector<MonitoredAccount>& list);
    void render_table(tui::Canvas& canvas, int x, int y, int w, int h,
                      const std::vector<MonitoredAccount>& list, int sel_idx);
    void render_inspector(tui::Canvas& canvas, int x, int y, int w, int h,
                          const MonitoredAccount* selected);
    void render_footer(tui::Canvas& canvas);
    void render_modal(tui::Canvas& canvas);

    // Formatters
    static std::string sort_mode_label(SortMode m);
    static std::string format_countdown(int64_t reset_at, int64_t fallback_after, int64_t fetched_at);
    static std::string format_local_reset(int64_t reset_at);
    static std::string format_window_name(int64_t seconds, bool is_primary);
    static std::string format_age(int64_t unix_sec);
    static std::string mask_id(const std::string& id);
    static std::string upper_plan(const std::string& plan);
    static tui::Color quota_color(double remaining_pct, bool limit_reached);
    static tui::Color plan_color(const std::string& plan);
};

} // namespace codex
