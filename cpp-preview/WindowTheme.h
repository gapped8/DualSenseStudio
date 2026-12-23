#pragma once
#include <windows.h>
#include <dwmapi.h>

inline void ApplyWindowTheme(HWND window) {
    BOOL dark = TRUE;
    if (FAILED(DwmSetWindowAttribute(window, 20, &dark, sizeof(dark))))
        DwmSetWindowAttribute(window, 19, &dark, sizeof(dark));
    // Older Windows builds fall back to the system caption.
    const COLORREF caption = RGB(9,15,24), text = RGB(230,242,255), border = RGB(54,78,101);
    DwmSetWindowAttribute(window, 34, &border, sizeof(border));
    DwmSetWindowAttribute(window, 35, &caption, sizeof(caption));
    DwmSetWindowAttribute(window, 36, &text, sizeof(text));
}
