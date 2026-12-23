#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "InputTest.h"
#include "Calibration.h"

#include "Lighting.h"
#include "WindowTheme.h"
#include "PadInput.h"
#include "PadArt.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <functional>
#include <mutex>
#include <numbers>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>

namespace {

constexpr wchar_t WindowClass[] = L"DualSenseStudioInputTestWindow";
constexpr int Width = 958, Height = 616;
constexpr WORD ResetButton = 310, AdvancedButton = 311, RetryButton = 312, VibrateButton = 313, TriggerButton = 314;
constexpr WORD PickButton=315, CenterButton=316, RangeButton=317;

constexpr UINT TriggerUpdate = WM_APP + 31;
constexpr UINT VibrationUpdate = WM_APP + 30;
constexpr UINT_PTR UpdateTimer = 1;
constexpr ULONGLONG SignalTimeout = 550;
constexpr COLORREF Background = RGB(9, 15, 24);
constexpr COLORREF Surface = RGB(19, 32, 47);
constexpr COLORREF Border = RGB(42, 54, 76);
constexpr COLORREF Ink = RGB(244, 247, 255);
constexpr COLORREF Quiet = RGB(171, 185, 211);
constexpr COLORREF Accent = RGB(108, 215, 255);
constexpr COLORREF Mint = RGB(135, 224, 186);
constexpr COLORREF Charge = RGB(255, 199, 119);

constexpr const wchar_t* ButtonNames[] = {
    L"□", L"×", L"○", L"△", L"L1", L"R1", L"L2", L"R2", L"Crea", L"Opzioni", L"L3", L"R3", L"PS",
    L"Touchpad", L"Mute", nullptr, L"Fn sx", L"Fn dx", L"Leva sx", L"Leva dx"
};
constexpr const wchar_t* Directions[] = {L"↑", L"↗", L"→", L"↘", L"↓", L"↙", L"←", L"↖"};

enum class ReaderState { Opening, Reading, Unavailable, Disconnected };

struct TrailPoint {
    int x = 0, y = 0, distance = 0;
};

using StickTrace = std::array<TrailPoint, 32>;

bool RecordPoint(StickTrace& trace, int rawX, int rawY) {
    int x = 2 * rawX - 255;
    int y = 2 * rawY - 255;
    int distance = x * x + y * y;
    if (distance < 38 * 38) return false;
    constexpr double pi = std::numbers::pi_v<double>;
    auto sector = static_cast<size_t>((std::atan2(y, x) + pi) * trace.size() / (2 * pi));
    auto& previous = trace[std::min(sector, trace.size() - 1)];
    if (distance <= previous.distance) return false;
    previous = {x, y, distance};
    return true;
}

auto InputValues(const PadInput& input) {
    return std::tie(input.leftX, input.leftY, input.rightX, input.rightY,
        input.leftTrigger, input.rightTrigger, input.hat, input.buttons, input.hasExtendedButtons);
}

struct Reading {
    PadInput current;
    CalibrationInput calibration;
    std::array<ULONGLONG, 24> held{};
    StickTrace left, right;
    int leftPeak = 0, rightPeak = 0;
    ReaderState state = ReaderState::Opening;
    ULONGLONG sampleTime = 0, revision = 0;

    void Reset() {
        left = {};
        right = {};
        leftPeak = rightPeak = 0;
        ++revision;
    }

    void Publish(const PadInput& sample) {
        const bool changed = state != ReaderState::Reading || InputValues(current) != InputValues(sample);
        current = sample;
        if(calibration.tracking) {
            calibration.left.record(sample.leftX,sample.leftY);
            calibration.right.record(sample.rightX,sample.rightY);
        }
        sampleTime = GetTickCount64();
        for (int i = 0; i < 20; ++i)
            if (sample.buttons & (1u << i)) held[i] = sampleTime;
        if (sample.hat >= 0 && sample.hat < 8) {
            held[20 + sample.hat / 2] = sampleTime;
            held[20 + ((sample.hat + 1) / 2) % 4] = sampleTime;
        }
        state = ReaderState::Reading;
        const bool leftExtended = RecordPoint(left, sample.leftX, sample.leftY);
        const bool rightExtended = RecordPoint(right, sample.rightX, sample.rightY);
        if (changed || leftExtended || rightExtended || sample.leftTrigger > leftPeak || sample.rightTrigger > rightPeak)
            ++revision;
        leftPeak = std::max(leftPeak, sample.leftTrigger);
        rightPeak = std::max(rightPeak, sample.rightTrigger);
    }
};

struct TestState {
    TestState(const Controller& target, bool preview) : controller(target), demo(preview) {}

    Controller controller;
    PadArt art;
    LightReader light;
    ControllerList devices;
    bool repaintFace = false;
    std::wstring instruction;
    std::optional<COLORREF> led;
    std::array<float,24> glow{};
    std::optional<COLORREF> paintedLed;
    HDC face = nullptr;
    HBITMAP faceBitmap = nullptr;
    HGDIOBJ original = nullptr;
    bool demo;
    bool hasSignal = false;
    ULONGLONG demoStart = 0;
    HWND retry = nullptr;
    HFONT title = nullptr, body = nullptr, strong = nullptr;
    HDC buffer = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ oldBitmap = nullptr;
    HANDLE stop = nullptr;
    std::thread worker;
    HANDLE cancelTriggers = nullptr;
    std::thread triggers;
    std::wstring triggerText;
    bool triggerError = false;
    HANDLE cancelVibration = nullptr;
    std::thread vibration;
    std::wstring vibrationText;
    bool vibrationError = false;
    std::mutex gate;
    Reading shared{};
    Reading visible{};

    ~TestState() {
        Stop();

        if (cancelVibration) SetEvent(cancelVibration);
        if (cancelTriggers) SetEvent(cancelTriggers);
        if (triggers.joinable()) triggers.join();
        if (cancelTriggers) CloseHandle(cancelTriggers);
        if (vibration.joinable()) vibration.join();
        if (cancelVibration) CloseHandle(cancelVibration);
        if (face && original) SelectObject(face, original);
        if (faceBitmap) DeleteObject(faceBitmap);
        if (face) DeleteDC(face);
        if (stop) CloseHandle(stop);
        if (buffer && oldBitmap) SelectObject(buffer, oldBitmap);
        if (bitmap) DeleteObject(bitmap);
        if (buffer) DeleteDC(buffer);
        if (title) DeleteObject(title);
        if (body) DeleteObject(body);
        if (strong) DeleteObject(strong);
    }

    void Stop() {
        if (stop) SetEvent(stop);
        if (worker.joinable()) worker.join();
    }

    void SetReaderState(ReaderState state) {
        std::lock_guard lock(gate);
        if (state == ReaderState::Opening) shared.sampleTime = 0;
        shared.state = state;
        ++shared.revision;
    }
};

void SampleController(TestState& state) {
    PadInputReader reader;
    try {
        if (WaitForSingleObject(state.stop, 0) != WAIT_TIMEOUT) return;
        if (!reader.Open(state.controller)) {
            state.SetReaderState(ReaderState::Unavailable);
            return;
        }
        if (WaitForSingleObject(state.stop, 0) != WAIT_TIMEOUT) return;
        state.SetReaderState(ReaderState::Reading);
        for (;;) {
            PadInput input{};
            const auto result = reader.ReadNext(input,state.stop);
            if (result == PadReadResult::Stopped) return;
            if (result == PadReadResult::Disconnected) {
                reader.Close();
                state.SetReaderState(ReaderState::Disconnected);
                return;
            }
            std::lock_guard lock(state.gate);
            state.shared.Publish(input);
        }
    } catch (...) {
        reader.Close();
        state.SetReaderState(ReaderState::Unavailable);
    }
}

void StartSampling(HWND window, TestState& state) {
    if (!state.demo) {
        state.Stop();
        if (!state.stop) state.stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ShowWindow(state.retry, SW_HIDE);
        state.SetReaderState(ReaderState::Opening);
        if (state.stop) {
            ResetEvent(state.stop);
            try {
                state.worker = std::thread(SampleController, std::ref(state));
            } catch (...) {
                state.SetReaderState(ReaderState::Unavailable);
            }
        } else {
            state.SetReaderState(ReaderState::Unavailable);
        }
    }
    SetTimer(window, UpdateTimer, 16, nullptr);
}

PadInput DemoInput(ULONGLONG elapsed) {
    const double angle = elapsed / 310.0;
    PadInput input{};
    input.leftX = 128 + static_cast<int>(115 * std::cos(angle));
    input.leftY = 128 + static_cast<int>(115 * std::sin(angle));
    input.rightX = 128 + static_cast<int>(106 * std::cos(angle * .61));
    input.rightY = 128 + static_cast<int>(113 * std::sin(angle * .61));
    input.leftTrigger = static_cast<int>(122 * (1 + std::sin(angle * .55)));
    input.rightTrigger = static_cast<int>(110 * (1 + std::cos(angle * .73)));
    input.hat = static_cast<int>((elapsed / 550) % 9);
    input.buttons = 1u << ((elapsed / 410) % 14);
    input.hasExtendedButtons = true;
    return input;
}

void CalibrationControls(HWND window, TestState& state) {
    bool ready=state.hasSignal && !state.demo && !state.controller.bluetooth;
    for(int id:{CenterButton,RangeButton}) EnableWindow(GetDlgItem(window,id),ready);
    InvalidateRect(window,nullptr,FALSE);
}

void SelectController(TestState& state, Controller selected) {
    state.Stop();
    state.controller=std::move(selected);
    state.shared={};
    state.visible={};
    state.hasSignal=false;
    state.repaintFace=true;
    state.instruction.clear();
    state.glow={};
    state.led=state.light(state.controller);
    state.demoStart=GetTickCount64();
}

void PickController(HWND window,TestState& state) {
    if (!state.devices) return;
    auto list=state.devices();
    HMENU menu=CreatePopupMenu();
    if (!menu) return;
    for (size_t i=0;i<list.size();++i) {
        const auto& c=list[i];
        auto label=std::to_wstring(i+1)+L". "+c.name+(c.bluetooth?L" · Bluetooth":L" · USB");
        if (!c.board.empty()) label+=L" · "+c.board;
        if (c.identity.size()>=5) label+=L" · "+c.identity.substr(c.identity.size()-5);
        const bool current=c.instance==state.controller.instance && c.path==state.controller.path &&
            c.identity==state.controller.identity && c.factoryToken==state.controller.factoryToken;
        AppendMenuW(menu,MF_STRING|(current?MF_CHECKED:0),i+1,label.c_str());
    }
    if (list.empty()) AppendMenuW(menu,MF_GRAYED,0,L"Nessun controller collegato");
    RECT rect{};
    GetWindowRect(GetDlgItem(window,PickButton),&rect);
    const UINT choice=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTALIGN|TPM_NONOTIFY,
        rect.right,rect.bottom,0,window,nullptr);
    DestroyMenu(menu);
    if (!choice || choice>list.size()) return;
    SelectController(state,std::move(list[choice-1]));
    CalibrationControls(window,state);
    StartSampling(window,state);
}

void UpdateReading(HWND window, TestState& state) {
    const auto now = GetTickCount64();
    const auto previous = state.visible.revision;
    if (state.demo) {
        state.visible.Publish(DemoInput(now - state.demoStart));
    } else {
        std::lock_guard lock(state.gate);
        state.visible = state.shared;
    }
    const auto kind = state.visible.state;
    const bool signal = kind == ReaderState::Reading && state.visible.sampleTime &&
        now <= state.visible.sampleTime + SignalTimeout;
    auto led = state.light(state.controller);
    bool animate = led != state.led;
    state.led = led;
    for (size_t i = 0; i < state.glow.size(); ++i) {
        const auto last = state.visible.held[i];
        const float amount = signal && last ? std::clamp((125.f - float(now > last ? now - last : 0)) / 112.f, 0.f, 1.f) : 0.f;
        animate |= amount != state.glow[i];
        state.glow[i] = amount;
    }
    if (!state.devices && signal != state.hasSignal) {
        EnableWindow(GetDlgItem(window,TriggerButton),signal && !state.demo);
        if (!signal && state.cancelTriggers) SetEvent(state.cancelTriggers);
        EnableWindow(GetDlgItem(window,VibrateButton),signal && !state.demo);
        if (!signal && state.cancelVibration) SetEvent(state.cancelVibration);
    }
    if (animate || signal != state.hasSignal || previous != state.visible.revision) {
        const bool changedSignal = state.hasSignal != signal;
        state.hasSignal = signal;
        if (changedSignal && state.devices) {
            CalibrationControls(window,state);
        }
        InvalidateRect(window, nullptr, FALSE);
    }
    if (kind == ReaderState::Unavailable || kind == ReaderState::Disconnected) {
        KillTimer(window, UpdateTimer);
        ShowWindow(state.retry, SW_SHOWNA);
    }
}

void Text(HDC dc, std::wstring_view text, RECT area, HFONT font, COLORREF color, UINT flags = 0) {
    auto previous = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.data(), static_cast<int>(text.size()), &area, flags | DT_NOPREFIX);
    SelectObject(dc, previous);
}

void Fill(HDC dc, const RECT& area, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void Shape(HDC dc, const RECT& area, int radius, COLORREF color, COLORREF border) {
    SetDCBrushColor(dc, color);
    SetDCPenColor(dc, border);
    RoundRect(dc, area.left, area.top, area.right, area.bottom, radius, radius);
}

void Dot(HDC dc, int x, int y, int radius, COLORREF color) {
    SetDCBrushColor(dc, color);
    SetDCPenColor(dc, color);
    Ellipse(dc, x - radius, y - radius, x + radius + 1, y + radius + 1);
}

// Each sector contributes its peak radial deviation from the unit circle.
std::optional<double> CircularityError(const StickTrace& trace) {
    double sum = 0;
    for (const auto& point : trace) {
        if (!point.distance) return std::nullopt;
        sum += std::abs(std::sqrt(point.distance)/255.0 - 1.0);
    }
    return 100 * sum / trace.size();
}

void PaintStick(HDC dc, const TestState& state, RECT card, std::wstring_view name,
    int x, int y, const StickTrace& trace) {
    Shape(dc, card, 14, Surface, Border);
    const int cx = card.left + 90, cy = card.top + 94;
    const auto error = CircularityError(trace);
    int covered = 0;
    {
        using namespace Gdiplus;
        Graphics g(dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.TranslateTransform(float(cx),float(cy));
        constexpr float radius = 60.f;
        const float arc = 360.f / trace.size();
        SolidBrush face(Color(11,23,39));
        g.FillEllipse(&face,-radius,-radius,120.f,120.f);
        Pen grid(Color(72,101,135),1.f);
        for (size_t i=0; i<trace.size(); ++i) {
            const float angle = 180.f + i*arc;
            const float radians = angle * std::numbers::pi_v<float>/180;
            const float reach = std::sqrt(float(trace[i].distance))/255.f;
            const float r = reach*radius;
            if (r>0) {
                ++covered;
                const float deviation = std::clamp(std::abs(reach-1.f)*3.2f,0.f,1.f);
                // Cyberpunk gradient: turquoise, violet, magenta.
                auto channel = [deviation](float low, float mid, float high) {
                    const float t = deviation * 2.f;
                    return BYTE(std::lround(t < 1.f ? std::lerp(low,mid,t) : std::lerp(mid,high,t-1.f)));
                };
                SolidBrush sector(Color(channel(0,128,255),channel(213,72,31),channel(199,255,177)));
                g.FillPie(&sector,-r,-r,2*r,2*r,angle,arc+.35f);
            }
            if (!error && i%4==0 && !r)
                g.DrawLine(&grid,0.f,0.f,radius*std::cos(radians),radius*std::sin(radians));
        }
        Pen rim(Color(165,157,181,231),1.f);
        g.DrawEllipse(&rim,-radius,-radius,120.f,120.f);
        if (state.hasSignal) {
            float dx=radius*(2*x-255)/255, dy=radius*(2*y-255)/255;
            Pen direction(Color(214,17,32,63),1.6f);
            g.DrawLine(&direction,0.f,0.f,dx,dy);
            SolidBrush marker(Color(13,31,66));
            g.FillEllipse(&marker,dx-4,dy-4,8.f,8.f);
            Pen edge(Color(220,241,255),1.f);
            g.DrawEllipse(&edge,dx-4,dy-4,8.f,8.f);
        }
    }
    constexpr UINT centered = DT_SINGLELINE | DT_CENTER | DT_VCENTER;
    if (error) {
        wchar_t value[24]{};
        std::swprintf(value,std::size(value),L"%.1f%%",*error);
        auto label = [&](const wchar_t* text, int top, int height, HFONT font) {
            RECT area{cx-75,top,cx+75,top+height};
            OffsetRect(&area,0,1);
            Text(dc,text,area,font,Background,centered);
            OffsetRect(&area,0,-1);
            Text(dc,text,area,font,RGB(255,255,255),centered);
        };
        label(L"Errore medio",cy+7,19,state.strong);
        label(value,cy+23,31,state.title);
    } else {
        const auto hint = covered ? std::to_wstring(covered) + L" / " + std::to_wstring(trace.size()) : L"Ruota lo stick";
        Text(dc,hint,{cx-79,cy+62,cx+79,cy+91},state.body,Quiet,centered);
    }
    const int left=card.left+180, top=card.top;
    Text(dc,name,{left,top+20,card.right-4,top+44},state.strong,Ink,DT_SINGLELINE|DT_VCENTER);
    for (int axis : {0,1}) {
        int row=top+54+axis*57;
        wchar_t value[24]=L"—";
        if (state.hasSignal)
            std::swprintf(value,std::size(value),L"%.5f",(2*(axis?y:x)-255)/255.0);
        Text(dc,axis?L"ASSE Y":L"ASSE X",{left,row,card.right-4,row+20},state.body,Quiet,DT_SINGLELINE);
        Text(dc,value,{left,row+19,card.right-4,row+44},state.strong,Ink,DT_SINGLELINE);
    }
}

void PaintTrigger(HDC dc, const TestState& state, RECT card, const wchar_t* name, int raw, int peak,
    COLORREF ink) {
    Shape(dc, card, 14, Surface, Border);
    Text(dc, name, {card.left + 13, card.top + 8, card.left + 47, card.top + 31},
        state.strong, Ink, DT_SINGLELINE | DT_VCENTER);
    const auto percent = [](int value) { return (value * 100 + 127) / 255; };
    auto current = state.hasSignal ? std::to_wstring(percent(raw)) + L"%" : L"—";
    auto values = current + L"  ·  picco " + std::to_wstring(percent(peak)) + L"%";
    Text(dc, values, {card.left + 47, card.top + 8, card.right - 13, card.top + 31},
        state.body, Quiet, DT_SINGLELINE | DT_RIGHT | DT_VCENTER);
    RECT track{card.left + 13, card.top + 37, card.right - 13, card.top + 45};
    Shape(dc, track, 8, Border, Border);
    const int span = track.right - track.left;
    const int level = state.hasSignal ? span * raw / 255 : 0;
    if (level > 0) {
        Shape(dc, {track.left, track.top, track.left + level, track.bottom}, 8, ink, ink);
    }
    if (peak > 0) {
        const int marker = std::min<int>(track.right - 2, track.left + span * peak / 255);
        Fill(dc, {marker, track.top - 3, marker + 2, track.bottom + 3}, Ink);
    }
}

std::wstring PressedButtons(const PadInput& input) {
    std::wstring text;
    if (input.hat >= 0 && input.hat < static_cast<int>(std::size(Directions))) {
        text = std::wstring(L"D-pad ") + Directions[input.hat];
    }
    const size_t count = input.hasExtendedButtons ? std::size(ButtonNames) : 14;
    for (size_t i = 0; i < count; ++i) {
        if (!ButtonNames[i] || !(input.buttons & (1u << i))) continue;
        if (!text.empty()) text += L"  ·  ";
        text += ButtonNames[i];
    }
    return text.empty() ? L"Nessun pulsante premuto" : text;
}

std::wstring InputSummary(const TestState& state) {
    if (state.hasSignal) return PressedButtons(state.visible.current);
    switch (state.visible.state) {
        case ReaderState::Opening: return L"Connessione al controller…";
        case ReaderState::Unavailable: return L"Lettura non disponibile. Controlla la connessione e premi Riprova.";
        case ReaderState::Disconnected: return L"Controller scollegato. Ricollegalo e premi Riprova.";
        default: return L"In attesa di input dal controller…";
    }
}

void PaintLivePad(HDC dc, TestState& state) {
    using namespace Gdiplus;
    constexpr float scale = 375.f/205;
    const auto& choice = state.controller.appearanceOverride;
    const bool edge = choice.empty() ? state.controller.name == L"DualSense Edge" : choice.front() == L'E';
    const bool repaint = std::exchange(state.repaintFace,false) || !state.face || state.paintedLed != state.led;
    if (!state.face) {
        state.face = CreateCompatibleDC(dc);
        state.faceBitmap = CreateCompatibleBitmap(dc,608,394);
        state.original = SelectObject(state.face,state.faceBitmap);
        SelectObject(state.face,GetStockObject(DC_BRUSH));
        SelectObject(state.face,GetStockObject(DC_PEN));
    }
    if (repaint) {
        state.paintedLed = state.led;
        Fill(state.face,{0,0,608,394},Background);
        Shape(state.face,{0,0,608,394},16,Surface,Border);
        auto style = StyleFor(choice.empty() ? state.controller.shellCode : choice.substr(1));
        state.art.Draw(state.face,{0,0,608,394},edge,style,state.led);
    }
    BitBlt(dc,20,82,608,394,state.face,0,0,SRCCOPY);
    if (!state.hasSignal) return;
    const auto& pad = state.visible.current;
    const auto& glow = state.glow;
    const float origin = 324 - 155*scale;
    // Move the original stick caps over their sockets, preserving edition-specific materials.
    POINT caps[2]{};
    for (int side : {0,1}) {
        const int x = std::lround(origin + (side ? 205 : 105)*scale);
        const int y = std::lround(90+100*scale);
        const int dx = std::lround(((side ? pad.rightX : pad.leftX)-127.5)*.117);
        const int dy = std::lround(((side ? pad.rightY : pad.leftY)-127.5)*.117);
        caps[side] = {x+dx,y+dy};
        if (!dx && !dy) continue;
        Dot(dc,x,y,32,RGB(14,20,30));
        int saved = SaveDC(dc);
        auto clip = CreateEllipticRgn(x+dx-31,y+dy-31,x+dx+32,y+dy+32);
        ExtSelectClipRgn(dc,clip,RGN_AND);
        BitBlt(dc,x+dx-31,y+dy-31,63,63,state.face,x-51,y-113,SRCCOPY);
        RestoreDC(dc,saved);
        DeleteObject(clip);
    }
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.TranslateTransform(origin,90);
    g.ScaleTransform(scale,scale);
    auto highlight = [&](float value,float x,float y,float w,float h) {
        if (value <= 0) return;
        RectF r(x-w/2,y-h/2,w,h);
        SolidBrush fill(Color(BYTE(112*value),0,170,255));
        Pen halo(Color(BYTE(62*value),0,191,255),5.f);
        Pen rim(Color(BYTE(255*value),143,244,255),1.6f);
        g.DrawEllipse(&halo,r);
        g.FillEllipse(&fill,r);
        g.DrawEllipse(&rim,r);
    };
    constexpr POINT keys[]={{231,59},{251,81},{274,60},{251,37},
        {0,0},{0,0},{0,0},{0,0},{81,24},{227,24}};
    for (int i : {0,1,2,3,8,9})
        highlight(glow[i],keys[i].x,keys[i].y,i<4?19:8,i<4?19:16);
    for (int i : {0,1}) {
        const auto cap = caps[i];
        highlight(glow[10+i],(cap.x-origin)/scale,(cap.y-90)/scale,34,34);
        const float pressure = (i ? pad.rightTrigger : pad.leftTrigger)/255.f;
        const float x = i ? 252.f : 58.f;
        highlight(glow[4+i],x,11,39,9);
        if (pressure || glow[6+i]) {
            Pen bar(Color(255,87,224,255),3.f);
            bar.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
            g.DrawLine(&bar,x-17,1.f,x-17+34*std::max(pressure,.08f*glow[6+i]),1.f);
        }
        highlight(glow[16+i],i?204:106,140,21,10);
        highlight(glow[18+i],i?279:31,150,15,37);
    }
    highlight(glow[12],155,100,19,17);
    highlight(glow[14],155,118,17,7);
    if (glow[13]) {
        SolidBrush pressed(Color(BYTE(125*glow[13]),38,203,255));
        PointF touch[]={{93,9},{217,9},{207,65},{103,65}};
        g.FillPolygon(&pressed,touch,4);
    }
    constexpr POINT arrows[]={{58,43},{75,59},{58,77},{41,59}};
    for (int i=0;i<4;++i) highlight(glow[20+i],arrows[i].x,arrows[i].y,17,17);
}

void Render(HDC dc, TestState& state) {
    const auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
    Fill(dc, {0, 0, Width, Height}, Background);
    Text(dc, state.devices ? L"Calibrazione" : L"Test input", {20, 16, Width - 20, 48}, state.title, Ink, DT_SINGLELINE | DT_VCENTER);
    auto subtitle = state.controller.name + (state.controller.bluetooth ? L"  ·  Bluetooth" : L"  ·  USB");
    if (!state.demo) subtitle += state.controller.board.empty() ? L"  ·  Rev. non rilevata" : L"  ·  " + state.controller.board;
    if (state.devices && state.controller.identity.size()>=5)
        subtitle+=L" · "+state.controller.identity.substr(state.controller.identity.size()-5);
    if (state.controller.name.empty()) subtitle = L"Nessun controller selezionato";
    if (state.demo) subtitle += L"  ·  Dati simulati";
    Text(dc, subtitle, {20, 48, 355, 72}, state.body, Quiet, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    const auto& data = state.visible;
    const auto& input = data.current;
    if (!state.devices && state.led) {
        Dot(dc, 835, 43, 8, *state.led);
        Text(dc, L"LED RGB", {853,25,938,61}, state.strong, Ink, DT_SINGLELINE | DT_VCENTER);
    }
    if (state.devices) {
        const auto hint = state.controller.name.empty() ? L"Collega un controller e premi Cambia controller." :
            state.demo ? L"Anteprima · calibrazione disabilitata" :
            state.controller.bluetooth ? L"Per calibrare, collega il cavo USB e cambia controller." :
            state.instruction.empty() ? L"Modifiche temporanee · scegli centro o corsa." : state.instruction.c_str();
        Text(dc,hint,{360,14,738,70},state.body,Accent,DT_WORDBREAK);
    } else {
        Text(dc,state.triggerText,{380,41,810,72},state.body,
            state.triggerError ? Charge : Mint,DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        Text(dc,state.vibrationText,{380,12,810,42},state.body,
            state.vibrationError ? Charge : Mint,DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }
    if (!state.controller.name.empty()) PaintLivePad(dc, state);
    else {
        Shape(dc,{20,82,628,476},16,Surface,Border);
        Text(dc,L"Collega un DualSense o DualSense Edge",{32,230,616,274},state.title,Ink,DT_CENTER|DT_SINGLELINE);
        Text(dc,L"Usa il cavo USB per calibrare gli stick.",{32,284,616,326},state.strong,Quiet,DT_CENTER|DT_SINGLELINE);
    }
    PaintStick(dc, state, {640, 82, 938, 273}, L"Stick sinistro", input.leftX, input.leftY, data.left);
    PaintStick(dc, state, {640, 285, 938, 476}, L"Stick destro", input.rightX, input.rightY, data.right);
    PaintTrigger(dc, state, {20, 488, 318, 545}, L"L2", input.leftTrigger, data.leftPeak, Mint);
    PaintTrigger(dc, state, {330, 488, 628, 545}, L"R2", input.rightTrigger, data.rightPeak, Accent);
    Shape(dc, {640, 488, 938, 545}, 14, Surface, Border);
    Text(dc, state.controller.name.empty() ? L"In attesa di un controller" : InputSummary(state), {653, 496, 925, 540}, state.body,
        state.hasSignal ? Ink : Quiet, DT_WORDBREAK | DT_END_ELLIPSIS);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}

HFONT MakeFont(int pixels, int weight) {
    return CreateFontW(-pixels, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

HWND AddButton(HWND window, HINSTANCE instance, WORD id, const wchar_t* text, int x, int width, bool visible = true) {
    DWORD style = WS_CHILD | WS_TABSTOP | BS_OWNERDRAW;
    if (visible) style |= WS_VISIBLE;
    return CreateWindowW(L"BUTTON", text, style, x, 564, width, 34, window,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), instance, nullptr);
}

LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto state = reinterpret_cast<TestState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!state) return DefWindowProcW(window, message, wparam, lparam);
    switch (message) {
        case WM_CREATE: {
            ApplyWindowTheme(window);
            auto instance = reinterpret_cast<CREATESTRUCTW*>(lparam)->hInstance;
            state->title = MakeFont(28, FW_BOLD);
            state->body = MakeFont(15, FW_NORMAL);
            state->strong = MakeFont(16, FW_SEMIBOLD);
            auto reset = AddButton(window, instance, ResetButton, L"Azzera misure", 20, 122);
            state->retry = AddButton(window, instance, RetryButton, L"Riprova", 152, 78, false);
            if (state->devices) {
                auto pick = AddButton(window,instance,PickButton,L"Cambia controller ▾",750,188);
                if (!pick || !AddButton(window,instance,CenterButton,L"Calibra centro",244,174) ||
                    !AddButton(window,instance,RangeButton,L"Calibra corsa",428,194)) return -1;
                MoveWindow(pick,750,25,188,36,FALSE);
                CalibrationControls(window,*state);
            } else {
                auto vibrate = AddButton(window,instance,VibrateButton,L"Test vibrazione",262,166);
                auto triggers = AddButton(window,instance,TriggerButton,L"Attiva trigger L2 e R2",438,190);
                if (!vibrate || !triggers) return -1;
                EnableWindow(triggers,FALSE);
                EnableWindow(vibrate,FALSE);
            }
            if (!state->title || !state->body || !state->strong || !reset || !state->retry ||
                !AddButton(window, instance, AdvancedButton, L"Avanzate", 690, 142) ||
                !AddButton(window, instance, IDCANCEL, L"Chiudi", 842, 96)) return -1;
            return 0;
        }
        case WM_DRAWITEM: {
            const auto item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
            if (item->CtlType != ODT_BUTTON) break;
            const auto brush = SelectObject(item->hDC, GetStockObject(DC_BRUSH));
            const auto pen = SelectObject(item->hDC, GetStockObject(DC_PEN));
            Fill(item->hDC, item->rcItem, Background);
            const bool disabled = item->itemState & ODS_DISABLED;
            const bool primary = item->CtlID == IDCANCEL ||
                (item->CtlID == VibrateButton && state->vibration.joinable()) ||
                (item->CtlID == TriggerButton && state->triggers.joinable());
            const bool pressed = item->itemState & ODS_SELECTED;
            const auto fill = primary ? (pressed ? RGB(132, 168, 230) : Accent) :
                (pressed ? RGB(43, 59, 85) : RGB(31, 42, 62));
            Shape(item->hDC, item->rcItem, 9, fill, primary ? fill : Border);
            wchar_t text[40]{};
            GetWindowTextW(item->hwndItem, text, static_cast<int>(std::size(text)));
            Text(item->hDC, text, item->rcItem, state->body, disabled ? Quiet : primary ? Background : Ink,
                DT_CENTER | DT_SINGLELINE | DT_VCENTER);
            if (item->itemState & ODS_FOCUS) {
                RECT focus = item->rcItem;
                InflateRect(&focus, -4, -4);
                DrawFocusRect(item->hDC, &focus);
            }
            SelectObject(item->hDC, pen);
            SelectObject(item->hDC, brush);
            return TRUE;
        }
        case TriggerUpdate: {
            using Status = TriggerStatus;
            const auto status = static_cast<Status>(wparam);
            state->triggerError = status == Status::Failed || status == Status::ReleaseFailed;
            if (status == Status::Active) {
                state->triggerText = L"L2 e R2 · Resistenza media";
            } else {
                if (state->triggers.joinable()) state->triggers.join();
                SetDlgItemTextW(window,TriggerButton,L"Attiva trigger L2 e R2");
                EnableWindow(GetDlgItem(window,TriggerButton),state->hasSignal && !state->demo);
                state->triggerText = status == Status::Released ? L"L2 e R2 · Resistenza disattivata" :
                    status == Status::Failed ? L"Attivazione dei trigger non riuscita" :
                    L"Rilascio non riuscito. Ricollega il controller.";
            }
            InvalidateRect(window,nullptr,FALSE);
            return 0;
        }
        case VibrationUpdate: {
            using Phase = VibrationPhase;
            auto phase = static_cast<Phase>(wparam);
            state->vibrationError = phase == Phase::Failed || phase == Phase::StopFailed;
            switch (phase) {
                case Phase::Left: state->vibrationText = L"1 / 3   Lato sinistro"; break;
                case Phase::Right: state->vibrationText = L"2 / 3   Lato destro"; break;
                case Phase::Both: state->vibrationText = L"3 / 3   Entrambi i lati"; break;
                case Phase::Complete: state->vibrationText = L"Sequenza completata"; break;
                case Phase::Cancelled: state->vibrationText = L"Test interrotto"; break;
                case Phase::Failed: state->vibrationText = L"Invio vibrazione non riuscito"; break;
                case Phase::StopFailed: state->vibrationText = L"Stop fallito. Scollega il pad."; break;
            }
            if (lparam) {
                if (state->vibration.joinable()) state->vibration.join();
                SetDlgItemTextW(window,VibrateButton,L"Test vibrazione");
            }
            InvalidateRect(window,nullptr,FALSE);
            return 0;
        }
        case WM_TIMER:
            if (wparam == UpdateTimer) UpdateReading(window, *state);
            return 0;
        case WM_COMMAND:
            if (HIWORD(wparam) != BN_CLICKED) break;
            switch (LOWORD(wparam)) {
                case IDCANCEL: SendMessageW(window,WM_CLOSE,0,0); return 0;
                case PickButton: PickController(window,*state); return 0;

                case TriggerButton: {
                    if (state->triggers.joinable()) {
                        SetEvent(state->cancelTriggers);
                        EnableWindow(GetDlgItem(window,TriggerButton),FALSE);
                        return 0;
                    }
                    if (state->demo || !state->hasSignal) return 0;
                    if (!state->cancelTriggers)
                        state->cancelTriggers = CreateEventW(nullptr,TRUE,FALSE,nullptr);
                    if (!state->cancelTriggers || !ResetEvent(state->cancelTriggers)) {
                        PostMessageW(window,TriggerUpdate,static_cast<WPARAM>(TriggerStatus::Failed),0);
                        return 0;
                    }
                    try {
                        state->triggers = std::thread([window,state] {
                            auto result = TriggerStatus::Failed;
                            try {
                                result = TestTriggers(state->controller,state->cancelTriggers,window,TriggerUpdate);
                            } catch (...) {}
                            PostMessageW(window,TriggerUpdate,static_cast<WPARAM>(result),0);
                        });
                        SetDlgItemTextW(window,TriggerButton,L"Disattiva trigger L2 e R2");
                    } catch (...) {
                        PostMessageW(window,TriggerUpdate,static_cast<WPARAM>(TriggerStatus::Failed),0);
                    }
                    return 0;
                }
                case VibrateButton: {
                    if (state->vibration.joinable()) {
                        SetEvent(state->cancelVibration);
                        return 0;
                    }
                    if (state->demo || !state->hasSignal) return 0;
                    if (!state->cancelVibration)
                        state->cancelVibration = CreateEventW(nullptr,TRUE,FALSE,nullptr);
                    if (!state->cancelVibration || !ResetEvent(state->cancelVibration)) {
                        PostMessageW(window,VibrationUpdate,static_cast<WPARAM>(VibrationPhase::Failed),1);
                        return 0;
                    }
                    try {
                        state->vibration = std::thread([window,state] {
                            auto result = VibrationPhase::Failed;
                            try {
                                result = TestVibration(state->controller,state->cancelVibration,window,VibrationUpdate);
                            } catch (...) {}
                            PostMessageW(window,VibrationUpdate,static_cast<WPARAM>(result),1);
                        });
                        SetDlgItemTextW(window,VibrateButton,L"Ferma vibrazione");
                    } catch (...) {
                        PostMessageW(window,VibrationUpdate,static_cast<WPARAM>(VibrationPhase::Failed),1);
                    }
                    return 0;
                }
                case ResetButton: {
                    if (state->demo) {
                        state->demoStart = GetTickCount64();
                        state->visible.Reset();
                    } else {
                        std::lock_guard lock(state->gate);
                        state->shared.Reset();
                        state->visible = state->shared;
                    }
                    InvalidateRect(window, nullptr, FALSE);
                    return 0;
                }
                case RetryButton:
                    if (!state->demo && IsWindowVisible(state->retry)) StartSampling(window, *state);
                    return 0;
                case CenterButton:
                case RangeButton:
                case AdvancedButton:
                    if (state->triggers.joinable() || state->vibration.joinable()) {
                        MessageBoxW(window,L"Interrompi prima il test dei grilletti o della vibrazione.",
                            L"Avanzate",MB_ICONINFORMATION);
                        return 0;
                    }
                    ShowAdvanced(window,state->controller,state->demo,[state](Capture action) {
                        std::lock_guard lock(state->gate);
                        auto& c=state->shared.calibration;
                        if(action==Capture::Start) { c={}; c.tracking=true; }
                        if(action==Capture::Stop) { c.tracking=false; state->shared.Reset(); }
                        c.signal=state->hasSignal;
                        c.centered=true;
                        const auto& v=state->shared.current;
                        c.lx=v.leftX; c.ly=v.leftY;
                        c.rx=v.rightX; c.ry=v.rightY;
                        for(int axis:{v.leftX,v.leftY,v.rightX,v.rightY})
                            if(std::abs(axis-128)>32) c.centered=false;
                        return c;
                    },LOWORD(wparam)==CenterButton?5:LOWORD(wparam)==RangeButton?6:0);
                    InvalidateRect(window,nullptr,FALSE);
                    return 0;
            }
            break;
        case WM_ERASEBKGND: return TRUE;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            auto dc = BeginPaint(window, &paint);
            if (!state->buffer) {
                state->buffer = CreateCompatibleDC(dc);
                if (state->buffer) {
                    state->bitmap = CreateCompatibleBitmap(dc, Width, Height);
                    if (state->bitmap) state->oldBitmap = SelectObject(state->buffer, state->bitmap);
                }
            }
            if (state->oldBitmap) {
                Render(state->buffer, *state);
                BitBlt(dc, 0, 0, Width, Height, state->buffer, 0, 0, SRCCOPY);
            } else {
                Render(dc, *state);
            }
            EndPaint(window, &paint);
            return 0;
        }
        case WM_PRINTCLIENT:
            Render(reinterpret_cast<HDC>(wparam), *state);
            return 0;
        case WM_CLOSE:
            DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            if (state->cancelTriggers) SetEvent(state->cancelTriggers);
            if (state->cancelVibration) SetEvent(state->cancelVibration);
            KillTimer(window, UpdateTimer);
            if (state->stop) SetEvent(state->stop);
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

} // namespace

void ShowInputTest(HWND owner, const Controller& controller, bool demo, LightReader light, ControllerList devices) {
    const auto instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(owner, GWLP_HINSTANCE));
    WNDCLASSW cls{};
    cls.lpfnWndProc = Procedure;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(100));
    cls.lpszClassName = WindowClass;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        MessageBoxW(owner, L"Impossibile aprire il test input.", L"Test input", MB_OK | MB_ICONERROR);
        return;
    }
    constexpr DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    constexpr DWORD extended = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
    RECT bounds{0, 0, Width, Height};
    AdjustWindowRectEx(&bounds, style, FALSE, extended);
    const auto width = bounds.right - bounds.left;
    const auto height = bounds.bottom - bounds.top;
    RECT ownerBounds{};
    GetWindowRect(owner, &ownerBounds);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor))
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &monitor.rcWork, 0);
    const auto& work = monitor.rcWork;
    const auto x = std::clamp(ownerBounds.left + (ownerBounds.right - ownerBounds.left - width) / 2,
        work.left, std::max(work.left, work.right - width));
    const auto y = std::clamp(ownerBounds.top + (ownerBounds.bottom - ownerBounds.top - height) / 2,
        work.top, std::max(work.top, work.bottom - height));
    TestState state(controller, demo);
    state.light = std::move(light);
    state.devices = std::move(devices);
    const auto title = state.devices ? std::wstring(L"DualSense Studio · Calibrazione") : L"Test input · " + controller.name;
    HWND window = CreateWindowExW(extended, WindowClass, title.c_str(), style, x, y, width, height,
        owner, nullptr, instance, &state);
    if (!window) {
        MessageBoxW(owner, L"Impossibile aprire il test input.", L"Test input", MB_OK | MB_ICONERROR);
        return;
    }
    EnableWindow(owner, FALSE);
    state.demoStart = GetTickCount64();
    if (!controller.name.empty()) StartSampling(window, state);
    ShowWindow(window, SW_SHOW);
    SetFocus(GetDlgItem(window, ResetButton));

    MSG message{};
    while (IsWindow(window)) {
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result <= 0) {
            DestroyWindow(window);
            if (result == 0) PostQuitMessage(static_cast<int>(message.wParam));
            break;
        }
        if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE &&
            (message.hwnd == window || IsChild(window, message.hwnd))) {
            SendMessageW(window,WM_CLOSE,0,0);
            continue;
        }
        if (IsDialogMessageW(window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    state.Stop();
    if (IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }
}
