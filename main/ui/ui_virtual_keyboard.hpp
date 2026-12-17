#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "LGFX_Config.hpp"

// ============================================================================
// REAL-TIME VIRTUAL KEYBOARD (101-KEY HID TESTER & PROFILING TOOL)
// ============================================================================
// Features:
//   - Full PC 101/104 Keyboard coverage: F1..F12, Esc, Numbers, QWERTY,
//     Navigation cluster, Arrows, Modifiers (Ctrl, Alt, Shift, Win), Space, Enter.
//   - Dedicated Arcade & Pinball test hotkeys (U, 6, 8, 5, 1, etc.).
//   - Instant transmission on touch / hold, automatic key release on touch-up.
//   - Visual color highlight on active key and latching status for modifiers.
//   - Dual-stack output: Transmits over Bluetooth Low Energy and USB HID Keyboard.
// ============================================================================

class UIVirtualKeyboard {
public:
    static void init(void);
    static void render(bool full_redraw);
    static bool process_touch(bool touch_active, int tx, int ty);
    static void release_all(void);
};
