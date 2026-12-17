#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "LGFX_Config.hpp"

// ============================================================================
// REUSABLE ON-SCREEN KEYBOARD & HEX KEYPAD MODULE (480x800 PORTRAIT DISPLAY)
// ============================================================================
// Provides zero-flicker, embeddable virtual keyboards for popup dialogs:
//   1. Alphanumeric QWERTY Keyboard (for Profile Names up to 36 chars, BT Names, etc.)
//   2. Compact Hexadecimal / Numeric Keypad (for 4-digit VID / PID entry)
// ============================================================================

class UIKeyboard {
public:
    // ------------------------------------------------------------------------
    // 1. ALPHANUMERIC QWERTY KEYBOARD (Width: 444px, Height: 256px)
    // ------------------------------------------------------------------------
    // Renders 5 rows of keys starting at (x0, y0):
    //   Row 0 (y0 +   0): 1 2 3 4 5 6 7 8 9 0
    //   Row 1 (y0 +  52): Q W E R T Y U I O P (or lowercase when !caps)
    //   Row 2 (y0 + 104): A S D F G H J K L - (or lowercase when !caps)
    //   Row 3 (y0 + 156): [Aa] Z X C V B N M _ .
    //   Row 4 (y0 + 208): [SPACE] [<- DEL] [CLEAR]
    static void render_qwerty(lgfx::LGFX_Sprite &spr, int x0, int y0, bool caps);

    // Handles touch inside the QWERTY area (x0..x0+444, y0..y0+256).
    // Returns true if any key was hit; sets out_caps_changed = true if [Aa] was toggled.
    static bool handle_touch_qwerty(int tx, int ty, int x0, int y0,
                                    char *buf, size_t max_chars,
                                    bool &in_out_caps, bool *out_caps_changed = nullptr);

    // ------------------------------------------------------------------------
    // 2. COMPACT HEXADECIMAL KEYPAD (Width: 432px, Height: 150px)
    // ------------------------------------------------------------------------
    // Renders a 3x6 grid of keys starting at (x0, y0):
    //   Row 0 (y0 +   0): [0] [1] [2] [3] [4] [5]
    //   Row 1 (y0 +  50): [6] [7] [8] [9] [A] [B]
    //   Row 2 (y0 + 100): [C] [D] [E] [F] [<-] [CLR]
    static void render_hex_pad(lgfx::LGFX_Sprite &spr, int x0, int y0);

    // Handles touch inside the Hex Keypad area (x0..x0+432, y0..y0+150).
    // Shifts nibbles into in_out_hex (0x0000..0xFFFF), or deletes/clears.
    // Returns true if a key was pressed.
    static bool handle_touch_hex_pad(int tx, int ty, int x0, int y0, uint16_t &in_out_hex);
};
