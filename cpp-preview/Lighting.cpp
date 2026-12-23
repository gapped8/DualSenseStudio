#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <hidsdi.h>
#include <hidpi.h>

#include <algorithm>
#include <mutex>
#include <cstdint>
#include <cwctype>
#include <string_view>
#include <vector>
#include "Lighting.h"
#include "WindowTheme.h"
#if __has_include("Personale.h")
#include <string_view>
#include <utility>
#include "Personale.h"
#define CON_PERSONALE
#endif

namespace {

constexpr wchar_t ProfileKey[] = L"Software\\DualSense Studio\\Lightbar";
constexpr int DialogId = 110, CountId = 1101, BrightnessId = 1102, IntervalId = 1103, ColorId = 1110;


struct DialogState {
    LightProfile profile;
    std::array<COLORREF, 16> custom{};
};

struct HidHandle {
    HANDLE value;
    ~HidHandle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

std::optional<std::wstring> RegistryText(const std::wstring& name) {
    wchar_t value[256]{};
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, ProfileKey, name.c_str(), RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS)
        return std::nullopt;
    return value;
}

bool DecimalInteger(std::wstring_view text, int& result) {
    if (text.empty() || text.size() > 5) return false;
    result = 0;
    for (auto digit : text) {
        if (digit < L'0' || digit > L'9') return false;
        result = result * 10 + (digit - L'0');
    }
    return true;
}

std::optional<LightProfile> DecodeProfile(const std::wstring& value) {
    const auto first = value.find(L'|');
    if (first == std::wstring::npos) return std::nullopt;
    const auto second = value.find(L'|', first + 1);
    LightProfile result;
    if (!DecimalInteger(std::wstring_view(value).substr(0, first), result.interval) ||
        result.interval < 500 || result.interval > 10000) return std::nullopt;
    if (second != std::wstring::npos &&
        (!DecimalInteger(std::wstring_view(value).substr(second + 1), result.brightness) || result.brightness > 100))
        return std::nullopt;
    auto colors = std::wstring_view(value).substr(first + 1,
        second == std::wstring::npos ? second : second - first - 1);
    result.count = 0;
    for (;;) {
        auto comma = colors.find(L',');
        auto token = colors.substr(0, comma);
        if (token.size() != 8 || result.count == 4) return std::nullopt;
        DWORD argb = 0;
        for (auto ch : token) {
            ch = static_cast<wchar_t>(std::towupper(ch));
            if ((ch < L'0' || ch > L'9') && (ch < L'A' || ch > L'F')) return std::nullopt;
            argb = (argb << 4) | (ch <= L'9' ? ch - L'0' : ch - L'A' + 10);
        }
        result.colors[result.count++] = RGB((argb >> 16) & 255, (argb >> 8) & 255, argb & 255);
        if (comma == std::wstring_view::npos) return result;
        colors.remove_prefix(comma + 1);
    }
}

std::optional<LightProfile> ReadProfileValue(const std::wstring& key) {
    if (auto value = RegistryText(key)) return DecodeProfile(*value);
    DWORD legacy = 0, size = sizeof(legacy);
    if (RegGetValueW(HKEY_CURRENT_USER, ProfileKey, key.c_str(), RRF_RT_REG_DWORD, nullptr, &legacy, &size) != ERROR_SUCCESS)
        return std::nullopt;
    LightProfile profile;
    profile.colors[0] = RGB((legacy >> 16) & 255, (legacy >> 8) & 255, legacy & 255);
    return profile;
}

void UpdateSwatches(HWND window, int count) {
    for (int i = 0; i < 4; ++i) {
        auto swatch = GetDlgItem(window, ColorId + i);
        EnableWindow(swatch, i < count);
        InvalidateRect(swatch, nullptr, TRUE);
    }
    EnableWindow(GetDlgItem(window, IntervalId), count > 1);
    EnableWindow(GetDlgItem(window, 1106), count > 1);
}

int ReadInterval(HWND window) {
    wchar_t text[16]{};
    const int size = GetDlgItemTextW(window, IntervalId, text, static_cast<int>(std::size(text)));
    std::wstring_view seconds(text, size);
    const auto point = seconds.find_first_of(L",.");
    int integer = 0, fraction = 0;
    if (!DecimalInteger(seconds.substr(0, point), integer)) return -1;
    if (point != std::wstring_view::npos) {
        auto digits = seconds.substr(point + 1);
        if (digits.size() > 3 || !DecimalInteger(digits, fraction)) return -1;
        for (size_t i = digits.size(); i < 3; ++i) fraction *= 10;
    }
    return integer * 1000 + fraction;
}

INT_PTR CALLBACK SettingsProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        ApplyWindowTheme(window);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        auto state = reinterpret_cast<DialogState*>(lparam);
        auto count = GetDlgItem(window, CountId);
        for (const auto value : {L"1", L"2", L"3", L"4"})
            SendMessageW(count, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value));
        SendMessageW(count, CB_SETCURSEL, state->profile.count - 1, 0);
        SetDlgItemInt(window, BrightnessId, state->profile.brightness, FALSE);
        SendDlgItemMessageW(window, BrightnessId, EM_SETLIMITTEXT, 3, 0);
        SendDlgItemMessageW(window, IntervalId, EM_SETLIMITTEXT, 6, 0);
        auto fraction = std::to_wstring(1000 + state->profile.interval % 1000).substr(1);
        while (fraction.size() > 1 && fraction.back() == L'0') fraction.pop_back();
        const auto interval = std::to_wstring(state->profile.interval / 1000) + L"," + fraction;
        SetDlgItemTextW(window, IntervalId, interval.c_str());
        UpdateSwatches(window, state->profile.count);
        return TRUE;
    }
    auto state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!state) return FALSE;
    if (message == WM_DRAWITEM) {
        auto item = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
        if (item->CtlID < ColorId || item->CtlID >= ColorId + 4) return FALSE;
        auto color = item->itemState & ODS_DISABLED ? GetSysColor(COLOR_BTNFACE) : state->profile.colors[item->CtlID - ColorId];
        SetDCBrushColor(item->hDC, color);
        FillRect(item->hDC, &item->rcItem, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        auto border = GetSysColorBrush(COLOR_BTNSHADOW);
        RECT rect = item->rcItem;
        FrameRect(item->hDC, &rect, border);
        if (item->itemState & ODS_FOCUS) {
            InflateRect(&rect, -3, -3);
            DrawFocusRect(item->hDC, &rect);
        }
        return TRUE;
    }
    if (message != WM_COMMAND) return FALSE;
    const int id = LOWORD(wparam);
    if (id == IDCANCEL) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (id == CountId && HIWORD(wparam) == CBN_SELCHANGE) {
        state->profile.count = static_cast<int>(SendDlgItemMessageW(window, CountId, CB_GETCURSEL, 0, 0)) + 1;
        UpdateSwatches(window, state->profile.count);
        return TRUE;
    }
    if (id >= ColorId && id < ColorId + state->profile.count) {
        auto& color = state->profile.colors[id - ColorId];
        CHOOSECOLORW picker{sizeof(CHOOSECOLORW), window};
        picker.rgbResult = color;
        picker.lpCustColors = state->custom.data();
        picker.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (ChooseColorW(&picker)) {
            color = picker.rgbResult;
            InvalidateRect(GetDlgItem(window, id), nullptr, TRUE);
        }
        return TRUE;
    }
    if (id == IDOK) {
        wchar_t text[8]{};
        GetDlgItemTextW(window, BrightnessId, text, static_cast<int>(std::size(text)));
        int brightness = 0;
        int interval = state->profile.count > 1 ? ReadInterval(window) : state->profile.interval;
        if (!DecimalInteger(text, brightness) || brightness > 100 || interval < 500 || interval > 10000) {
            MessageBoxW(window, L"Inserisci una luminosità da 0 a 100 e un intervallo da 0,5 a 10 secondi.",
                L"LED RGB", MB_OK | MB_ICONWARNING);
            return TRUE;
        }
        state->profile.interval = interval;
        state->profile.brightness = brightness;
        EndDialog(window, IDOK);
        return TRUE;
    }
    return FALSE;
}

enum class LightCommand { TriggerOn, TriggerOff, Vibration, EnableEnhancedReports, Initialize, Color, Reset };

void PrepareReport(std::vector<unsigned char>& report, bool bluetooth, COLORREF color,
    LightCommand command, unsigned sequence, BYTE left = 0, BYTE right = 0) {
    std::fill(report.begin(),report.end(),0);
    const int payload = bluetooth ? 3 : 1;
    report[0] = bluetooth ? 0x31 : 0x02;
    if (command == LightCommand::TriggerOn || command == LightCommand::TriggerOff) {
        report[payload] = 0x0c; // Only the two adaptive trigger blocks.
        for (int offset : {payload+10, payload+21}) {
            report[offset] = command == LightCommand::TriggerOn ? 0x21 : 0x05;
            if (command == LightCommand::TriggerOff) continue;
            // Leave the first two zones free, then apply level 4 of 8.
            unsigned zones = 0, levels = 0;
            for (int zone=2; zone<10; ++zone) {
                zones |= 1u << zone;
                levels |= 3u << (3*zone);
            }
            report[offset+1] = static_cast<BYTE>(zones);
            report[offset+2] = static_cast<BYTE>(zones >> 8);
            for (int i=0; i<4; ++i) report[offset+3+i] = static_cast<BYTE>(levels >> (8*i));
        }
    } else if (command == LightCommand::Vibration) {
        // Compatible rumble and haptics selection. Leave LED and trigger flags clear.
        report[payload] = 0x03;
        report[payload + 2] = right;
        report[payload + 3] = left;
    } else if (command == LightCommand::Reset || (bluetooth && command == LightCommand::Initialize)) {
        // After the Bluetooth startup animation, release firmware control of the light bar.
        report[payload + 1] = 0x08;
    } else if (command == LightCommand::Initialize) {
        report[payload + 38] = 0x02;
        report[payload + 41] = 0x02;
    } else if (command == LightCommand::Color) {
        report[payload + 1] = 0x04;
        report[payload + 44] = GetRValue(color);
        report[payload + 45] = GetGValue(color);
        report[payload + 46] = GetBValue(color);
    }
    if (bluetooth) {
        report[1] = static_cast<unsigned char>((sequence & 15) << 4);
        report[2] = 0x10;
        std::uint32_t crc = UINT32_MAX;
        auto update = [&crc](unsigned char value) {
            crc ^= value;
            for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
        };
        update(0xa2);
        for (int i = 0; i < 74; ++i) update(report[i]);
        crc = ~crc;
        for (int i = 0; i < 4; ++i) report[74 + i] = static_cast<unsigned char>(crc >> (i * 8));
    }
}

DWORD TransferReport(HANDLE file, std::vector<unsigned char>& bytes, bool write) {
    HidHandle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!event.value) return 0;
    OVERLAPPED operation{};
    operation.hEvent = event.value;
    const auto size = static_cast<DWORD>(bytes.size());
    const BOOL completed = write ? WriteFile(file, bytes.data(), size, nullptr, &operation) :
        ReadFile(file, bytes.data(), size, nullptr, &operation);
    if (!completed) {
        if (GetLastError() != ERROR_IO_PENDING) return 0;
        if (WaitForSingleObject(event.value, 350) != WAIT_OBJECT_0) CancelIoEx(file, &operation);
    }
    DWORD count = 0;
    return GetOverlappedResult(file, &operation, &count, TRUE) ? count : 0;
}

// Keep Bluetooth sequence numbers in wire order across the LED and test threads.
bool WriteOutput(HANDLE file, std::vector<unsigned char>& report, bool bluetooth,
                 LightCommand command, COLORREF color = 0, BYTE left = 0, BYTE right = 0) {
    static std::mutex gate;
    static unsigned sequence = 0;
    std::lock_guard lock(gate);
    PrepareReport(report, bluetooth, color, command, ++sequence, left, right);
    return TransferReport(file, report, true) == report.size();
}

bool BluetoothAnimationFinished(const std::vector<unsigned char>& report, DWORD count) {
    // The enhanced Bluetooth input report carries a little-endian sensor timer.
    constexpr size_t offset = 29;
    constexpr std::uint32_t animationEnd = 10200000;
    if (count < offset + 4 || report[0] != 0x31) return false;
    std::uint32_t timestamp = 0;
    for (int byte = 0; byte < 4; ++byte)
        timestamp |= static_cast<std::uint32_t>(report[offset + byte]) << (8 * byte);
    return timestamp >= animationEnd;
}

} // namespace

COLORREF LightProfile::Output(int index) const {
    const auto color = colors[index];
    return RGB((GetRValue(color) * brightness + 50) / 100,
        (GetGValue(color) * brightness + 50) / 100, (GetBValue(color) * brightness + 50) / 100);
}

std::optional<LightProfile> EditLightProfile(HWND owner, LightProfile profile) {
    DialogState state{profile};
    auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(DialogId), owner, SettingsProcedure,
        reinterpret_cast<LPARAM>(&state));
    if (result == IDOK) return state.profile;
    if (result == -1) {
        auto message = L"Impossibile aprire le impostazioni LED (" + std::to_wstring(GetLastError()) + L").";
        MessageBoxW(owner, message.c_str(), L"LED RGB", MB_OK | MB_ICONERROR);
    }
    return std::nullopt;
}

std::optional<LightProfile> ReadLightProfile(const Controller& controller) {
    const auto local = L"instance:" + controller.instance;
    if (auto profile = ReadProfileValue(local)) return profile;
    auto identity = controller.identity.empty() ? RegistryText(L"link:" + controller.instance) :
        std::optional<std::wstring>(controller.identity);
    if (identity && !identity->empty()) {
        if (auto profile = ReadProfileValue(*identity)) return profile;
#ifdef CON_PERSONALE
        if (*identity == PersonalDefaultLight) return LightProfile{};
#endif
    }
    return std::nullopt;
}

bool SaveLightProfile(const Controller& controller, const LightProfile& profile) {
    if (controller.instance.empty()) return false;
    std::wstring value = std::to_wstring(profile.interval) + L"|";
    for (int i = 0; i < profile.count; ++i) {
        if (i > 0) value += L",";
        auto color = profile.colors[i];
        wchar_t hex[9]{};
        swprintf(hex, std::size(hex), L"FF%02X%02X%02X", static_cast<unsigned>(GetRValue(color)),
            static_cast<unsigned>(GetGValue(color)), static_cast<unsigned>(GetBValue(color)));
        value += hex;
    }
    value += L"|" + std::to_wstring(profile.brightness);
    const auto local = L"instance:" + controller.instance;
    auto identity = controller.identity.empty() ? RegistryText(L"link:" + controller.instance) :
        std::optional<std::wstring>(controller.identity);
    const bool linked = identity && !identity->empty();
    const auto& key = linked ? *identity : local;
    if (RegSetKeyValueW(HKEY_CURRENT_USER, ProfileKey, key.c_str(), REG_SZ,
        value.c_str(), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) != ERROR_SUCCESS) return false;
    if (linked) RegDeleteKeyValueW(HKEY_CURRENT_USER, ProfileKey, local.c_str());
    return true;
}

static HIDP_CAPS OutputCaps(HANDLE file, bool bluetooth) {
    PHIDP_PREPARSED_DATA data = nullptr;
    if (!HidD_GetPreparsedData(file, &data)) return {};
    HIDP_CAPS caps{};
    auto status = HidP_GetCaps(data, &caps);
    HidD_FreePreparsedData(data);
    if (status != HIDP_STATUS_SUCCESS || caps.UsagePage != 1 || caps.Usage != 5 ||
        caps.OutputReportByteLength < (bluetooth ? 78 : 48)) return {};

    return caps;
}

namespace {
struct OutputDevice {
    HidHandle file;
    HIDP_CAPS caps{};
    std::vector<unsigned char> report;

    explicit OutputDevice(const Controller& controller)
        : file{CreateFileW(controller.path.c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr)} {
        if (file.value != INVALID_HANDLE_VALUE) {
            caps = OutputCaps(file.value,controller.bluetooth);
            report.resize(caps.OutputReportByteLength);
        }
    }
};
}

bool SetUsbStandby(const Controller& controller, bool standby) {
    if (controller.bluetooth || controller.paused || controller.offline || controller.path.empty()) return false;
    auto [file,caps,report] = OutputDevice(controller);
    if (report.size() < 48) return false;
    // USB output 0x02, common payload bytes 1 and 9. Power saving shares
    // a byte with mute controls. Never silently enable the microphone.
    report[0] = 0x02;
    report[2] = standby ? 0x17 : 0x0b;
    report[9] = standby ? 0 : 1;
    report[10] = standby ? 0xff : 0x10;
    return TransferReport(file.value, report, true) == report.size();
}

TriggerStatus TestTriggers(const Controller& controller, HANDLE cancel, HWND window, UINT message) {
    using Status = TriggerStatus;
    if (!cancel || controller.path.empty() || controller.paused || controller.offline) return Status::Failed;
    auto [file,caps,report] = OutputDevice(controller);
    if (report.empty()) return Status::Failed;
    if (WaitForSingleObject(cancel,0) != WAIT_TIMEOUT) return Status::Released;
    bool started = WriteOutput(file.value,report,controller.bluetooth,LightCommand::TriggerOn);
    if (started && PostMessageW(window,message,static_cast<WPARAM>(Status::Active),0))
        WaitForSingleObject(cancel,INFINITE);
    for (int i=0; i<3; ++i)
        if (WriteOutput(file.value,report,controller.bluetooth,LightCommand::TriggerOff))
            return started ? Status::Released : Status::Failed;
    return Status::ReleaseFailed;
}

VibrationPhase TestVibration(const Controller& controller, HANDLE cancel, HWND window, UINT message) {
    using Phase = VibrationPhase;
    if (!cancel || controller.path.empty() || controller.paused || controller.offline) return Phase::Failed;
    auto [file,caps,report] = OutputDevice(controller);
    if (report.empty()) return Phase::Failed;
    auto send = [&](BYTE left, BYTE right) {
        return WriteOutput(file.value,report,controller.bluetooth,LightCommand::Vibration,0,left,right);
    };
    const auto& steps = VibrationSteps;
    Phase result = Phase::Complete;
    for (size_t i=0; i<steps.size(); ++i) {
        const auto& step = steps[i];
        if (WaitForSingleObject(cancel,0) != WAIT_TIMEOUT) { result = Phase::Cancelled; break; }
        if (!send(step.left,step.right)) { result = Phase::Failed; break; }
        PostMessageW(window,message,static_cast<WPARAM>(step.phase),0);
        if (WaitForSingleObject(cancel,step.duration) != WAIT_TIMEOUT) { result = Phase::Cancelled; break; }
        if (i+1 < steps.size()) {
            if (!send(0,0)) { result = Phase::Failed; break; }
            if (WaitForSingleObject(cancel,250) != WAIT_TIMEOUT) { result = Phase::Cancelled; break; }
        }
    }
    // Always stop on completion, cancellation or a partial write.
    for (int attempt=0; attempt<3; ++attempt) if (send(0,0)) return result;
    return Phase::StopFailed;
}

LightSendResult SendLightbar(const Controller& controller, COLORREF color, bool initialize, bool release) {
    if (controller.path.empty() || controller.paused || (release && controller.bluetooth))
        return LightSendResult::Failed;
    auto [file,caps,report] = OutputDevice(controller);
    if (report.empty()) return LightSendResult::Failed;
    auto send = [&](LightCommand command) {
        return WriteOutput(file.value,report,controller.bluetooth,command,color);
    };
    if (initialize && controller.bluetooth) {
        if (caps.InputReportByteLength < 33) return LightSendResult::Failed;
        std::vector<unsigned char> input(caps.InputReportByteLength);
        const auto count = TransferReport(file.value, input, false);
        if (count && input[0] == 0x01) {
            // A report with no enabled effects switches a DualSense out of basic HID mode.
            return send(LightCommand::EnableEnhancedReports) ? LightSendResult::StartingBluetooth :
                LightSendResult::Failed;
        }
        if (count < 33 || input[0] != 0x31) return LightSendResult::Failed;
        if (!BluetoothAnimationFinished(input, count)) return LightSendResult::StartingBluetooth;
    }
    if (initialize && !send(LightCommand::Initialize)) return LightSendResult::Failed;
    return send(release ? LightCommand::Reset : LightCommand::Color) ? LightSendResult::Sent : LightSendResult::Failed;
}

