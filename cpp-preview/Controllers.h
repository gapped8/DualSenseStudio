#pragma once

#include <string>
#include <string_view>
#include <vector>

enum class BatteryState { Unavailable, OnBattery, Charging, Full, Suspended, Error };

struct Controller {
    std::wstring path;
    std::wstring name;
    bool bluetooth = false;
    std::wstring battery;
    int percent = -1;
    bool paused = false;
    std::wstring shellCode;
    std::wstring instance;
    BatteryState batteryState = BatteryState::Unavailable;
    int pendingPercent = -1;
    bool usbAuthorizationNeeded = false;
    std::wstring identity;
    bool offline = false;
    std::wstring appearanceOverride;
    std::wstring board, factoryToken, factoryColor, editionHint;
    bool UnidentifiedUsb() const {
        return !bluetooth && (paused || !path.empty()) && identity.empty() && factoryToken.empty();
    }
    bool operator==(const Controller&) const = default;
};

struct ScanResult {
    std::vector<Controller> controllers;
    std::wstring error;
};

ScanResult ScanControllers();
void RefreshUsbBattery(Controller& device);
void StabilizeBatteryReading(Controller& reading, const Controller& previous);
std::wstring FormatControllerIdentity(const unsigned char* bytes);
std::wstring FactoryShellCode(std::string_view serial);
std::wstring EditionHint(std::string_view serial, std::wstring_view model);
std::wstring KnownShellCode(std::wstring_view identity);

// eXtremeRate: the second character of the 17-character factory serial identifies the board.
inline std::wstring BoardRevision(std::string_view serial, std::wstring_view model) {
    if (serial.size()!=17 || serial.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") != serial.npos)
        return {};
    const char revision=serial[1];
    const bool edge=model==L"DualSense Edge";
    if ((!edge && model!=L"DualSense") || revision<'1' || revision>(edge?'2':'6')) return {};
    return std::wstring(edge ? L"HMB-0" : L"BDM-0") + wchar_t(revision) + L"0";
}
