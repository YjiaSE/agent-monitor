#include "tui.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace codex::tui {

namespace {

std::atomic<bool> g_resized{false};
std::atomic<bool> g_terminated{false};
termios g_orig_termios{};
bool g_termios_saved = false;

void handle_sigwinch(int) {
    g_resized.store(true);
}

void handle_sigterm(int) {
    g_terminated.store(true);
}

void write_all_fd(int fd, std::string_view data) {
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = ::write(fd, data.data() + off, data.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        off += static_cast<size_t>(n);
    }
}

void append_sgr(std::string& out, const Style& st) {
    out += "\x1b[0";
    if (st.bold) out += ";1";
    if (st.dim) out += ";2";
    if (st.italic) out += ";3";
    if (st.underline) out += ";4";
    if (st.reverse) out += ";7";
    if (!st.fg.is_default) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), ";38;2;%u;%u;%u", st.fg.r, st.fg.g, st.fg.b);
        out += buf;
    }
    if (!st.bg.is_default) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), ";48;2;%u;%u;%u", st.bg.r, st.bg.g, st.bg.b);
        out += buf;
    }
    out.push_back('m');
}

size_t utf8_prev_boundary(const std::string& s, size_t pos) {
    if (pos == 0) return 0;
    size_t i = pos - 1;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) {
        --i;
    }
    return i;
}

size_t utf8_next_boundary(const std::string& s, size_t pos) {
    if (pos >= s.size()) return s.size();
    size_t i = pos + 1;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) {
        ++i;
    }
    return i;
}

} // namespace

uint32_t decode_utf8(std::string_view s, size_t& pos) {
    if (pos >= s.size()) return 0;
    unsigned char b0 = static_cast<unsigned char>(s[pos]);
    if (b0 < 0x80) {
        ++pos;
        return b0;
    }
    if ((b0 & 0xE0) == 0xC0 && pos + 1 < s.size()) {
        uint32_t cp = ((b0 & 0x1F) << 6) | (static_cast<unsigned char>(s[pos + 1]) & 0x3F);
        pos += 2;
        return cp;
    }
    if ((b0 & 0xF0) == 0xE0 && pos + 2 < s.size()) {
        uint32_t cp = ((b0 & 0x0F) << 12) |
                      ((static_cast<unsigned char>(s[pos + 1]) & 0x3F) << 6) |
                      (static_cast<unsigned char>(s[pos + 2]) & 0x3F);
        pos += 3;
        return cp;
    }
    if ((b0 & 0xF8) == 0xF0 && pos + 3 < s.size()) {
        uint32_t cp = ((b0 & 0x07) << 18) |
                      ((static_cast<unsigned char>(s[pos + 1]) & 0x3F) << 12) |
                      ((static_cast<unsigned char>(s[pos + 2]) & 0x3F) << 6) |
                      (static_cast<unsigned char>(s[pos + 3]) & 0x3F);
        pos += 4;
        return cp;
    }
    ++pos;
    return 0xFFFD;
}

int codepoint_width(uint32_t cp) {
    if (cp == 0 || cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) return 0;
    // Combining diacritical marks
    if ((cp >= 0x0300 && cp <= 0x036F) ||
        (cp >= 0x1AB0 && cp <= 0x1AFF) ||
        (cp >= 0x1DC0 && cp <= 0x1DFF) ||
        (cp >= 0x20D0 && cp <= 0x20FF) ||
        (cp >= 0xFE00 && cp <= 0xFE0F) ||
        (cp >= 0xFE20 && cp <= 0xFE2F)) {
        return 0;
    }
    // East Asian Wide / Fullwidth ranges
    if ((cp >= 0x1100 && cp <= 0x115F) ||
        cp == 0x2329 || cp == 0x232A ||
        (cp >= 0x2E80 && cp <= 0x303E) ||
        (cp >= 0x3040 && cp <= 0xA4CF) ||
        (cp >= 0xA960 && cp <= 0xA97C) ||
        (cp >= 0xAC00 && cp <= 0xD7A3) ||
        (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0xFE10 && cp <= 0xFE19) ||
        (cp >= 0xFE30 && cp <= 0xFE6F) ||
        (cp >= 0xFF00 && cp <= 0xFF60) ||
        (cp >= 0xFFE0 && cp <= 0xFFE6) ||
        (cp >= 0x1F300 && cp <= 0x1FAFF) ||
        (cp >= 0x20000 && cp <= 0x3FFFD)) {
        return 2;
    }
    return 1;
}

int display_width(std::string_view s) {
    int total = 0;
    size_t pos = 0;
    while (pos < s.size()) {
        uint32_t cp = decode_utf8(s, pos);
        total += codepoint_width(cp);
    }
    return total;
}

std::string truncate_display(std::string_view s, int max_cols, std::string_view ellipsis) {
    if (max_cols <= 0) return {};
    if (display_width(s) <= max_cols) return std::string(s);

    int ell_w = display_width(ellipsis);
    int limit = max_cols - ell_w;
    if (limit <= 0) {
        std::string out;
        int w = 0;
        size_t pos = 0;
        while (pos < s.size()) {
            size_t start = pos;
            uint32_t cp = decode_utf8(s, pos);
            int cw = codepoint_width(cp);
            if (w + cw > max_cols) break;
            out.append(s.substr(start, pos - start));
            w += cw;
        }
        return out;
    }

    std::string out;
    int w = 0;
    size_t pos = 0;
    while (pos < s.size()) {
        size_t start = pos;
        uint32_t cp = decode_utf8(s, pos);
        int cw = codepoint_width(cp);
        if (w + cw > limit) break;
        out.append(s.substr(start, pos - start));
        w += cw;
    }
    out.append(ellipsis);
    return out;
}

std::vector<std::string> wrap_display(std::string_view s, int max_cols) {
    std::vector<std::string> lines;
    if (max_cols <= 0) return lines;

    std::string current;
    int col = 0;
    size_t pos = 0;
    while (pos < s.size()) {
        size_t start = pos;
        uint32_t cp = decode_utf8(s, pos);
        if (cp == '\n') {
            lines.push_back(std::move(current));
            current.clear();
            col = 0;
            continue;
        }
        if (cp == '\r') continue;
        int cw = codepoint_width(cp);
        if (col + cw > max_cols && !current.empty()) {
            lines.push_back(std::move(current));
            current.clear();
            col = 0;
        }
        current.append(s.substr(start, pos - start));
        col += cw;
    }
    if (!current.empty() || lines.empty()) {
        lines.push_back(std::move(current));
    }
    return lines;
}

Canvas::Canvas(int width, int height) {
    resize(width, height);
}

void Canvas::resize(int width, int height) {
    width_ = std::max(1, width);
    height_ = std::max(1, height);
    cells_.assign(static_cast<size_t>(width_ * height_), Cell{});
}

void Canvas::clear(const Style& style) {
    for (auto& c : cells_) {
        c.glyph = " ";
        c.style = style;
        c.width = 1;
    }
    cursor_visible_ = false;
}

void Canvas::fill_rect(int x, int y, int w, int h, const Style& style, std::string_view glyph) {
    int x0 = std::max(0, x);
    int y0 = std::max(0, y);
    int x1 = std::min(width_, x + w);
    int y1 = std::min(height_, y + h);
    for (int row = y0; row < y1; ++row) {
        for (int col = x0; col < x1; ++col) {
            put_glyph(col, row, glyph, 1, style);
        }
    }
}

void Canvas::dim_backdrop(Color bg) {
    for (auto& c : cells_) {
        c.style.dim = true;
        c.style.bold = false;
        if (!c.style.fg.is_default) {
            c.style.fg.r = static_cast<uint8_t>(c.style.fg.r / 2);
            c.style.fg.g = static_cast<uint8_t>(c.style.fg.g / 2);
            c.style.fg.b = static_cast<uint8_t>(c.style.fg.b / 2);
        }
        c.style.bg = bg;
    }
}

void Canvas::clear_wide_conflict(int x, int y) {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) return;
    Cell& cur = at(x, y);
    if (cur.width == 0 && x > 0) {
        Cell& left = at(x - 1, y);
        left.glyph = " ";
        left.width = 1;
    } else if (cur.width == 2 && x + 1 < width_) {
        Cell& right = at(x + 1, y);
        right.glyph = " ";
        right.width = 1;
    }
}

void Canvas::put_glyph(int x, int y, std::string_view glyph, int glyph_width, const Style& style) {
    if (y < 0 || y >= height_ || x < 0 || x >= width_) return;
    if (glyph_width <= 0) return;
    if (glyph_width == 2 && x + 1 >= width_) return;

    clear_wide_conflict(x, y);
    if (glyph_width == 2) {
        clear_wide_conflict(x + 1, y);
    }

    Cell& c = at(x, y);
    c.glyph.assign(glyph.data(), glyph.size());
    c.style = style;
    c.width = static_cast<uint8_t>(glyph_width);

    if (glyph_width == 2) {
        Cell& cont = at(x + 1, y);
        cont.glyph.clear();
        cont.style = style;
        cont.width = 0;
    }
}

int Canvas::draw_text(int x, int y, std::string_view text, const Style& style, int max_cols) {
    if (y < 0 || y >= height_) return 0;
    int limit = (max_cols < 0) ? (width_ - x) : std::min(max_cols, width_ - x);
    if (limit <= 0) return 0;

    int drawn = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t start = pos;
        uint32_t cp = decode_utf8(text, pos);
        if (cp == '\n' || cp == '\r') break;
        int cw = codepoint_width(cp);
        if (cw == 0) continue;
        if (drawn + cw > limit) break;
        if (x + drawn >= 0) {
            put_glyph(x + drawn, y, text.substr(start, pos - start), cw, style);
        }
        drawn += cw;
    }
    return drawn;
}

void Canvas::draw_text_right(int x, int y, int area_w, std::string_view text, const Style& style) {
    if (area_w <= 0) return;
    std::string trunc = truncate_display(text, area_w);
    int w = display_width(trunc);
    int start_x = x + std::max(0, area_w - w);
    draw_text(start_x, y, trunc, style, area_w);
}

void Canvas::draw_text_center(int x, int y, int area_w, std::string_view text, const Style& style) {
    if (area_w <= 0) return;
    std::string trunc = truncate_display(text, area_w);
    int w = display_width(trunc);
    int start_x = x + std::max(0, (area_w - w) / 2);
    draw_text(start_x, y, trunc, style, area_w);
}

void Canvas::draw_hline(int x, int y, int w, const Style& style, std::string_view glyph) {
    if (y < 0 || y >= height_ || w <= 0) return;
    for (int i = 0; i < w; ++i) {
        put_glyph(x + i, y, glyph, 1, style);
    }
}

void Canvas::draw_box(int x, int y, int w, int h, const Style& border_style,
                      const Style& fill_style, std::string_view title,
                      const Style& title_style, bool double_border) {
    if (w < 2 || h < 2) return;
    fill_rect(x, y, w, h, fill_style);

    std::string_view tl = double_border ? "╔" : "╭";
    std::string_view tr = double_border ? "╗" : "╮";
    std::string_view bl = double_border ? "╚" : "╰";
    std::string_view br = double_border ? "╝" : "╯";
    std::string_view hz = double_border ? "═" : "─";
    std::string_view vt = double_border ? "║" : "│";

    put_glyph(x, y, tl, 1, border_style);
    put_glyph(x + w - 1, y, tr, 1, border_style);
    put_glyph(x, y + h - 1, bl, 1, border_style);
    put_glyph(x + w - 1, y + h - 1, br, 1, border_style);

    draw_hline(x + 1, y, w - 2, border_style, hz);
    draw_hline(x + 1, y + h - 1, w - 2, border_style, hz);
    for (int row = y + 1; row < y + h - 1; ++row) {
        put_glyph(x, row, vt, 1, border_style);
        put_glyph(x + w - 1, row, vt, 1, border_style);
    }

    if (!title.empty() && w > 6) {
        std::string t = " " + truncate_display(title, w - 6) + " ";
        Style ts = title_style;
        if (ts.bg.is_default) ts.bg = border_style.bg;
        if (ts.fg.is_default) ts.fg = border_style.fg;
        draw_text(x + 2, y, t, ts, w - 4);
    }
}

void Canvas::draw_progress_bar(int x, int y, int w, double ratio_0_to_1,
                               Color fill_fg, Color empty_fg, Color bg) {
    if (w <= 0 || y < 0 || y >= height_) return;
    double r = std::clamp(ratio_0_to_1, 0.0, 1.0);
    double exact_cells = r * static_cast<double>(w);
    int full = static_cast<int>(std::floor(exact_cells));
    double frac = exact_cells - static_cast<double>(full);

    Style fill_st{fill_fg, bg, false, false, false, false, false};
    Style empty_st{empty_fg, bg, false, false, false, false, false};

    for (int i = 0; i < w; ++i) {
        if (i < full) {
            put_glyph(x + i, y, "█", 1, fill_st);
        } else if (i == full && frac >= 0.5) {
            put_glyph(x + i, y, "▓", 1, fill_st);
        } else if (i == full && frac >= 0.15) {
            put_glyph(x + i, y, "▒", 1, fill_st);
        } else {
            put_glyph(x + i, y, "░", 1, empty_st);
        }
    }
}

void Canvas::set_cursor(int x, int y, bool visible) {
    cursor_x_ = std::clamp(x, 0, std::max(0, width_ - 1));
    cursor_y_ = std::clamp(y, 0, std::max(0, height_ - 1));
    cursor_visible_ = visible;
}

std::string Canvas::render_ansi() const {
    std::string out;
    out.reserve(static_cast<size_t>(width_ * height_ * 16));
    out += "\x1b[?2026h\x1b[?25l\x1b[H";

    Style last_style;
    bool has_style = false;

    for (int y = 0; y < height_; ++y) {
        char pos_buf[32];
        std::snprintf(pos_buf, sizeof(pos_buf), "\x1b[%d;1H", y + 1);
        out += pos_buf;

        for (int x = 0; x < width_; ++x) {
            const Cell& c = at(x, y);
            if (c.width == 0) continue;
            if (!has_style || c.style != last_style) {
                append_sgr(out, c.style);
                last_style = c.style;
                has_style = true;
            }
            out += c.glyph;
        }
    }

    out += "\x1b[0m";
    if (cursor_visible_) {
        char cur_buf[32];
        std::snprintf(cur_buf, sizeof(cur_buf), "\x1b[%d;%dH\x1b[?25h", cursor_y_ + 1, cursor_x_ + 1);
        out += cur_buf;
    }
    out += "\x1b[?2026l";
    return out;
}

Terminal::Terminal() = default;

Terminal::~Terminal() {
    leave();
}

void Terminal::install_signal_handlers() {
    struct sigaction sa_winch{};
    sa_winch.sa_handler = handle_sigwinch;
    sigemptyset(&sa_winch.sa_mask);
    ::sigaction(SIGWINCH, &sa_winch, nullptr);

    struct sigaction sa_term{};
    sa_term.sa_handler = handle_sigterm;
    sigemptyset(&sa_term.sa_mask);
    ::sigaction(SIGTERM, &sa_term, nullptr);
    ::sigaction(SIGINT, &sa_term, nullptr);
}

void Terminal::restore_signal_handlers() {
    ::signal(SIGWINCH, SIG_DFL);
    ::signal(SIGTERM, SIG_DFL);
    ::signal(SIGINT, SIG_DFL);
}

bool Terminal::enter(std::string_view window_title) {
    if (active_) return true;
    if (!::isatty(STDIN_FILENO) || !::isatty(STDOUT_FILENO)) return false;

    if (::tcgetattr(STDIN_FILENO, &g_orig_termios) != 0) return false;
    g_termios_saved = true;

    termios raw = g_orig_termios;
    raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= ~(OPOST);
    raw.c_cflag |= (CS8);
    raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;

    if (::tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0) return false;

    install_signal_handlers();
    g_resized.store(false);
    g_terminated.store(false);

    // Enter alternate screen, hide cursor, enable bracketed paste & SGR mouse reporting
    write_all_fd(STDOUT_FILENO, "\x1b[?1049h\x1b[?25l\x1b[?2004h\x1b[?1000h\x1b[?1006h\x1b[2J");
    active_ = true;
    if (!window_title.empty()) {
        set_window_title(window_title);
    }
    return true;
}

void Terminal::set_window_title(std::string_view title) {
    if (!active_) return;
    std::string seq = "\x1b]0;";
    seq.append(title);
    seq += "\x07\x1b]2;";
    seq.append(title);
    seq += "\x07";
    write_all_fd(STDOUT_FILENO, seq);
}

void Terminal::leave() {
    if (!active_) return;
    active_ = false;
    write_all_fd(STDOUT_FILENO, "\x1b]0;\x07\x1b[?1006l\x1b[?1000l\x1b[?2004l\x1b[0m\x1b[?25h\x1b[?1049l");
    if (g_termios_saved) {
        ::tcsetattr(STDIN_FILENO, TCSANOW, &g_orig_termios);
    }
    restore_signal_handlers();
}

void Terminal::query_size(int& width, int& height) const {
    winsize ws{};
    if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        width = ws.ws_col;
        height = ws.ws_row;
    } else {
        width = 120;
        height = 36;
    }
}

bool Terminal::resize_pending() {
    return g_resized.exchange(false);
}

bool Terminal::terminate_requested() {
    return g_terminated.load();
}

void Terminal::flush(std::string_view ansi_frame) {
    if (!active_) return;
    write_all_fd(STDOUT_FILENO, ansi_frame);
}

std::optional<InputEvent> Terminal::poll_event(int timeout_ms) {
    if (resize_pending()) {
        return InputEvent{KeyCode::Resize, {}, 0, 0, 0};
    }
    if (auto ev = decode_next_event()) {
        return ev;
    }

    pollfd pfd{};
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    int rc = ::poll(&pfd, 1, timeout_ms);
    if (resize_pending()) {
        return InputEvent{KeyCode::Resize, {}, 0, 0, 0};
    }
    if (rc <= 0 || !(pfd.revents & POLLIN)) {
        return std::nullopt;
    }

    char buf[1024];
    ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
    if (n > 0) {
        read_buf_.append(buf, static_cast<size_t>(n));
        // Briefly drain any trailing bytes of an escape sequence or paste burst
        while (true) {
            pollfd p2{STDIN_FILENO, POLLIN, 0};
            if (::poll(&p2, 1, 2) <= 0 || !(p2.revents & POLLIN)) break;
            ssize_t m = ::read(STDIN_FILENO, buf, sizeof(buf));
            if (m <= 0) break;
            read_buf_.append(buf, static_cast<size_t>(m));
            if (read_buf_.size() > 65536) break;
        }
    }
    return decode_next_event();
}

std::optional<InputEvent> Terminal::decode_next_event() {
    if (in_paste_) {
        size_t end_pos = read_buf_.find("\x1b[201~");
        if (end_pos != std::string::npos) {
            paste_buf_.append(read_buf_.substr(0, end_pos));
            read_buf_.erase(0, end_pos + 6);
            in_paste_ = false;
            InputEvent ev;
            ev.code = KeyCode::Paste;
            ev.text = std::move(paste_buf_);
            paste_buf_.clear();
            return ev;
        }
        // Keep last 5 bytes in read_buf_ in case end marker is split
        if (read_buf_.size() > 5) {
            paste_buf_.append(read_buf_.substr(0, read_buf_.size() - 5));
            read_buf_.erase(0, read_buf_.size() - 5);
        }
        return std::nullopt;
    }

    if (read_buf_.empty()) return std::nullopt;

    unsigned char c = static_cast<unsigned char>(read_buf_[0]);

    // Escape sequences
    if (c == 0x1b) {
        if (read_buf_.size() == 1) {
            read_buf_.erase(0, 1);
            return InputEvent{KeyCode::Esc, {}, 0, 0, 0};
        }
        if (read_buf_.rfind("\x1b[200~", 0) == 0) {
            read_buf_.erase(0, 6);
            in_paste_ = true;
            paste_buf_.clear();
            return decode_next_event();
        }
        if (read_buf_[1] == '[') {
            // SGR mouse: \x1b[<b;x;yM or m
            if (read_buf_.size() >= 3 && read_buf_[2] == '<') {
                size_t end = 3;
                while (end < read_buf_.size() && read_buf_[end] != 'M' && read_buf_[end] != 'm') {
                    ++end;
                }
                if (end < read_buf_.size()) {
                    char term_ch = read_buf_[end];
                    std::string body = read_buf_.substr(3, end - 3);
                    read_buf_.erase(0, end + 1);
                    int b = 0, mx = 0, my = 0;
                    if (std::sscanf(body.c_str(), "%d;%d;%d", &b, &mx, &my) == 3) {
                        if (b == 64) {
                            return InputEvent{KeyCode::MouseWheelUp, {}, mx - 1, my - 1, b};
                        }
                        if (b == 65) {
                            return InputEvent{KeyCode::MouseWheelDown, {}, mx - 1, my - 1, b};
                        }
                        if (term_ch == 'M' && (b == 0 || b == 1 || b == 2)) {
                            return InputEvent{KeyCode::MouseClick, {}, mx - 1, my - 1, b};
                        }
                    }
                    return decode_next_event();
                }
                return std::nullopt;
            }

            // Standard CSI sequences
            if (read_buf_.size() >= 3) {
                char code = read_buf_[2];
                if (code == 'A') { read_buf_.erase(0, 3); return InputEvent{KeyCode::Up, {}, 0, 0, 0}; }
                if (code == 'B') { read_buf_.erase(0, 3); return InputEvent{KeyCode::Down, {}, 0, 0, 0}; }
                if (code == 'C') { read_buf_.erase(0, 3); return InputEvent{KeyCode::Right, {}, 0, 0, 0}; }
                if (code == 'D') { read_buf_.erase(0, 3); return InputEvent{KeyCode::Left, {}, 0, 0, 0}; }
                if (code == 'H') { read_buf_.erase(0, 3); return InputEvent{KeyCode::Home, {}, 0, 0, 0}; }
                if (code == 'F') { read_buf_.erase(0, 3); return InputEvent{KeyCode::End, {}, 0, 0, 0}; }
                if (code == 'Z') { read_buf_.erase(0, 3); return InputEvent{KeyCode::BackTab, {}, 0, 0, 0}; }

                // Tilde-terminated CSI (e.g. \x1b[3~, \x1b[5~, \x1b[6~)
                size_t tilde = read_buf_.find('~', 2);
                if (tilde != std::string::npos && tilde <= 6) {
                    std::string num = read_buf_.substr(2, tilde - 2);
                    read_buf_.erase(0, tilde + 1);
                    if (num == "3") return InputEvent{KeyCode::Delete, {}, 0, 0, 0};
                    if (num == "1" || num == "7") return InputEvent{KeyCode::Home, {}, 0, 0, 0};
                    if (num == "4" || num == "8") return InputEvent{KeyCode::End, {}, 0, 0, 0};
                    if (num == "5") return InputEvent{KeyCode::PageUp, {}, 0, 0, 0};
                    if (num == "6") return InputEvent{KeyCode::PageDown, {}, 0, 0, 0};
                    return decode_next_event();
                }
            }
            // Unknown CSI — consume through final byte [0x40..0x7E]
            size_t i = 2;
            while (i < read_buf_.size() && (read_buf_[i] < 0x40 || read_buf_[i] > 0x7E)) ++i;
            if (i < read_buf_.size()) read_buf_.erase(0, i + 1);
            else read_buf_.clear();
            return decode_next_event();
        }
        if (read_buf_[1] == 'O' && read_buf_.size() >= 3) {
            char code = read_buf_[2];
            read_buf_.erase(0, 3);
            if (code == 'A') return InputEvent{KeyCode::Up, {}, 0, 0, 0};
            if (code == 'B') return InputEvent{KeyCode::Down, {}, 0, 0, 0};
            if (code == 'C') return InputEvent{KeyCode::Right, {}, 0, 0, 0};
            if (code == 'D') return InputEvent{KeyCode::Left, {}, 0, 0, 0};
            if (code == 'H') return InputEvent{KeyCode::Home, {}, 0, 0, 0};
            if (code == 'F') return InputEvent{KeyCode::End, {}, 0, 0, 0};
            return decode_next_event();
        }
        // Fallback Esc
        read_buf_.erase(0, 1);
        return InputEvent{KeyCode::Esc, {}, 0, 0, 0};
    }

    // Control characters
    if (c == '\r' || c == '\n') { read_buf_.erase(0, 1); return InputEvent{KeyCode::Enter, {}, 0, 0, 0}; }
    if (c == '\t') { read_buf_.erase(0, 1); return InputEvent{KeyCode::Tab, {}, 0, 0, 0}; }
    if (c == 0x7F || c == 0x08) { read_buf_.erase(0, 1); return InputEvent{KeyCode::Backspace, {}, 0, 0, 0}; }
    if (c == 0x03) { read_buf_.erase(0, 1); return InputEvent{KeyCode::CtrlC, {}, 0, 0, 0}; }
    if (c == 0x01) { read_buf_.erase(0, 1); return InputEvent{KeyCode::CtrlA, {}, 0, 0, 0}; }
    if (c == 0x05) { read_buf_.erase(0, 1); return InputEvent{KeyCode::CtrlE, {}, 0, 0, 0}; }
    if (c == 0x15) { read_buf_.erase(0, 1); return InputEvent{KeyCode::CtrlU, {}, 0, 0, 0}; }
    if (c == 0x17) { read_buf_.erase(0, 1); return InputEvent{KeyCode::CtrlW, {}, 0, 0, 0}; }
    if (c == 0x12) { read_buf_.erase(0, 1); return InputEvent{KeyCode::CtrlR, {}, 0, 0, 0}; }
    if (c < 0x20) {
        read_buf_.erase(0, 1);
        return decode_next_event();
    }

    // UTF-8 character
    size_t seq_len = 1;
    if ((c & 0xE0) == 0xC0) seq_len = 2;
    else if ((c & 0xF0) == 0xE0) seq_len = 3;
    else if ((c & 0xF8) == 0xF0) seq_len = 4;

    if (read_buf_.size() < seq_len) {
        seq_len = 1;
    }
    std::string ch = read_buf_.substr(0, seq_len);
    read_buf_.erase(0, seq_len);
    return InputEvent{KeyCode::Char, std::move(ch), 0, 0, 0};
}

bool TextInput::handle_event(const InputEvent& ev) {
    if (cursor > value.size()) cursor = value.size();
    switch (ev.code) {
        case KeyCode::Char:
            value.insert(cursor, ev.text);
            cursor += ev.text.size();
            return true;
        case KeyCode::Paste: {
            std::string clean;
            clean.reserve(ev.text.size());
            for (char ch : ev.text) {
                if (ch == '\r' || ch == '\n') continue;
                clean.push_back(ch);
            }
            value.insert(cursor, clean);
            cursor += clean.size();
            return true;
        }
        case KeyCode::Backspace:
            if (cursor > 0) {
                size_t prev = utf8_prev_boundary(value, cursor);
                value.erase(prev, cursor - prev);
                cursor = prev;
            }
            return true;
        case KeyCode::Delete:
            if (cursor < value.size()) {
                size_t next = utf8_next_boundary(value, cursor);
                value.erase(cursor, next - cursor);
            }
            return true;
        case KeyCode::Left:
            cursor = utf8_prev_boundary(value, cursor);
            return true;
        case KeyCode::Right:
            cursor = utf8_next_boundary(value, cursor);
            return true;
        case KeyCode::Home:
        case KeyCode::CtrlA:
            cursor = 0;
            return true;
        case KeyCode::End:
        case KeyCode::CtrlE:
            cursor = value.size();
            return true;
        case KeyCode::CtrlU:
            value.erase(0, cursor);
            cursor = 0;
            return true;
        case KeyCode::CtrlW: {
            size_t i = cursor;
            while (i > 0 && value[i - 1] == ' ') --i;
            while (i > 0 && value[i - 1] != ' ') --i;
            value.erase(i, cursor - i);
            cursor = i;
            return true;
        }
        default:
            return false;
    }
}

void TextInput::render(Canvas& canvas, int x, int y, int width, bool focused,
                       std::string_view placeholder, const Style& text_style,
                       const Style& placeholder_style, const Style& bg_style) const {
    if (width <= 0) return;
    canvas.fill_rect(x, y, width, 1, bg_style);

    if (value.empty()) {
        canvas.draw_text(x, y, truncate_display(placeholder, width), placeholder_style, width);
        if (focused) {
            canvas.set_cursor(x, y, true);
        }
        return;
    }

    // Compute visible horizontal scroll window so cursor always stays inside [x, x + width - 1]
    int cursor_col = display_width(std::string_view(value).substr(0, std::min(cursor, value.size())));
    int scroll_col = 0;
    if (cursor_col >= width) {
        scroll_col = cursor_col - width + 1;
    }

    int cur_col = 0;
    size_t pos = 0;
    while (pos < value.size()) {
        size_t start = pos;
        uint32_t cp = decode_utf8(value, pos);
        int cw = codepoint_width(cp);
        if (cw == 0) continue;
        if (cur_col + cw > scroll_col) {
            int draw_x = x + (cur_col - scroll_col);
            if (draw_x >= x + width) break;
            if (draw_x >= x && draw_x + cw <= x + width) {
                canvas.put_glyph(draw_x, y, std::string_view(value).substr(start, pos - start), cw, text_style);
            }
        }
        cur_col += cw;
    }

    if (focused) {
        int screen_cur_x = x + std::clamp(cursor_col - scroll_col, 0, width - 1);
        canvas.set_cursor(screen_cur_x, y, true);
    }
}

} // namespace codex::tui
