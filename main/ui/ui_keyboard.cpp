#include "ui_keyboard.hpp"
#include <cstring>
#include <algorithm>

static constexpr uint32_t KB_COL_BTN_BG  = 0x1E2634;
static constexpr uint32_t KB_COL_BTN_BD  = 0x334155;
static constexpr uint32_t KB_COL_TEXT    = 0xF1F5F9;
static constexpr uint32_t KB_COL_CYAN    = 0x38BDF8;
static constexpr uint32_t KB_COL_CORAL   = 0xEF4444;
static constexpr uint32_t KB_COL_AMBER   = 0xF59E0B;
static constexpr uint32_t KB_COL_GREEN   = 0x22C55E;
static constexpr uint32_t KB_COL_CAPS_BG = 0x143D2C;

static void draw_kb_cell(lgfx::LGFX_Sprite &spr, int x, int y, int w, int h,
                         const char *label,
                         uint32_t text_col = KB_COL_TEXT,
                         uint32_t bd_col   = KB_COL_BTN_BD,
                         uint32_t bg_col   = KB_COL_BTN_BG) {
    spr.fillRoundRect(x, y, w, h, 4, bg_col);
    spr.drawRoundRect(x, y, w, h, 4, bd_col);
    spr.setTextDatum(lgfx::textdatum_t::middle_center);
    spr.setFont(&lgfx::fonts::Font2);
    spr.setTextSize(1);
    spr.setTextColor(text_col, bg_col);
    spr.drawString(label, x + w / 2, y + h / 2);
}

void UIKeyboard::render_qwerty(lgfx::LGFX_Sprite &spr, int x0, int y0, bool caps) {
    // Row 0: Numbers 1..0 (10 keys, w=40, step=44)
    static const char * const r0[10] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" };
    for (int i = 0; i < 10; i++) {
        draw_kb_cell(spr, x0 + i * 44, y0, 40, 46, r0[i]);
    }

    // Row 1: Q..P (10 keys, y0 + 52)
    static const char * const r1_up[10] = { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" };
    static const char * const r1_lo[10] = { "q", "w", "e", "r", "t", "y", "u", "i", "o", "p" };
    const char * const *r1 = caps ? r1_up : r1_lo;
    for (int i = 0; i < 10; i++) {
        draw_kb_cell(spr, x0 + i * 44, y0 + 52, 40, 46, r1[i]);
    }

    // Row 2: A..L + '-' (10 keys, y0 + 104)
    static const char * const r2_up[10] = { "A", "S", "D", "F", "G", "H", "J", "K", "L", "-" };
    static const char * const r2_lo[10] = { "a", "s", "d", "f", "g", "h", "j", "k", "l", "-" };
    const char * const *r2 = caps ? r2_up : r2_lo;
    for (int i = 0; i < 10; i++) {
        draw_kb_cell(spr, x0 + i * 44, y0 + 104, 40, 46, r2[i]);
    }

    // Row 3: [Aa] + Z..M + '_' + '.' (10 keys, y0 + 156)
    draw_kb_cell(spr, x0, y0 + 156, 40, 46, caps ? "AA" : "aa",
                 caps ? KB_COL_GREEN : KB_COL_CYAN,
                 caps ? KB_COL_GREEN : KB_COL_CYAN,
                 caps ? KB_COL_CAPS_BG : KB_COL_BTN_BG);

    static const char * const r3_up[9] = { "Z", "X", "C", "V", "B", "N", "M", "_", "." };
    static const char * const r3_lo[9] = { "z", "x", "c", "v", "b", "n", "m", "_", "." };
    const char * const *r3 = caps ? r3_up : r3_lo;
    for (int i = 0; i < 9; i++) {
        draw_kb_cell(spr, x0 + (i + 1) * 44, y0 + 156, 40, 46, r3[i]);
    }

    // Row 4: [SPACE] (w=186), [<- DEL] (w=120), [CLEAR] (w=120) at y0 + 208
    draw_kb_cell(spr, x0,       y0 + 208, 186, 46, "SPACE",  KB_COL_CYAN,  KB_COL_CYAN);
    draw_kb_cell(spr, x0 + 194, y0 + 208, 120, 46, "<- DEL", KB_COL_CORAL, KB_COL_CORAL);
    draw_kb_cell(spr, x0 + 320, y0 + 208, 120, 46, "CLEAR",  KB_COL_AMBER, KB_COL_AMBER);
}

bool UIKeyboard::handle_touch_qwerty(int tx, int ty, int x0, int y0,
                                     char *buf, size_t max_chars,
                                     bool &in_out_caps, bool *out_caps_changed) {
    if (out_caps_changed) *out_caps_changed = false;
    if (!buf || max_chars == 0) return false;
    if (tx < x0 || tx > (x0 + 444) || ty < y0 || ty > (y0 + 258)) return false;

    size_t cur_len = strlen(buf);
    int rel_y = ty - y0;
    int col = std::clamp((tx - x0) / 44, 0, 9);

    // Row 0: Numbers 1..0
    if (rel_y >= 0 && rel_y <= 48) {
        static const char c0[10] = { '1','2','3','4','5','6','7','8','9','0' };
        if (cur_len < max_chars) {
            buf[cur_len] = c0[col];
            buf[cur_len + 1] = '\0';
        }
        return true;
    }

    // Row 1: Q..P
    if (rel_y >= 50 && rel_y <= 100) {
        static const char c1_up[10] = { 'Q','W','E','R','T','Y','U','I','O','P' };
        static const char c1_lo[10] = { 'q','w','e','r','t','y','u','i','o','p' };
        if (cur_len < max_chars) {
            buf[cur_len] = in_out_caps ? c1_up[col] : c1_lo[col];
            buf[cur_len + 1] = '\0';
        }
        return true;
    }

    // Row 2: A..L + '-'
    if (rel_y >= 102 && rel_y <= 152) {
        static const char c2_up[10] = { 'A','S','D','F','G','H','J','K','L','-' };
        static const char c2_lo[10] = { 'a','s','d','f','g','h','j','k','l','-' };
        if (cur_len < max_chars) {
            buf[cur_len] = in_out_caps ? c2_up[col] : c2_lo[col];
            buf[cur_len + 1] = '\0';
        }
        return true;
    }

    // Row 3: [Aa] + Z..M + '_' + '.'
    if (rel_y >= 154 && rel_y <= 204) {
        if (col == 0) {
            in_out_caps = !in_out_caps;
            if (out_caps_changed) *out_caps_changed = true;
            return true;
        }
        static const char c3_up[9] = { 'Z','X','C','V','B','N','M','_','.' };
        static const char c3_lo[9] = { 'z','x','c','v','b','n','m','_','.' };
        if (cur_len < max_chars) {
            buf[cur_len] = in_out_caps ? c3_up[col - 1] : c3_lo[col - 1];
            buf[cur_len + 1] = '\0';
        }
        return true;
    }

    // Row 4: [SPACE], [<- DEL], [CLEAR]
    if (rel_y >= 206 && rel_y <= 258) {
        int rel_x = tx - x0;
        if (rel_x <= 188) {
            if (cur_len < max_chars) {
                buf[cur_len] = ' ';
                buf[cur_len + 1] = '\0';
            }
        } else if (rel_x <= 316) {
            if (cur_len > 0) {
                buf[cur_len - 1] = '\0';
            }
        } else {
            buf[0] = '\0';
        }
        return true;
    }

    return false;
}

void UIKeyboard::render_hex_pad(lgfx::LGFX_Sprite &spr, int x0, int y0) {
    static const char * const hex_labels[18] = {
        "0", "1", "2", "3", "4", "5",
        "6", "7", "8", "9", "A", "B",
        "C", "D", "E", "F", "<-", "CLR"
    };

    for (int i = 0; i < 18; i++) {
        int col = i % 6;
        int row = i / 6;
        int bx = x0 + col * 72;
        int by = y0 + row * 48;
        int bw = 66;
        int bh = 42;

        uint32_t tx_col = KB_COL_TEXT;
        uint32_t bd_col = KB_COL_BTN_BD;
        if (i == 16) {
            tx_col = KB_COL_CORAL;
            bd_col = KB_COL_CORAL;
        } else if (i == 17) {
            tx_col = KB_COL_AMBER;
            bd_col = KB_COL_AMBER;
        } else if (i >= 10) {
            tx_col = KB_COL_CYAN;
        }

        draw_kb_cell(spr, bx, by, bw, bh, hex_labels[i], tx_col, bd_col, KB_COL_BTN_BG);
    }
}

bool UIKeyboard::handle_touch_hex_pad(int tx, int ty, int x0, int y0, uint16_t &in_out_hex) {
    if (tx < x0 || tx > (x0 + 432) || ty < y0 || ty > (y0 + 146)) return false;

    int col = std::clamp((tx - x0) / 72, 0, 5);
    int row = std::clamp((ty - y0) / 48, 0, 2);
    int idx = row * 6 + col;

    if (idx >= 0 && idx <= 15) {
        in_out_hex = (uint16_t)(((in_out_hex << 4) | (uint16_t)idx) & 0xFFFF);
        return true;
    } else if (idx == 16) {
        in_out_hex >>= 4;
        return true;
    } else if (idx == 17) {
        in_out_hex = 0x0000;
        return true;
    }
    return false;
}
