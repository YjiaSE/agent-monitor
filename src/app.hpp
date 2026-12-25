#pragma once

#include "monitor.hpp"
#include "oauth_login.hpp"
#include "tui.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace codex {

class MonitorApp {
public:
    MonitorApp(QuotaMonitor& monitor,
               std::optional<int> override_interval_sec = std::nullopt,
               std::optional<Provider> override_filter = std::nullopt);

    // Run full interactive TUI loop
    int run();

    // Render a single frame to an offscreen canvas (for testing / snapshot verification)
    std::string render_single_frame(int width, int height);

private:
    enum class ProviderTab {
        All = 0,
        Codex = 1,
        Gemini = 2,
        Antigravity = 3
    };

    enum class SortMode {
        Default,
        ActiveFirst,
        PrimaryDesc,
        SecondaryDesc
    };

    enum class ModalKind {
        None,
        AddProvider,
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

    struct TabHitBox {
        ProviderTab tab = ProviderTab::All;
        int x0 = 0;
        int x1 = 0;
    };

    struct GroupSummary {
        Provider provider = Provider::Codex;
        int total_count = 0;
        int available_count = 0;
        bool any_refreshing = false;
        std::string active_alias;
        double best_primary = -1.0;
        double best_secondary = -1.0;
        std::vector<MonitoredAccount> members;
    };

    struct DisplayRow {
        bool is_group = false;
        Provider provider = Provider::Codex;
        bool is_last_in_group = false;
        int quick_num = 0;          // 1..9 quick switch shortcut for account rows
        MonitoredAccount account;   // populated when !is_group
        GroupSummary group;         // populated when is_group
    };

    QuotaMonitor& monitor_;
    int refresh_interval_sec_ = 60;
    bool auto_refresh_enabled_ = true;
    bool running_ = true;

    ProviderTab active_tab_ = ProviderTab::All;
    SortMode sort_mode_ = SortMode::Default;
    std::array<bool, 3> group_collapsed_{{false, false, false}}; // Codex, Gemini, Antigravity

    bool selected_is_group_ = false;
    Provider selected_group_ = Provider::Codex;
    std::string selected_id_;
    int scroll_offset_ = 0;
    uint64_t frame_tick_ = 0;

    std::chrono::steady_clock::time_point last_auto_refresh_;
    std::chrono::steady_clock::time_point last_click_time_;
    std::string last_click_key_;

    // Toast notification
    std::string toast_text_;
    ToastLevel toast_level_ = ToastLevel::Info;
    std::chrono::steady_clock::time_point toast_expires_;

    // Modal state
    ModalKind modal_ = ModalKind::None;
    Provider add_provider_ = Provider::Codex;
    int add_provider_idx_ = 0;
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
    std::vector<TabHitBox> tab_boxes_;

    static size_t provider_index(Provider p);
    bool is_group_collapsed(Provider p) const;
    void set_group_collapsed(Provider p, bool collapsed);
    void toggle_group_collapsed(Provider p);
    void load_persisted_settings(std::optional<int> override_interval_sec,
                                 std::optional<Provider> override_filter);
    void persist_ui_settings() const;

    std::optional<Provider> active_provider_filter() const;
    std::vector<DisplayRow> build_display_rows(const std::vector<MonitoredAccount>& all_accounts) const;
    int find_selected_row(const std::vector<DisplayRow>& rows) const;
    void ensure_selection_valid(const std::vector<DisplayRow>& rows);
    void select_row(const DisplayRow& row);

    void show_toast(const std::string& text, ToastLevel level, int seconds = 5);
    void close_modal();
    void poll_oauth_progress();

    // Event handling
    void handle_event(const tui::InputEvent& ev, const std::vector<DisplayRow>& rows);
    void handle_main_event(const tui::InputEvent& ev, const std::vector<DisplayRow>& rows);
    void handle_modal_event(const tui::InputEvent& ev);

    // Rendering
    void render_frame(tui::Canvas& canvas,
                      const std::vector<MonitoredAccount>& all_accounts,
                      const std::vector<DisplayRow>& rows);
    void render_header(tui::Canvas& canvas,
                       const std::vector<MonitoredAccount>& all_accounts);
    void render_table(tui::Canvas& canvas, int x, int y, int w, int h,
                      const std::vector<DisplayRow>& rows, int sel_idx);
    void render_inspector(tui::Canvas& canvas, int x, int y, int w, int h,
                          const DisplayRow* selected_row);
    void render_group_inspector(tui::Canvas& canvas, int x, int y, int w, int h,
                                const GroupSummary& group);
    void render_footer(tui::Canvas& canvas, const DisplayRow* selected_row);
    void render_modal(tui::Canvas& canvas);

    // Formatters
    static std::string sort_mode_label(SortMode m);
    static std::string format_countdown(int64_t reset_at, int64_t fallback_after, int64_t fetched_at);
    static std::string format_local_reset(int64_t reset_at);
    static std::string format_window_name(const RateWindow& win, Provider prov, bool is_primary);
    static std::string format_age(int64_t unix_sec);
    static std::string mask_id(const std::string& id);
    static std::string upper_plan(const std::string& plan);
    static tui::Color quota_color(double remaining_pct, bool limit_reached);
    static tui::Color plan_color(const std::string& plan);
    static tui::Color provider_color(Provider p);
};

} // namespace codex
