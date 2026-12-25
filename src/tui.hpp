#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace codex::tui {

struct Color {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    bool is_default = true;

    static constexpr Color Default() { return Color{0, 0, 0, true}; }
    static constexpr Color Rgb(uint8_t r, uint8_t g, uint8_t b) { return Color{r, g, b, false}; }

    bool operator==(const Color& o) const {
        if (is_default && o.is_default) return true;
        return is_default == o.is_default && r == o.r && g == o.g && b == o.b;
    }
    bool operator!=(const Color& o) const { return !(*this == o); }
};

struct Style {
    Color fg = Color::Default();
    Color bg = Color::Default();
    bool bold = false;
    bool dim = false;
    bool italic = false;
    bool underline = false;
    bool reverse = false;

    bool operator==(const Style& o) const {
        return fg == o.fg && bg == o.bg && bold == o.bold && dim == o.dim &&
               italic == o.italic && underline == o.underline && reverse == o.reverse;
    }
    bool operator!=(const Style& o) const { return !(*this == o); }
};

struct Cell {
    std::string glyph = " ";
    Style style;
    uint8_t width = 1; // 1 = normal, 2 = lead of wide glyph, 0 = trailing continuation cell
};

// UTF-8 & Display Width Helpers
uint32_t decode_utf8(std::string_view s, size_t& pos);
int codepoint_width(uint32_t cp);
int display_width(std::string_view s);
std::string truncate_display(std::string_view s, int max_cols, std::string_view ellipsis = "…");
std::vector<std::string> wrap_display(std::string_view s, int max_cols);

class Canvas {
public:
    Canvas(int width, int height);

    int width() const { return width_; }
    int height() const { return height_; }

    void resize(int width, int height);
    void clear(const Style& style = {});
    void fill_rect(int x, int y, int w, int h, const Style& style, std::string_view glyph = " ");
    void dim_backdrop(Color bg);

    void put_glyph(int x, int y, std::string_view glyph, int glyph_width, const Style& style);
    int draw_text(int x, int y, std::string_view text, const Style& style, int max_cols = -1);
    void draw_text_right(int x, int y, int area_w, std::string_view text, const Style& style);
    void draw_text_center(int x, int y, int area_w, std::string_view text, const Style& style);
    void draw_box(int x, int y, int w, int h, const Style& border_style,
                  const Style& fill_style, std::string_view title = "",
                  const Style& title_style = {}, bool double_border = false);
    void draw_hline(int x, int y, int w, const Style& style, std::string_view glyph = "─");
    void draw_progress_bar(int x, int y, int w, double ratio_0_to_1,
                           Color fill_fg, Color empty_fg, Color bg);

    void set_cursor(int x, int y, bool visible);
    std::string render_ansi() const;

private:
    int width_ = 0;
    int height_ = 0;
    std::vector<Cell> cells_;
    int cursor_x_ = 0;
    int cursor_y_ = 0;
    bool cursor_visible_ = false;

    Cell& at(int x, int y) { return cells_[static_cast<size_t>(y * width_ + x)]; }
    const Cell& at(int x, int y) const { return cells_[static_cast<size_t>(y * width_ + x)]; }
    void clear_wide_conflict(int x, int y);
};

enum class KeyCode {
    None,
    Char,
    Paste,
    Enter,
    Esc,
    Tab,
    BackTab,
    Backspace,
    Delete,
    Up,
    Down,
    Left,
    Right,
    Home,
    End,
    PageUp,
    PageDown,
    CtrlC,
    CtrlA,
    CtrlE,
    CtrlU,
    CtrlW,
    CtrlR,
    MouseClick,
    MouseWheelUp,
    MouseWheelDown,
    Resize
};

struct InputEvent {
    KeyCode code = KeyCode::None;
    std::string text; // UTF-8 char or pasted string
    int mouse_x = 0;
    int mouse_y = 0;
    int mouse_button = 0;
};

class Terminal {
public:
    Terminal();
    ~Terminal();

    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;

    bool enter(std::string_view window_title = "agnet-monitor");
    void leave();
    void set_window_title(std::string_view title);
    bool is_active() const { return active_; }

    void query_size(int& width, int& height) const;
    std::optional<InputEvent> poll_event(int timeout_ms);
    void flush(std::string_view ansi_frame);

    static bool resize_pending();
    static bool terminate_requested();

private:
    bool active_ = false;
    bool in_paste_ = false;
    std::string paste_buf_;
    std::string read_buf_;

    void install_signal_handlers();
    void restore_signal_handlers();
    std::optional<InputEvent> decode_next_event();
};

// UTF-8 aware single-line text input helper
struct TextInput {
    std::string value;
    size_t cursor = 0; // byte offset in value (always on UTF-8 char boundary)

    void set(const std::string& s) {
        value = s;
        cursor = value.size();
    }
    void clear() {
        value.clear();
        cursor = 0;
    }
    bool handle_event(const InputEvent& ev);
    void render(Canvas& canvas, int x, int y, int width, bool focused,
                std::string_view placeholder, const Style& text_style,
                const Style& placeholder_style, const Style& bg_style) const;
};

} // namespace codex::tui
