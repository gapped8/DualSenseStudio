#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <dbt.h>
#include <hidsdi.h>
#include <shellapi.h>

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include "Controllers.h"
#include "Connection.h"
#include "InputTest.h"
#include "Lighting.h"
#include "WindowTheme.h"
#include "PadArt.h"
#include "Roster.h"

namespace {

constexpr COLORREF Background = RGB(9, 15, 24);
constexpr COLORREF Surface = RGB(19, 32, 47);
constexpr COLORREF Border = RGB(54, 78, 101);
constexpr COLORREF Ink = RGB(244, 247, 255);
constexpr COLORREF Quiet = RGB(171, 185, 211);
constexpr COLORREF Accent = RGB(108, 215, 255);
constexpr COLORREF ButtonFill = RGB(32, 53, 74);
constexpr COLORREF Mint = RGB(135, 224, 186);
constexpr COLORREF Charge = RGB(255, 199, 119);
constexpr UINT ScanReady = WM_APP + 1;
constexpr UINT LightReady = WM_APP + 2;
constexpr UINT RefreshButton = 100;
constexpr UINT CalibrateButton = 101;
constexpr UINT TrayMessage = WM_APP + 3;
constexpr UINT_PTR DockTimer = 4;
constexpr UINT CardButton = 200;
constexpr UINT ButtonsPerCard = 4;
enum CardAction : UINT { Connection, Lighting, InputTest, CardMenu };
constexpr UINT_PTR BatteryTimer = 1;
constexpr UINT_PTR DeviceTimer = 2;
constexpr UINT_PTR LightTimer = 3;
constexpr int Margin = 28;
constexpr int CardTop = 112;
constexpr int CardHeight = 158;
constexpr int CardStep = 170;

struct Completion {
    ScanResult scan;
    std::wstring message;
    std::wstring changedInstance;
    bool needsAuthorization = false;
};

struct LightCompletion {
    std::wstring path;
    LightSendResult status;
    ULONGLONG revision;
};

struct LightPlayback {
    LightProfile profile;
    ULONGLONG next = 0;
    int index = 0;
    int writes = 0;
    bool notify = false;
    ULONGLONG revision = 0;
};

struct Mailbox {
    std::mutex gate;
    std::mutex hardware;
    std::optional<Completion> result;
    std::optional<LightCompletion> light;
};

struct WindowState {
    explicit WindowState(bool demoMode) : demo(demoMode), roster(!demoMode) {}
    bool demo;
    bool scanning = false;
    bool backgroundScan = false;
    HWND pendingButton = nullptr;
    std::optional<Controller> pendingTarget;
    HDC buffer = nullptr;
    HBITMAP frame = nullptr;
    HGDIOBJ original = nullptr;
    SIZE frameSize{};

    HDC PaintBuffer(HDC dc, LONG width, LONG height) {
        if (!buffer) buffer = CreateCompatibleDC(dc);
        if (!buffer) return nullptr;
        if (width > frameSize.cx || height > frameSize.cy) {
            auto next = CreateCompatibleBitmap(dc,width,height);
            if (!next) return nullptr;
            auto old = SelectObject(buffer,next);
            if (!old) { DeleteObject(next); return nullptr; }
            if (!original) original = old;
            if (frame) DeleteObject(frame);
            frame = next;
            frameSize = {width,height};
        }
        return buffer;
    }
    bool lightBusy = false;
    bool editingLight = false;
    bool testingInput = false;
    bool openCalibration = false;
    bool refreshPending = false;
    ULONGLONG lightRevision = 0;
    int scroll = 0;
    int wheelRemainder = 0;
    HWND refresh = nullptr;
    HWND calibrate = nullptr;
    bool dockActive = false;
    NOTIFYICONDATAW tray{};
    HDEVNOTIFY notifications = nullptr;
    HFONT title = nullptr;
    HFONT heading = nullptr;
    HFONT body = nullptr;
    std::wstring error;
    ControllerRoster roster;
    std::vector<Controller> detected;
    std::vector<Controller> controllers;
    std::vector<std::array<HWND, ButtonsPerCard>> cardButtons;
    std::map<std::wstring, LightPlayback> lights;
    std::map<std::wstring, LightProfile> unsavedLights;
    PadArt art;
    std::shared_ptr<Mailbox> mailbox = std::make_shared<Mailbox>();

    ~WindowState() {
        if (original) SelectObject(buffer,original);
        if (frame) DeleteObject(frame);
        if (buffer) DeleteDC(buffer);
        if (title) DeleteObject(title);
        if (heading) DeleteObject(heading);
        if (body) DeleteObject(body);
    }
};

void Fill(HDC dc, RECT area, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void Rounded(HDC dc, const RECT& area, int radius, COLORREF fill, COLORREF stroke) {
    const auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, fill);
    SetDCPenColor(dc, stroke);
    RoundRect(dc, area.left, area.top, area.right, area.bottom, radius, radius);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}

void Text(HDC dc, const std::wstring& text, RECT area, HFONT font, COLORREF color, UINT flags = 0) {
    auto old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &area, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}

void Circle(HDC dc, int x, int y, int radius, COLORREF color, COLORREF border) {
    SetDCBrushColor(dc, color);
    SetDCPenColor(dc, border);
    Ellipse(dc, x - radius, y - radius, x + radius + 1, y + radius + 1);
}

template <size_t Count>
void CurvedShape(HDC dc, const POINT (&points)[Count], COLORREF color, COLORREF outline) {
    SetDCBrushColor(dc, color);
    SetDCPenColor(dc, outline);
    BeginPath(dc);
    PolyBezier(dc, points, static_cast<DWORD>(Count));
    CloseFigure(dc);
    EndPath(dc);
    StrokeAndFillPath(dc);
}

std::optional<COLORREF> ActiveLight(const WindowState& state, const Controller& controller) {
    auto entry = state.lights.find(controller.path);
    if (entry == state.lights.end()) return std::nullopt;
    const auto& light = entry->second;
    const int count = light.profile.count;
    const int displayed = light.writes ? (light.index + count - 1) % count : 0;
    return light.profile.Output(displayed);
}

void DrawController(HDC dc, PadArt& art, int x, int y, bool edge, const ShellStyle& appearance, std::optional<COLORREF> led) {
    RECT panel{x, y, x + 177, y + 132};
    Rounded(dc, panel, 12, RGB(36, 55, 75), Border);
    if (art.Draw(dc, panel, edge, appearance, led)) return;
    const auto color = appearance.color;
    const bool anniversary = appearance.finish == ShellFinish::Anniversary;
    const int saved = SaveDC(dc);
    SetViewportOrgEx(dc, x + 5, y + 6, nullptr);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, RGB(19, 32, 47));
    SetDCPenColor(dc, RGB(19, 32, 47));
    Ellipse(dc, 12, 92, 154, 116);
    const POINT shell[] = {
        {83,15}, {55,15},{37,5},{25,13}, {15,16},{14,24},{11,36},
        {7,53},{5,71},{5,88}, {5,100},{9,109},{15,109}, {23,110},{31,100},{43,88},
        {52,79},{58,86},{83,86}, {108,86},{114,79},{123,88}, {135,100},{143,110},{151,109},
        {157,109},{161,100},{161,88}, {161,71},{159,53},{155,36}, {152,24},{149,16},{141,13},
        {129,5},{111,15},{83,15}
    };
    CurvedShape(dc, shell, color, RGB(139, 157, 184));
    const POINT middle[] = {
        {48,35}, {51,51},{39,68},{23,97}, {33,96},{40,84},{49,82},
        {59,78},{67,86},{83,86}, {99,86},{107,78},{117,82},
        {126,84},{133,96},{143,97}, {127,68},{115,51},{118,35},
        {112,42},{54,42},{48,35}
    };
    const auto centerPanel = anniversary ? RGB(83, 89, 99) : RGB(38, 45, 58);
    CurvedShape(dc, middle, centerPanel, centerPanel);
    const POINT touch[] = {
        {53,18}, {66,17},{100,17},{113,18}, {119,18},{113,36},{106,43},
        {97,45},{69,45},{60,43}, {53,36},{47,18},{53,18}
    };
    CurvedShape(dc, touch, edge ? RGB(48, 57, 72) : color, RGB(130, 148, 176));
    for (int center : {59, 107}) {
        Circle(dc, center, 65, 12, RGB(23, 29, 39), RGB(118, 132, 154));
        Circle(dc, center, 65, 8, RGB(44, 54, 70), RGB(76, 93, 118));
    }
    Fill(dc, {32, 32, 39, 53}, RGB(62, 74, 93));
    Fill(dc, {25, 39, 46, 46}, RGB(62, 74, 93));
    for (const POINT point : {POINT{131,33}, POINT{140,42}, POINT{131,51}, POINT{122,42}}) {
        Circle(dc, point.x, point.y, 4, anniversary ? RGB(36, 40, 48) : RGB(182, 194, 211), RGB(116, 134, 159));
    }
    const auto previousBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    SetDCPenColor(dc, anniversary ? RGB(110, 217, 180) : RGB(28, 39, 58));
    const POINT triangle[]{{128,35}, {131,30}, {134,35}, {128,35}};
    Polyline(dc, triangle, static_cast<INT>(std::size(triangle)));
    if (anniversary) SetDCPenColor(dc, RGB(224, 153, 211));
    Rectangle(dc, 120, 40, 125, 45);
    if (anniversary) SetDCPenColor(dc, RGB(248, 135, 146));
    Ellipse(dc, 138, 40, 143, 45);
    if (anniversary) SetDCPenColor(dc, RGB(116, 180, 248));
    const POINT cross[]{{129,49}, {134,54}, {134,49}, {129,54}};
    const DWORD strokes[]{2, 2};
    PolyPolyline(dc, cross, strokes, 2);
    SelectObject(dc, previousBrush);
    if (edge) {
        Rounded(dc, {52, 79, 64, 86}, 5, RGB(27, 35, 49), RGB(108, 125, 149));
        Rounded(dc, {102, 79, 114, 86}, 5, RGB(27, 35, 49), RGB(108, 125, 149));
    }
    RestoreDC(dc, saved);
}

void DrawBattery(HDC dc, const Controller& controller, RECT bounds, HFONT font) {
    const bool charging = controller.batteryState == BatteryState::Charging;
    const bool full = controller.batteryState == BatteryState::Full;
    if (controller.percent < 0) {
        Text(dc, controller.battery, bounds, font, charging ? Charge : Quiet,
            DT_SINGLELINE | DT_END_ELLIPSIS);
        return;
    }

    const auto fill = charging ? Charge : full ? Mint : Accent;
    const wchar_t* label = charging ? L"In carica" : full ? L"Carica completa" : L"Batteria";
    const LONG right = std::min(bounds.right, bounds.left + 184);
    const RECT header{bounds.left, bounds.top, right, bounds.top + 21};
    Text(dc, label, {header.left, header.top, header.right - 55, header.bottom}, font,
        charging || full ? fill : Quiet, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    const std::wstring value = (full ? L"" : L"≈") + std::to_wstring(controller.percent) + L"%";
    Text(dc, value, header, font, charging || full ? fill : Ink, DT_SINGLELINE | DT_RIGHT | DT_VCENTER);

    const RECT track{header.left, header.bottom + 4, header.right, header.bottom + 10};
    Rounded(dc, track, 6, Border, Border);
    const LONG level = (track.right - track.left) * std::min(controller.percent, 100) / 100;
    if (level > 0) Rounded(dc, {track.left, track.top, track.left + level, track.bottom}, 6, fill, fill);
}

void DrawContent(HWND window, HDC dc, WindowState& state) {
    RECT client{};
    GetClientRect(window, &client);
    Fill(dc, client, Background);
    const int titleRight = client.right - Margin - 248;
    Text(dc, L"DualSense Studio", {Margin, 20, titleRight, 76},
        titleRight - Margin < 290 ? state.heading : state.title, Ink,
        DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    const auto count = state.controllers.size();
    const auto connected = std::count_if(state.controllers.begin(), state.controllers.end(),
        [](const Controller& controller) { return !controller.offline; });
    std::wstring summary = std::to_wstring(count) + L" controller · " + std::to_wstring(connected) +
        (connected == 1 ? L" collegato" : L" collegati");
    if (state.scanning && !state.backgroundScan && count == 0) summary = L"Ricerca dei controller…";
    const auto charging = std::count_if(state.detected.begin(), state.detected.end(),
        [](const Controller& pad) { return pad.batteryState == BatteryState::Charging; });
    const auto full = std::count_if(state.detected.begin(), state.detected.end(),
        [](const Controller& pad) { return pad.batteryState == BatteryState::Full; });
    if (charging) summary += L" · In carica: " + std::to_wstring(charging);
    if (full) summary += L" · Carica completa: " + std::to_wstring(full);
    Text(dc, summary, {Margin, 74, client.right - Margin, 99}, state.body, Quiet);
    Fill(dc, {Margin, 100, client.right - Margin, 101}, Border);

    const int saved = SaveDC(dc);
    IntersectClipRect(dc, Margin, CardTop, client.right - Margin, client.bottom - 36);
    const int right = client.right - Margin;
    if (count == 0) {
        RECT empty{Margin, CardTop, right, CardTop + 110};
        Rounded(dc, empty, 16, Surface, Border);
        const wchar_t* text = state.scanning && !state.backgroundScan ? L"Ricerca dei controller…" :
            L"Collega un DualSense via USB oppure accendi un controller già associato via Bluetooth.";
        Text(dc, text, {empty.left + 12, empty.top + 36, empty.right - 12, empty.bottom - 16},
            state.body, Quiet, DT_CENTER | DT_WORDBREAK);
    }
    int top = CardTop - state.scroll;
    for (const auto& controller : state.controllers) {
        if (top + CardHeight > CardTop && top < client.bottom - 36) {
            Rounded(dc, {Margin, top, right, top + CardHeight}, 16, Surface, Border);
            const auto& choice = controller.appearanceOverride;
            const bool edge = choice.empty() ? controller.name == L"DualSense Edge" : choice.front() == L'E';
            auto shell = StyleFor(choice.empty() ? controller.shellCode : choice.substr(1));
            if (edge != (controller.name == L"DualSense Edge"))
                shell.name = (edge ? L"Edge · " : L"DualSense · ") + shell.name;
            const int textRight = state.demo || !controller.path.empty() || CanChangeConnection(controller)
                ? right - 181 : right - 53;
            DrawController(dc, state.art, Margin + 13, top + 13, edge, shell, ActiveLight(state, controller));
            const int x = Margin + 205;
            const auto title = controller.board.empty() ? controller.name : controller.name + L" · " + controller.board;
            Text(dc, title, {x, top + 16, textRight, top + 46},
                state.heading, Ink, DT_SINGLELINE | DT_END_ELLIPSIS);
            Text(dc, shell.name, {x, top + 47, textRight, top + 69},
                state.body, Quiet, DT_SINGLELINE | DT_END_ELLIPSIS);
            const wchar_t* connection = controller.offline ? L"Non collegato" : controller.paused ? L"USB  ·  Input in pausa" :
                controller.bluetooth ? L"Bluetooth  ·  Collegato" : L"USB  ·  Collegato";
            Text(dc, connection, {x, top + 69, textRight, top + 91},
                state.body, controller.offline || controller.paused ? Quiet : Mint, DT_SINGLELINE);
            if (controller.paused) Text(dc, L"USB alimentata · Carica non leggibile", {x, top + 96, textRight, top + 131}, state.body, Quiet, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            else if (!controller.offline) DrawBattery(dc, controller, {x, top + 96, textRight, top + 131}, state.body);
        }
        top += CardStep;
    }
    RestoreDC(dc, saved);
    std::wstring footer = state.demo ? L"Anteprima grafica · dati dimostrativi" : state.error;
    Text(dc, footer, {Margin, client.bottom - 28, right, client.bottom - 7},
        state.body, Quiet, DT_SINGLELINE | DT_END_ELLIPSIS);
}

void Layout(HWND window, WindowState& state, std::optional<int> target = {}) {
    RECT client{};
    GetClientRect(window, &client);
    int available = std::max(0, static_cast<int>(client.bottom) - CardTop - 36);
    int content = static_cast<int>(state.controllers.size()) * CardStep;
    const int limit = std::max(0, content - available);
    if (target) {
        const int next = std::clamp(*target, 0, limit);
        if (next == state.scroll) return;
        state.scroll = next;
        SetScrollPos(window, SB_VERT, next, TRUE);
    } else {
        state.scroll = std::clamp(state.scroll, 0, limit);
        SCROLLINFO scroll{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
        scroll.nMax = std::max(0, content - 1);
        scroll.nPage = static_cast<UINT>(available);
        scroll.nPos = state.scroll;
        SetScrollInfo(window, SB_VERT, &scroll, TRUE);
        GetClientRect(window, &client);
    }
    // Place all children using the final client width, including any scroll bar.
    auto place = [](HWND button, int x, int y, int width, bool visible) {
        SetWindowPos(button,nullptr,x,y,width,36,SWP_NOZORDER | SWP_NOACTIVATE |
            SWP_NOCOPYBITS | SWP_NOREDRAW | (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    };
    if (!target) {
        const int end = client.right - Margin;
        place(state.refresh,end-236,30,103,true);
        place(state.calibrate,end-123,30,123,true);
        while (state.cardButtons.size() > state.controllers.size()) {
            for (auto button : state.cardButtons.back()) if (button) DestroyWindow(button);
            state.cardButtons.pop_back();
        }
        state.cardButtons.resize(state.controllers.size());
    }
    for (size_t i = 0; i < state.controllers.size(); ++i) {
        const auto& controller = state.controllers[i];
        const int row = CardTop + static_cast<int>(i) * CardStep - state.scroll + 18;
        int top = row;
        const bool active = !controller.offline && !controller.paused && (state.demo || !controller.path.empty());
        for (UINT action = 0; action < ButtonsPerCard; ++action) {
            auto& button = state.cardButtons[i][action];
            const bool available = action == CardMenu || (action == Connection ?
                !controller.offline && (state.demo || CanChangeConnection(controller)) : active);
            const int y = action == CardMenu ? row : top;
            if (available && action != CardMenu) top += 40;
            if (!available || y < CardTop || y + 36 > client.bottom - 36) {
                if (button && (GetWindowLongW(button,GWL_STYLE) & WS_VISIBLE))
                    place(button,0,0,0,false);
                continue;
            }
            const wchar_t* title = action == CardMenu ? L"⋯" : action == Lighting ? L"LED RGB" : action == InputTest ? L"Test input" :
                controller.usbAuthorizationNeeded ? L"Autorizza USB" : controller.paused ? L"Riattiva USB" : L"Scollega";
            if (!button) {
                const auto instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(window, GWLP_HINSTANCE));
                button = CreateWindowW(L"BUTTON", title, WS_CHILD | WS_TABSTOP | BS_OWNERDRAW,
                    0, 0, 116, 36, window,
                    reinterpret_cast<HMENU>(static_cast<UINT_PTR>(CardButton + i * ButtonsPerCard + action)),
                    instance, nullptr);
                if (!button) continue;
            } else if (!target) {
                SetWindowTextW(button, title);
            }
            EnableWindow(button, !state.scanning || state.backgroundScan);
            const int width = action == CardMenu ? 30 : 116;
            const int right = client.right - Margin - (action == CardMenu ? 16 : 52);
            place(button,right-width,y,width,true);
        }
    }
    RECT list{Margin,CardTop,client.right-Margin,client.bottom-36};
    RedrawWindow(window,target ? &list : nullptr,nullptr,RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void ScheduleLights(HWND window, const WindowState& state) {
    KillTimer(window, LightTimer);
    if (state.demo || state.scanning || state.lightBusy || state.editingLight ||
        state.lights.empty()) return;
    auto due = std::min_element(state.lights.begin(), state.lights.end(),
        [](const auto& a, const auto& b) { return a.second.next < b.second.next; })->second.next;
    auto now = GetTickCount64();
    SetTimer(window, LightTimer, static_cast<UINT>(std::clamp(due > now ? due - now : 0, 10ULL, 10000ULL)), nullptr);
}

void ConfigureLights(WindowState& state) {
    std::erase_if(state.lights, [&state](const auto& entry) {
        return std::none_of(state.controllers.begin(), state.controllers.end(),
            [&entry](const Controller& controller) { return !controller.paused && controller.path == entry.first; });
    });
    for (const auto& controller : state.controllers) {
        if (controller.paused || controller.path.empty()) continue;
        auto unsaved = state.unsavedLights.find(controller.instance);
        auto profile = unsaved == state.unsavedLights.end() ? ReadLightProfile(controller) : unsaved->second;
        auto existing = state.lights.find(controller.path);
        if (!profile) {
            if (existing != state.lights.end()) state.lights.erase(existing);
        } else if (existing == state.lights.end() || existing->second.profile != *profile) {
            state.lights.insert_or_assign(controller.path, LightPlayback{*profile, 0, 0, 0, false, ++state.lightRevision});
        }
    }
}

void SendDueLight(HWND window, WindowState& state) {
    KillTimer(window, LightTimer);
    if (state.scanning || state.lightBusy || state.editingLight) return;
    auto now = GetTickCount64();
    for (const auto& controller : state.controllers) {
        auto playback = state.lights.find(controller.path);
        if (playback == state.lights.end() || playback->second.next > now) continue;
        state.lightBusy = true;
        try {
            auto mailbox = state.mailbox;
            auto color = playback->second.profile.Output(playback->second.index);
            bool initialize = playback->second.writes == 0;
            auto revision = playback->second.revision;
            std::thread([window, mailbox, controller, color, initialize, revision] {
                auto status = LightSendResult::Failed;
                try {
                    std::lock_guard lock(mailbox->hardware);
                    status = SendLightbar(controller, color, initialize);
                } catch (...) {}
                {
                    std::lock_guard lock(mailbox->gate);
                    mailbox->light = LightCompletion{controller.path, status, revision};
                }
                PostMessageW(window, LightReady, 0, 0);
            }).detach();
        } catch (...) {
            state.lightBusy = false;
            playback->second.next = now + 2000;
            ScheduleLights(window, state);
        }
        return;
    }
    ScheduleLights(window, state);
}

void ApplyLight(HWND window, WindowState& state) {
    std::optional<LightCompletion> result;
    {
        std::lock_guard lock(state.mailbox->gate);
        result = std::exchange(state.mailbox->light, std::nullopt);
    }
    if (!result) return;
    state.lightBusy = false;
    auto found = state.lights.find(result->path);
    if (found != state.lights.end() && found->second.revision == result->revision) {
        auto& playback = found->second;
        int delay = 2000;
        if (result->status == LightSendResult::Sent) {
            if (!playback.writes || playback.profile.count > 1) InvalidateRect(window, nullptr, FALSE);
            ++playback.writes;
            playback.index = (playback.index + 1) % playback.profile.count;
            delay = playback.profile.count > 1 ? playback.profile.interval : playback.writes < 3 ? 1500 : 8000;
        } else if (result->status == LightSendResult::StartingBluetooth) {
            delay = 500;
        } else {
            playback.writes = 0;
        }
        playback.next = GetTickCount64() + delay;
        if (playback.notify && !state.scanning) {
            playback.notify = result->status == LightSendResult::StartingBluetooth;
            if (result->status == LightSendResult::Sent) {
                bool unsaved = std::any_of(state.controllers.begin(), state.controllers.end(), [&](const Controller& item) {
                    return item.path == result->path && state.unsavedLights.contains(item.instance);
                });
                state.error = unsaved ? L"LED applicato per questa sessione." : L"Illuminazione salvata.";
            } else {
                state.error = playback.notify ? L"Attendo la fine dell’animazione Bluetooth…" :
                    L"Invio LED in attesa del controller.";
            }
            InvalidateRect(window, nullptr, FALSE);
        }
    }
    ScheduleLights(window, state);
}

void SchedulePendingRefresh(HWND window, const WindowState& state) {
    if (state.refreshPending && !IsIconic(window) && !state.scanning && !state.editingLight && !state.testingInput)
        SetTimer(window, DeviceTimer, 350, nullptr);
}

void ChooseLighting(HWND window, WindowState& state, Controller controller) {
    state.editingLight = true;
    ScheduleLights(window, state);
    auto current = state.lights.find(controller.path);
    auto profile = EditLightProfile(window, current == state.lights.end() ? LightProfile{} : current->second.profile);
    state.editingLight = false;
    if (profile && !state.demo) {
        if (SaveLightProfile(controller, *profile)) state.unsavedLights.erase(controller.instance);
        else state.unsavedLights.insert_or_assign(controller.instance, *profile);
        state.lights.insert_or_assign(controller.path, LightPlayback{*profile, 0, 0, 0, true, ++state.lightRevision});
        state.error = L"Invio dell’illuminazione…";
        InvalidateRect(window, nullptr, FALSE);
    }
    ScheduleLights(window, state);
    SchedulePendingRefresh(window, state);
}

void StartScan(HWND window, WindowState& state, const Controller* change = nullptr, bool background = false) {
    if (state.demo || state.scanning || state.editingLight || state.testingInput) return;
    KillTimer(window, DeviceTimer);
    state.refreshPending = false;
    state.scanning = true;
    state.backgroundScan = background;
    if (change) state.error = change->usbAuthorizationNeeded ? L"Attendo la conferma di Windows…" :
        L"Modifica della connessione in corso…";
    if (!background) {
        EnableWindow(state.refresh, FALSE);
        Layout(window, state);
    }
    try {
        auto mailbox = state.mailbox;
        std::optional<Controller> controller;
        bool release = change && !change->usbAuthorizationNeeded && !change->paused && state.lights.contains(change->path);
        if (change) controller = *change;
        std::thread([window, mailbox, controller = std::move(controller), release] {
            Completion result;
            try {
                std::lock_guard lock(mailbox->hardware);
                if (release && controller->bluetooth) {
                    SendLightbar(*controller, RGB(0,0,0), false);
                }
                const bool usb = controller && !controller->bluetooth && !controller->usbAuthorizationNeeded;
                const bool saving = usb && !controller->paused && SetUsbStandby(*controller, true);
                if (controller) {
                    auto outcome = controller->usbAuthorizationNeeded ? RequestUsbAuthorization(window, *controller) :
                        ChangeConnection(*controller);
                    result.message = std::move(outcome.message);
                    result.changedInstance = controller->instance;
                    result.needsAuthorization = outcome.needsAuthorization;
                }
                result.scan = ScanControllers();
                if (usb) {
                    for (int attempt = 0; ; ++attempt) {
                        auto& devices = result.scan.controllers;
                        auto pad = std::find_if(devices.begin(), devices.end(), [&](const Controller& c) {
                            return !c.bluetooth && c.instance == controller->instance;
                        });
                        if (pad != devices.end() && pad->paused && !controller->paused) {
                            result.message = saving ? L"Comandi in pausa. Richiesto risparmio energetico USB." :
                                L"Comandi in pausa. Invio del risparmio energetico non riuscito.";
                            break;
                        }
                        if (pad != devices.end() && !pad->path.empty() && !pad->paused) {
                            if (controller->paused || saving) {
                                if (!SetUsbStandby(*pad, false))
                                    result.message += L" Ripristino fallito. Ricollega il cavo.";
                                else if (controller->paused)
                                    result.message = L"USB riattivata. Microfono disattivato.";
                            }
                            break;
                        }
                        if (!controller->paused || attempt == 5 || result.needsAuthorization) break;
                        Sleep(150);
                        result.scan = ScanControllers();
                    }
                }
            } catch (...) {
                result.scan.error = L"Operazione interrotta. Premi Aggiorna per riprovare.";
            }
            {
                std::lock_guard lock(mailbox->gate);
                mailbox->result = std::move(result);
            }
            PostMessageW(window, ScanReady, 0, 0);
        }).detach();
    } catch (...) {
        state.scanning = state.backgroundScan = false;
        state.error = L"Impossibile avviare la ricerca.";
        EnableWindow(state.refresh, TRUE);
        Layout(window, state);
        ScheduleLights(window, state);
    }
}

void ApplyScan(HWND window, WindowState& state) {
    auto& mailbox = *state.mailbox;
    std::optional<Completion> result;
    {
        std::lock_guard lock(mailbox.gate);
        result = std::exchange(mailbox.result, std::nullopt);
    }
    if (!result) return;
    const bool background = state.backgroundScan;
    const auto previousError = state.error;
    bool summaryChanged = false;
    if (result->scan.error.empty()) {
        for (auto& reading : result->scan.controllers) {
            auto previous = std::find_if(state.detected.begin(), state.detected.end(),
                [&reading](const Controller& item) { return item.instance == reading.instance && RosterKey(item)==RosterKey(reading); });
            if (previous != state.detected.end()) {
                StabilizeBatteryReading(reading, *previous);
                reading.usbAuthorizationNeeded = previous->usbAuthorizationNeeded;
            }
        }
        summaryChanged = state.detected != result->scan.controllers;
        state.detected = std::move(result->scan.controllers);
    }
    if (!result->changedInstance.empty()) {
        auto changed = std::find_if(state.detected.begin(), state.detected.end(),
            [&result](const Controller& item) { return item.instance == result->changedInstance; });
        if (changed != state.detected.end()) changed->usbAuthorizationNeeded = result->needsAuthorization;
    }
    auto cards = state.roster.Cards(state.detected);
    const bool changed = cards != state.controllers;
    if (changed) state.controllers = std::move(cards);
    ConfigureLights(state);
    state.error = result->scan.error.empty() ? std::move(result->message) : std::move(result->scan.error);
    state.scanning = state.backgroundScan = false;
    if (!background) EnableWindow(state.refresh, TRUE);
    if (!background || changed) Layout(window, state);
    else if (summaryChanged || previousError != state.error) InvalidateRect(window,nullptr,FALSE);

    // A click during a battery read must never be applied to a different device.
    if (auto button = std::exchange(state.pendingButton,nullptr)) {
        const int id = GetDlgCtrlID(button);
        if (id >= int(CardButton)) {
            const size_t index = (id-CardButton)/ButtonsPerCard;
            if (index < state.controllers.size() && state.pendingTarget) {
                const auto& before = *state.pendingTarget;
                const auto& after = state.controllers[index];
                if (RosterKey(before) == RosterKey(after) && before.path == after.path &&
                    before.paused == after.paused && before.usbAuthorizationNeeded == after.usbAuthorizationNeeded)
                    PostMessageW(window,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),reinterpret_cast<LPARAM>(button));
            }
        }
        state.pendingTarget.reset();
    }
    ScheduleLights(window, state);
    SchedulePendingRefresh(window, state);
}

void RefreshCards(HWND window, WindowState& state, bool saved) {
    state.controllers = state.roster.Cards(state.detected);
    ConfigureLights(state);
    state.error = saved ? L"" : L"Impossibile salvare l’elenco dei controller.";
    Layout(window, state);
    ScheduleLights(window, state);
}

UINT ShowMenu(HWND owner, HWND anchor, HMENU menu) {
    RECT bounds{};
    GetWindowRect(anchor, &bounds);
    return TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN | TPM_RIGHTBUTTON,
        bounds.right, bounds.bottom, 0, owner, nullptr);
}

void ShowDockMenu(HWND window, WindowState& state) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, L"Apri DualSense Studio");
    if (std::any_of(state.controllers.begin(), state.controllers.end(),
        [](const Controller& card) { return card.offline; }))
        AppendMenuW(menu, MF_STRING, 4, L"Nascondi controller non collegati");
    if (state.roster.HasRemoved()) {
        AppendMenuW(menu, MF_STRING, 3, L"Ripristina controller rimossi");
        AppendMenuW(menu, MF_STRING, 5, L"Cancella controller rimossi…");
    }
    AppendMenuW(menu, MF_GRAYED, 0, L"Ricordami di controllare la base");
    for (UINT minutes : {30u, 60u, 120u}) {
        auto label = L"Tra " + std::to_wstring(minutes) + L" minuti";
        AppendMenuW(menu, MF_STRING, minutes, label.c_str());
    }
    if (state.dockActive) AppendMenuW(menu, MF_STRING, 2, L"Annulla promemoria");
    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(window);
    UINT choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, window, nullptr);
    DestroyMenu(menu);
    if (choice == 1) ShowWindow(window, SW_RESTORE);
    if (choice == 3) RefreshCards(window,state,state.roster.RestoreRemoved());
    if (choice == 4) RefreshCards(window, state, state.roster.HideOffline(state.controllers));
    if (choice == 5 && MessageBoxW(window,
        L"Cancellare le schede rimosse e i relativi colori personalizzati?\n"
        L"I controller collegati riappariranno subito. Gli altri torneranno alla riconnessione.",
        L"Cancella controller rimossi", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) == IDYES)
        RefreshCards(window, state, state.roster.ClearRemoved());
    if (choice == 2) {
        KillTimer(window, DockTimer);
        state.dockActive = false;
    }
    if ((choice == 30 || choice == 60 || choice == 120) && SetTimer(window, DockTimer, choice * 60000u, nullptr)) {
        state.dockActive = true;
    }
}

struct AppearanceRow {
    const wchar_t* label;
    const ShellVariant* variant;
    bool edge, checked;
};

void ShowCardMenu(HWND window, HWND anchor, WindowState& state, const Controller& controller) {
    if (controller.UnidentifiedUsb()) {
        MessageBoxW(window,L"Identità USB non disponibile. Premi Aggiorna o ricollega il controller per associare il colore al dispositivo.",
            L"Colore controller",MB_ICONINFORMATION);
        return;
    }
    const auto key = RosterKey(controller);
    const auto chosen = controller.appearanceOverride;
    auto menu = CreatePopupMenu();
    if (!menu) return;
    auto variants = ShellVariants();
    std::vector<AppearanceRow> rows;
    rows.reserve(2 * variants.size() + 4);
    std::vector<std::wstring> codes;
    constexpr UINT RemoveItem = 1, AutomaticColor = 2, ForgetColor = 3, Suggestion = 4, FirstColor = 10;
    auto append = [&](HMENU parent, UINT_PTR id, AppearanceRow row, UINT flags = 0) {
        rows.push_back(row);
        return AppendMenuW(parent, MF_OWNERDRAW | flags, id, reinterpret_cast<LPCWSTR>(&rows.back()));
    };
    const auto raw=controller.factoryColor;
    const bool unknown=controller.name==L"DualSense" && raw.size()==2 && StyleFor(raw).code.empty();
    const bool canLearn=unknown && !controller.factoryToken.empty() && !controller.offline &&
        !controller.paused && !controller.bluetooth;
    auto automatic=unknown ? L"Automatico · "+raw : std::wstring(L"Automatico");
    append(menu, AutomaticColor, {automatic.c_str(), nullptr, false, chosen.empty()});
    const auto hint=controller.editionHint;
    std::wstring hintLabel;
    if(chosen.empty() && !hint.empty() && !controller.factoryToken.empty() && !controller.offline) {
        for(const auto& v:variants) if(hint==v.code) {
            hintLabel=std::wstring(L"Possibile ")+v.name+L"?";
            append(menu,Suggestion,{hintLabel.c_str(),&v,false,false});
            break;
        }
    }
    if(unknown && controller.shellCode!=raw)
        append(menu, ForgetColor, {L"Dimentica associazione",nullptr,false,false});
    auto standard = CreatePopupMenu();
    bool standardChecked = false;
    const wchar_t* groups[] = {L"Colori classici e Chroma", L"Hyperpop e Prism",
        L"Edizioni speciali · A–G", L"Edizioni speciali · H–Z", L"DualSense Edge"};
    for (int group = 0; group < 5; ++group) {
        const bool edge = group == 4;
        if (!edge && !standard) continue;
        auto colors = CreatePopupMenu();
        if (!colors) continue;
        bool selected = false;
        std::vector<const ShellVariant*> list;
        for (const auto& v : variants) {
            std::wstring_view id(v.code);
            if (edge) {
                if (id != L"00" && id != L"01" && id != L"30") continue;
            } else {
                const bool classic = id <= L"12" || id == L"ZB";
                const bool collection = (id >= L"N1" && id <= L"N3") || (id >= L"NK" && id <= L"NM");
                const int category = classic ? 0 : collection ? 1 : v.name[0] < L'H' ? 2 : 3;
                if (category != group) continue;
            }
            list.push_back(&v);
        }
        if (group == 2 || group == 3)
            std::sort(list.begin(),list.end(),[](auto a,auto b){return _wcsicmp(a->name,b->name)<0;});
        for (auto v : list) {
            auto code = std::wstring(edge ? L"E" : L"D") + v->code;
            selected |= chosen == code;
            append(colors, FirstColor + codes.size(), {v->name, v, edge, chosen == code});
            codes.push_back(code);
        }
        if (!append(edge ? menu : standard, reinterpret_cast<UINT_PTR>(colors),
                {groups[group], nullptr, edge, selected}, MF_POPUP)) DestroyMenu(colors);
        if (!edge) standardChecked |= selected;
        if (group == 3 && !append(menu, reinterpret_cast<UINT_PTR>(standard),
                {L"DualSense", nullptr, false, standardChecked}, MF_POPUP)) DestroyMenu(standard);
    }
    append(menu, RemoveItem, {L"Rimuovi dall’elenco", nullptr, false, false});
    auto action = ShowMenu(window, anchor, menu);
    DestroyMenu(menu);
    if (action == RemoveItem) RefreshCards(window, state, state.roster.Remove(key));
    else if (action == AutomaticColor) RefreshCards(window, state, state.roster.SetColor(key, L""));
    else if (action == Suggestion && !hint.empty()) {
        auto msg=L"Il prefisso del seriale coincide con un esemplare di "+StyleFor(hint).name+
            L", ma il codice colore è condiviso.\n\nConfermi questa edizione solo per questo controller?";
        if(MessageBoxW(window,msg.c_str(),L"Verifica edizione",MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)==IDYES)
            RefreshCards(window,state,state.roster.SetColor(key,L"D"+hint));
    }
    else if (action == ForgetColor) {
        auto msg=L"Rimuovere l’associazione locale per tutti i DualSense con codice "+raw+L"?";
        if(MessageBoxW(window,msg.c_str(),L"Colore automatico",MB_YESNO|MB_DEFBUTTON2)==IDYES)
            RefreshCards(window,state,state.roster.SetFactoryColor(key,raw,L""));
    } else if (action >= FirstColor && action - FirstColor < codes.size()) {
        const auto& selected=codes[action-FirstColor];
        auto artwork=selected.substr(1);
        if(canLearn && selected.front()==L'D' && MissingEdition(artwork)) {
            auto msg=L"Usare "+StyleFor(artwork).name+L" per tutti i DualSense con codice "+raw+
                L" su questo PC?\n\nSì attiva il riconoscimento automatico. No modifica solo questo controller.";
            int answer=MessageBoxW(window,msg.c_str(),L"Colore automatico",MB_YESNOCANCEL|MB_DEFBUTTON2);
            if(answer==IDCANCEL) return;
            if(answer==IDYES) {
                RefreshCards(window,state,state.roster.SetFactoryColor(key,raw,artwork));
                return;
            }
        }
        RefreshCards(window, state, state.roster.SetColor(key,selected));
    }
}

LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto state = reinterpret_cast<WindowState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!state) return DefWindowProcW(window, message, wparam, lparam);
    switch (message) {
        case WM_CREATE: {
            ApplyWindowTheme(window);
            auto instance = reinterpret_cast<CREATESTRUCTW*>(lparam)->hInstance;
            state->title = CreateFontW(-33, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            state->heading = CreateFontW(-22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            state->body = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
            const DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW;
            state->refresh = CreateWindowW(L"BUTTON", L"Aggiorna", style, 0, 0, 0, 0, window,
                reinterpret_cast<HMENU>(RefreshButton), instance, nullptr);
            state->calibrate = CreateWindowW(L"BUTTON", L"Calibrazione", style, 0, 0, 0, 0, window,
                reinterpret_cast<HMENU>(CalibrateButton), instance, nullptr);
            if (!state->title || !state->heading || !state->body || !state->refresh ||
                !state->calibrate) return -1;
            if (!state->demo) {
                auto& tray = state->tray;
                tray.cbSize = sizeof(tray);
                tray.hWnd = window;
                tray.uID = 1;
                tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
                tray.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(100));
                tray.uCallbackMessage = TrayMessage;
                lstrcpyW(tray.szTip, L"DualSense Studio");
                Shell_NotifyIconW(NIM_ADD, &tray);
                DEV_BROADCAST_DEVICEINTERFACE_W filter{};
                filter.dbcc_size = sizeof(filter);
                filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
                HidD_GetHidGuid(&filter.dbcc_classguid);
                state->notifications = RegisterDeviceNotificationW(window, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
                SetTimer(window, BatteryTimer, 30000, nullptr);
            }
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto limits = reinterpret_cast<MINMAXINFO*>(lparam);
            limits->ptMinTrackSize = {650, 360};
            return 0;
        }
        case WM_WINDOWPOSCHANGING: {
            auto pos = reinterpret_cast<WINDOWPOS*>(lparam);
            if (!(pos->flags & SWP_NOSIZE)) pos->flags |= SWP_NOCOPYBITS;
            break;
        }
        case WM_SIZE:
            if (wparam != SIZE_MINIMIZED && state->refresh) Layout(window, *state);
            if (!state->demo && wparam == SIZE_MINIMIZED) {
                state->refreshPending = true;
                KillTimer(window, DeviceTimer);
            } else {
                SchedulePendingRefresh(window, *state);
            }
            return 0;
        case WM_VSCROLL: {
            SCROLLINFO scroll{sizeof(SCROLLINFO), SIF_TRACKPOS};
            GetScrollInfo(window, SB_VERT, &scroll);
            int next = state->scroll;
            switch (LOWORD(wparam)) {
                case SB_LINEUP: next -= 32; break;
                case SB_LINEDOWN: next += 32; break;
                case SB_PAGEUP: next -= CardStep; break;
                case SB_PAGEDOWN: next += CardStep; break;
                case SB_THUMBTRACK: next = scroll.nTrackPos; break;
                default: return 0;
            }
            Layout(window, *state, next);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            state->wheelRemainder += GET_WHEEL_DELTA_WPARAM(wparam) * 72;
            const int pixels = state->wheelRemainder / WHEEL_DELTA;
            state->wheelRemainder %= WHEEL_DELTA;
            Layout(window, *state, state->scroll - pixels);
            return 0;
        }
        case WM_MEASUREITEM: {
            auto item = reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
            if (item->CtlType != ODT_MENU || !item->itemData) break;
            auto& row = *reinterpret_cast<const AppearanceRow*>(item->itemData);
            item->itemWidth = row.variant ? 324 : 225;
            item->itemHeight = row.variant ? 36 : 34;
            return TRUE;
        }
        case WM_DRAWITEM: {
            const auto item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
            if (item->CtlType == ODT_MENU && item->itemData) {
                auto& row = *reinterpret_cast<const AppearanceRow*>(item->itemData);
                auto rect = item->rcItem;
                const bool hot = item->itemState & ODS_SELECTED;
                Fill(item->hDC, rect, hot ? RGB(40, 82, 117) : row.checked ? RGB(26, 57, 78) : Surface);
                if (row.checked) Text(item->hDC, L"✓", {rect.left+6, rect.top, rect.left+25, rect.bottom},
                    state->body, Accent, DT_SINGLELINE | DT_VCENTER);
                rect.left += 26;
                if (row.variant) {
                    const auto& v = *row.variant;
                    RECT preview{rect.left-8, rect.top-7, rect.left+54, rect.bottom+7};
                    if (!state->art.Draw(item->hDC, preview, row.edge, {v.name, v.color, v.finish, v.code}))
                        Rounded(item->hDC, {rect.left+10, rect.top+8, rect.left+32, rect.bottom-8}, 8, v.color, Border);
                    rect.left += 54;
                }
                Text(item->hDC, row.label, rect, state->body, row.checked ? Accent : Ink, DT_SINGLELINE | DT_VCENTER);
                return TRUE;
            }
            const auto index = item->CtlID >= CardButton ? (item->CtlID - CardButton) / ButtonsPerCard :
                state->controllers.size();
            const bool primary = index < state->controllers.size() &&
                (item->CtlID - CardButton) % ButtonsPerCard == Connection &&
                (state->controllers[index].paused || state->controllers[index].usbAuthorizationNeeded) &&
                !(item->itemState & ODS_DISABLED);
            auto color = primary ? Accent : item->itemState & ODS_SELECTED ? RGB(40, 82, 117) : ButtonFill;
            Fill(item->hDC, item->rcItem, index < state->controllers.size() ? Surface : Background);
            Rounded(item->hDC, item->rcItem, 9, color, primary ? Accent : Border);
            wchar_t text[48]{};
            GetWindowTextW(item->hwndItem, text, static_cast<int>(std::size(text)));
            Text(item->hDC, text, item->rcItem, state->body,
                primary ? Background : item->itemState & ODS_DISABLED ? Quiet : Ink, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
            if (item->itemState & ODS_FOCUS) {
                RECT focus = item->rcItem;
                InflateRect(&focus, -4, -4);
                DrawFocusRect(item->hDC, &focus);
            }
            return TRUE;
        }
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window, &paint);
            // Compose the damaged area off-screen before replacing the previous frame.
            const RECT& r = paint.rcPaint;
            const int w = r.right-r.left, h = r.bottom-r.top;
            RECT client{};
            GetClientRect(window,&client);
            if (auto buffer = w && h ? state->PaintBuffer(dc,client.right,client.bottom) : nullptr) {
                const int saved = SaveDC(buffer);
                if (saved) IntersectClipRect(buffer,r.left,r.top,r.right,r.bottom);
                DrawContent(window,buffer,*state);
                if (saved) RestoreDC(buffer,saved);
                BitBlt(dc,r.left,r.top,w,h,buffer,r.left,r.top,SRCCOPY);
            } else if (w && h) DrawContent(window,dc,*state);
            EndPaint(window, &paint);
            return 0;
        }
        case WM_PRINTCLIENT:
            DrawContent(window, reinterpret_cast<HDC>(wparam), *state);
            return 0;
        case TrayMessage:
            if (lparam == WM_RBUTTONUP) ShowDockMenu(window, *state);
            if (lparam == WM_LBUTTONDBLCLK) { ShowWindow(window, SW_RESTORE); SetForegroundWindow(window); }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wparam) == RefreshButton) StartScan(window, *state);
            if (LOWORD(wparam) == CalibrateButton) {
                if (state->testingInput || state->editingLight) return 0;
                if (state->scanning) {
                    state->openCalibration = true;
                    return 0;
                }
                state->testingInput = true;
                auto devices = [state] {
                    if (state->demo) return state->controllers;
                    std::lock_guard lock(state->mailbox->hardware);
                    auto scan = ScanControllers();
                    auto list = std::move(scan.controllers);
                    std::erase_if(list,[](const auto& c){ return c.offline || c.paused || c.path.empty(); });
                    for (auto& c : list) {
                        state->roster.ResolveColor(c);
                        for (const auto& known : state->controllers)
                            if (RosterKey(c)==RosterKey(known)) c.appearanceOverride=known.appearanceOverride;
                    }
                    std::stable_partition(list.begin(),list.end(),[](const auto& c){return !c.bluetooth;});
                    return list;
                };
                auto list = devices();
                Controller selected = list.empty() ? Controller{} : list.front();
                ShowInputTest(window, selected, state->demo,
                    [state](const Controller& c){return ActiveLight(*state,c);}, devices);
                state->testingInput = false;
                if (IsWindow(window)) StartScan(window,*state);
                return 0;
            }
            if (HIWORD(wparam) == BN_CLICKED && LOWORD(wparam) >= CardButton) {
                const auto offset = LOWORD(wparam) - CardButton;
                const auto index = offset / ButtonsPerCard;
                const auto action = offset % ButtonsPerCard;
                if (index < state->controllers.size() && index < state->cardButtons.size() &&
                    reinterpret_cast<HWND>(lparam) == state->cardButtons[index][action] &&
                    IsWindowVisible(state->cardButtons[index][action]) && (!state->scanning || state->backgroundScan) &&
                    !state->editingLight && !state->testingInput) {
                    auto& controller = state->controllers[index];
                    if (state->backgroundScan) {
                        state->pendingButton = state->cardButtons[index][action];
                        state->pendingTarget = controller;
                        return 0;
                    }
                    if (action == CardMenu) {
                        ShowCardMenu(window, reinterpret_cast<HWND>(lparam), *state, controller);
                    } else if (action == Lighting) {
                        ChooseLighting(window, *state, controller);
                    } else if (action == InputTest) {
                        state->testingInput = true;
                        ScheduleLights(window, *state);
                        ShowInputTest(window, controller, state->demo,
                            [state](const Controller& target) { return ActiveLight(*state, target); });
                        state->testingInput = false;
                        if (IsWindow(window)) StartScan(window, *state);
                    } else if (state->demo) {
                        controller.paused = !controller.paused;
                        controller.bluetooth = false;
                        controller.battery = controller.paused ? L"Livello non letto" : L"In carica · circa 45%";
                        controller.percent = controller.paused ? -1 : 45;
                        controller.batteryState = controller.paused ? BatteryState::Unavailable : BatteryState::Charging;
                        auto original = std::find_if(state->detected.begin(), state->detected.end(),
                            [&controller](const Controller& device) { return device.instance == controller.instance; });
                        if (original != state->detected.end()) *original = controller;
                        Layout(window, *state);
                    } else if (CanChangeConnection(controller)) {
                        StartScan(window, *state, &controller);
                    }
                }
            }
            return 0;
        case WM_DEVICECHANGE:
            if (!state->demo && (wparam == DBT_DEVNODES_CHANGED ||
                wparam == DBT_DEVICEARRIVAL || wparam == DBT_DEVICEREMOVECOMPLETE)) {
                state->refreshPending = true;
                SchedulePendingRefresh(window, *state);
            }
            break;
        case WM_TIMER:
            if (wparam == DockTimer && state->dockActive) {
                KillTimer(window, DockTimer);
                state->dockActive = false;
                auto notice = state->tray;
                notice.uFlags = NIF_INFO;
                notice.dwInfoFlags = NIIF_INFO;
                lstrcpyW(notice.szInfoTitle, L"Base di ricarica");
                lstrcpyW(notice.szInfo, L"È ora di controllare la carica dei controller sulla base.");
                if (!state->demo) Shell_NotifyIconW(NIM_MODIFY, &notice);
                return 0;
            }
            if (wparam == DeviceTimer) {
                KillTimer(window, DeviceTimer);
                if (state->refreshPending && !IsIconic(window)) StartScan(window, *state);
            } else if (wparam == BatteryTimer && !IsIconic(window)) {
                StartScan(window, *state, nullptr, true);
            } else if (wparam == LightTimer) {
                SendDueLight(window, *state);
            }
            return 0;
        case ScanReady:
            ApplyScan(window, *state);
            if (std::exchange(state->openCalibration,false))
                PostMessageW(window,WM_COMMAND,CalibrateButton,0);
            return 0;
        case LightReady:
            ApplyLight(window, *state);
            return 0;
        case WM_DESTROY:
            if (!state->demo) Shell_NotifyIconW(NIM_DELETE, &state->tray);
            KillTimer(window, DockTimer);
            if (state->notifications) UnregisterDeviceNotification(state->notifications);
            KillTimer(window, BatteryTimer);
            KillTimer(window, DeviceTimer);
            KillTimer(window, LightTimer);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR arguments, int show) {
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (args && count >= 2 && std::wstring_view(args[1]) == L"--autorizza-usb") {
        DWORD result = ERROR_INVALID_PARAMETER;
        try {
            if (count == 4) result = ConfigureUsbAuthorization(args[2], args[3]);
        } catch (...) {
            result = ERROR_GEN_FAILURE;
        }
        LocalFree(args);
        return static_cast<int>(result);
    }
    if (args) LocalFree(args);
    WindowState state(std::wstring(arguments) == L"--anteprima");
    if (state.demo) {
        state.detected = {
            {L"", L"DualSense", false, L"In carica · circa 45%", 45, false, L"02", L"demo-red", BatteryState::Charging},
            {L"", L"DualSense", true, L"Batteria · circa 75%", 75, false, L"06", L"demo-camouflage", BatteryState::OnBattery}
        };
    } else {
        state.roster.Load();
    }
    state.controllers = state.roster.Cards(state.detected);
    const wchar_t windowClass[] = L"DualSenseStudioCppWindow";
    WNDCLASSW cls{};
    cls.style = CS_HREDRAW | CS_VREDRAW;
    cls.lpfnWndProc = Procedure;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(100));
    cls.lpszClassName = windowClass;
    if (!RegisterClassW(&cls)) return 1;
    const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VSCROLL;
    RECT bounds{0, 0, 790, 530};
    AdjustWindowRectEx(&bounds, style, FALSE, WS_EX_CONTROLPARENT);
    int width = bounds.right - bounds.left;
    int height = bounds.bottom - bounds.top;
    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    int x = workArea.left + std::max(0, (static_cast<int>(workArea.right - workArea.left) - width) / 2);
    int y = workArea.top + std::max(0, (static_cast<int>(workArea.bottom - workArea.top) - height) / 2);
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, windowClass, L"DualSense Studio",
        style, x, y, width, height, nullptr, nullptr, instance, &state);
    if (!window) return 1;
    ShowWindow(window, show);
    Layout(window, state);
    StartScan(window, state);
    MSG message{};
    BOOL read;
    while ((read = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (IsDialogMessageW(window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return read < 0 ? 1 : static_cast<int>(message.wParam);
}
