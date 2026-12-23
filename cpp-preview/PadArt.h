#pragma once

#include <windows.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

enum class ShellFinish { Solid, Camouflage, Anniversary };

struct ShellStyle {
    std::wstring name;
    COLORREF color;
    ShellFinish finish = ShellFinish::Solid;
    std::wstring code;
};

struct ShellVariant {
    const wchar_t* code;
    const wchar_t* name;
    COLORREF color;
    ShellFinish finish = ShellFinish::Solid;
};

inline bool HasModelPrefix(std::wstring_view code) {
    return code.size() == 3 && (code.front() == L'E' || code.front() == L'D');
}

ShellStyle StyleFor(const std::wstring& code);
std::span<const ShellVariant> ShellVariants();



class PadArt {
public:
    PadArt();
    ~PadArt();
    bool Draw(HDC dc, const RECT& panel, bool edge, const ShellStyle& shell, std::optional<COLORREF> led = {});

private:
    struct Images;
    std::unique_ptr<Images> images;
};
