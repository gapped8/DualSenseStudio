#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <cfg.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <cwctype>
#include <string_view>
#include <utility>
#include "Controllers.h"
#include "Connection.h"
#if __has_include("Personale.h")
#include <string_view>
#include <utility>
#include "Personale.h"
#define CON_PERSONALE
#endif

namespace {

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE handle) : value(handle) {}
    Handle(const Handle&) = delete;
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
};

constexpr wchar_t ShellCache[] = L"Software\\DualSense Studio\\Cpp\\ControllerColors";
constexpr wchar_t IdentityCache[] = L"Software\\DualSense Studio\\Lightbar";

std::wstring CachedIdentity(const std::wstring& id) {
    wchar_t identity[18]{};
    DWORD size = sizeof(identity);
    const auto key = L"link:" + id;
    if (RegGetValueW(HKEY_CURRENT_USER, IdentityCache, key.c_str(), RRF_RT_REG_SZ, nullptr, identity, &size)
        != ERROR_SUCCESS || std::wcslen(identity) != 17) return {};
    unsigned char bytes[6]{};
    auto digits = std::wstring_view(L"0123456789ABCDEF");
    for (int i = 0; i < 6; ++i) {
        auto hi = digits.find(static_cast<wchar_t>(std::towupper(identity[i * 3])));
        auto lo = digits.find(static_cast<wchar_t>(std::towupper(identity[i * 3 + 1])));
        if (hi == digits.npos || lo == digits.npos || (i != 5 && identity[i * 3 + 2] != L'-')) return {};
        bytes[i] = static_cast<unsigned char>(hi * 16 + lo);
    }
    return FormatControllerIdentity(bytes);
}

std::wstring ReadHidIdentity(HANDLE file, USHORT length) {
    if (length < 20) return {};
    std::vector<unsigned char> report(length);
    report[0] = 0x09;
    return HidD_GetFeature(file, report.data(), length) && report[0] == 0x09
        ? FormatControllerIdentity(report.data() + 1) : std::wstring{};
}

void ResolveShell(Controller& controller) {
    if (controller.shellCode.empty()) controller.shellCode = KnownShellCode(controller.identity);
}

bool IsSerialCharacter(unsigned char ch) {
    return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

std::wstring CachedShellCode(const std::wstring& id) {
    wchar_t code[3]{};
    DWORD size = sizeof(code);
    if (RegGetValueW(HKEY_CURRENT_USER, ShellCache, id.c_str(), RRF_RT_REG_SZ, nullptr, code, &size) != ERROR_SUCCESS ||
        !code[0] || !code[1] || code[2] || code[0] > 127 || code[1] > 127 ||
        !IsSerialCharacter(static_cast<unsigned char>(code[0])) || !IsSerialCharacter(static_cast<unsigned char>(code[1]))) {
        return {};
    }
    return {static_cast<wchar_t>(std::towupper(code[0])), static_cast<wchar_t>(std::towupper(code[1]))};
}

std::wstring ReadFactoryInfo(Controller& controller, std::size_t featureLength) {
    const auto& path = controller.path;
    const bool bluetooth = controller.bluetooth;
    if (featureLength < 64) return {};
    Handle file(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, 0, nullptr));
    if (file.value == INVALID_HANDLE_VALUE) return {};

    std::vector<unsigned char> report(featureLength);
    auto length = static_cast<ULONG>(report.size());
    // USB hardware revisions are not ordered by serial-report support.
    // Keep the legacy firmware guard for the Bluetooth transport.
    if (bluetooth) {
        report[0] = 0x20;
        if (!HidD_GetFeature(file.value, report.data(), length)) return {};
        unsigned hardware = report[24] | (static_cast<unsigned>(report[25]) << 8);
        unsigned firmware = report[28] | (static_cast<unsigned>(report[29]) << 8) |
            (static_cast<unsigned>(report[30]) << 16) | (static_cast<unsigned>(report[31]) << 24);
        if (hardware < 777 || firmware < 65655) return {};
        std::fill(report.begin(), report.end(), 0);
    }

    report[0] = 0x80;
    report[1] = 1;
    report[2] = 0x13;
    if (bluetooth) {
        std::uint32_t crc = UINT32_MAX;
        auto update = [&](unsigned char value) {
            crc ^= value;
            for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
        };
        update(0x53);
        for (int i = 0; i < 60; ++i) update(report[i]);
        crc = ~crc;
        for (int i = 0; i < 4; ++i) report[60 + i] = static_cast<unsigned char>(crc >> (8 * i));
    }
    if (!HidD_SetFeature(file.value, report.data(), length)) return {};

    for (int attempt = 0; attempt < 20; ++attempt) {
        Sleep(50);
        std::fill(report.begin(), report.end(), 0);
        report[0] = 0x81;
        if (!HidD_GetFeature(file.value, report.data(), length)) break;
        if (report[0] != 0x81 || report[1] != 1 || report[2] != 0x13) continue;
        if (report[3] == 255) break;
        if (report[3] != 2 && report[3] != 3) continue;
        auto end = std::find(report.begin() + 4, report.begin() + 36, 0);
        while (end != report.begin() + 4 && *(end - 1) == ' ') --end;

        const std::string_view serial(reinterpret_cast<const char*>(report.data()+4),end-(report.begin()+4));
        auto code = FactoryShellCode(serial);
        if (code.empty()) return {};
        controller.factoryToken = FactoryToken(serial);
        controller.board = BoardRevision(serial,controller.name);
        controller.editionHint = EditionHint(serial,controller.name);
        return code;
    }
    return {};
}

DWORD ReadReport(HANDLE file, std::vector<unsigned char>& bytes) {
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.value) return 0;
    OVERLAPPED operation{};
    operation.hEvent = event.value;
    DWORD count = 0;
    if (ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &count, &operation)) return count;
    if (GetLastError() != ERROR_IO_PENDING) return 0;
    if (WaitForSingleObject(event.value, 350) != WAIT_OBJECT_0) CancelIoEx(file, &operation);
    // Wait for cancellation before the report buffer and OVERLAPPED go out of scope.
    return GetOverlappedResult(file, &operation, &count, TRUE) ? count : 0;
}

void DecodeBattery(Controller& controller, const std::vector<unsigned char>& bytes, DWORD count) {
    size_t offset = controller.bluetooth ? 54 : 53;
    if (count <= offset || bytes[0] != (controller.bluetooth ? 0x31 : 0x01)) return;
    unsigned value = bytes[offset];
    unsigned level = value & 0x0f;
    int percent = level <= 10 ? static_cast<int>(std::min(level * 10 + 5, 100u)) : -1;
    std::wstring estimate = percent < 0 ? L"" : L" · circa " + std::to_wstring(percent) + L"%";
    switch (value >> 4) {
        case 0:
            if (percent < 0) return;
            controller.battery = L"Batteria" + estimate;
            controller.batteryState = BatteryState::OnBattery;
            break;
        case 1:
            controller.battery = L"In carica" + estimate;
            controller.batteryState = BatteryState::Charging;
            break;
        case 2:
            controller.battery = L"Carica completa · 100%";
            controller.batteryState = BatteryState::Full;
            percent = 100;
            break;
        case 10:
        case 11:
            controller.battery = L"Ricarica sospesa";
            controller.batteryState = BatteryState::Suspended;
            percent = -1;
            break;
        case 15:
            controller.battery = L"Errore di ricarica";
            controller.batteryState = BatteryState::Error;
            percent = -1;
            break;
        default:
            return;
    }
    controller.percent = percent;
}

void ReadBattery(Controller& controller, const std::wstring& id) {
    controller.battery = L"Batteria non disponibile";
    Handle file(CreateFileW(controller.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr));
    if (file.value == INVALID_HANDLE_VALUE) return;

    PHIDP_PREPARSED_DATA data = nullptr;
    if (!HidD_GetPreparsedData(file.value, &data)) return;
    HIDP_CAPS caps{};
    NTSTATUS status = HidP_GetCaps(data, &caps);
    HidD_FreePreparsedData(data);
    if (status != HIDP_STATUS_SUCCESS) return;

    controller.bluetooth = controller.bluetooth || caps.InputReportByteLength == 78;
    bool verifiedIdentity = controller.bluetooth && !controller.identity.empty();
    if (!verifiedIdentity) {
        auto identity = ReadHidIdentity(file.value, caps.FeatureReportByteLength);
        if (identity.empty()) {
            Handle writable(CreateFileW(controller.path.c_str(), GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
            if (writable.value != INVALID_HANDLE_VALUE)
                identity = ReadHidIdentity(writable.value, caps.FeatureReportByteLength);
        }
        verifiedIdentity = !identity.empty();
        if (verifiedIdentity && controller.identity != identity) {
            // Two controllers can occupy the same USB port. Prefer the identity read from the device.
            const bool changedLink=CachedIdentity(id)!=identity;
            controller.identity = std::move(identity);
            controller.shellCode = CachedShellCode(controller.identity);
            const auto key = L"link:" + id;
            if (changedLink) RegSetKeyValueW(HKEY_CURRENT_USER, IdentityCache, key.c_str(), REG_SZ, controller.identity.c_str(),
                static_cast<DWORD>((controller.identity.size() + 1) * sizeof(wchar_t)));
        }
    }
    ResolveShell(controller);
    if (caps.InputReportByteLength < 54) return;
    std::vector<unsigned char> report(caps.InputReportByteLength);
    DWORD count = ReadReport(file.value, report);
    if (controller.bluetooth && count && report[0] == 1 && caps.FeatureReportByteLength >= 41) {
        std::vector<unsigned char> calibration(caps.FeatureReportByteLength);
        calibration[0] = 5;
        if (HidD_GetFeature(file.value, calibration.data(), static_cast<ULONG>(calibration.size()))) {
            for (int attempt = 0; attempt < 3 && count && report[0] == 1; ++attempt) {
                count = ReadReport(file.value, report);
            }
        }
    }
    DecodeBattery(controller, report, count);
    // Cache only verified Bluetooth data. USB serials must follow hot swaps,
    // including devices that expose identical or blank addresses.
    static std::map<std::wstring,std::pair<std::wstring,std::wstring>> boards;
    if (controller.bluetooth && verifiedIdentity) {
        const auto known = boards.find(controller.identity);
        if (known != boards.end()) std::tie(controller.board,controller.factoryToken) = known->second;
    }
    if (controller.board.empty() || controller.shellCode.empty()) {
        const auto color = ReadFactoryInfo(controller,caps.FeatureReportByteLength);
        if (controller.bluetooth && verifiedIdentity && !controller.board.empty()) boards[controller.identity] = {controller.board,controller.factoryToken};
        if (!color.empty() && controller.shellCode != color) {
            controller.shellCode = color;
            // An old port association must not overwrite another pad's cached finish.
            if (!verifiedIdentity) return;
            const auto& key = controller.identity;
            RegSetKeyValueW(HKEY_CURRENT_USER, ShellCache, key.c_str(), REG_SZ, controller.shellCode.c_str(),
                static_cast<DWORD>((controller.shellCode.size() + 1) * sizeof(wchar_t)));
        }
    }
}

struct DeviceSet {
    HDEVINFO value;
    ~DeviceSet() {
        if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value);
    }
};

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return value;
}

const wchar_t* Model(std::wstring_view lowerName) {
    for (auto prefix : {L"vid_054c&pid_", L"vid&0001054c_pid&", L"vid&0002054c_pid&"}) {
        auto start = lowerName.find(prefix);
        if (start == std::wstring_view::npos) continue;
        const auto product = lowerName.substr(start + std::wcslen(prefix));
        if (product.starts_with(L"0ce6")) return L"DualSense";
        if (product.starts_with(L"0df2")) return L"DualSense Edge";
    }
    return nullptr;
}

bool BluetoothTarget(std::wstring_view id) {
    return id.starts_with(L"bthenum\\{00001124-0000-1000-8000-00805f9b34fb}_vid&") && Model(id);
}

std::wstring InstanceId(DEVINST node) {
    wchar_t id[MAX_DEVICE_ID_LEN]{};
    return CM_Get_Device_IDW(node, id, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS ? Lower(id) : L"";
}

std::wstring ControllerId(DEVINST node) {
    std::wstring id = InstanceId(node);
    DEVINST parent;
    while (CM_Get_Parent(&parent, node, 0) == CR_SUCCESS) {
        auto candidate = InstanceId(parent);
        if (IsUsbGamepadId(candidate) || BluetoothTarget(candidate)) return candidate;
        node = parent;
    }
    return id;
}

bool HasGamepadUsage(const std::wstring& path, const std::wstring& id) {
    // The interface may be shared with another application. Try a metadata-only handle.
    Handle file(CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, 0, nullptr));
    PHIDP_PREPARSED_DATA data = nullptr;
    if (file.value == INVALID_HANDLE_VALUE || !HidD_GetPreparsedData(file.value, &data))
        return IsUsbGamepadId(id) || BluetoothTarget(id);
    HIDP_CAPS caps{};
    const auto status = HidP_GetCaps(data, &caps);
    HidD_FreePreparsedData(data);
    if (status != HIDP_STATUS_SUCCESS) return IsUsbGamepadId(id) || BluetoothTarget(id);
    return caps.UsagePage == 1 && caps.Usage == 5;
}

// A USB port can be reused. Save the same key that the live card uses,
// independently of the address cached for lighting.
std::wstring PauseKey(const std::wstring& instance) {
    wchar_t value[26]{};
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, ShellCache, (L"pause:" + instance).c_str(),
        RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS) return {};
    return value;
}

void RememberUsbCard(const Controller& device) {
    const auto& key = device.identity.empty() ? device.factoryToken : device.identity;
    if (PauseKey(device.instance) == key) return;
    RegSetKeyValueW(HKEY_CURRENT_USER, ShellCache, (L"pause:" + device.instance).c_str(),
        REG_SZ, key.c_str(), static_cast<DWORD>((key.size()+1)*sizeof(wchar_t)));
}

void RestoreUsbCard(Controller& controller) {
    auto key = PauseKey(controller.instance);
    if (key.size() == 24 && key.find_first_not_of(L"0123456789ABCDEF") == key.npos)
        controller.factoryToken = key;
    else if (key.size() == 17 && key == CachedIdentity(controller.instance))
        controller.identity = key;
}

void AddKnownInterfaces(ScanResult& result, const std::vector<std::wstring>& activeIds) {
    constexpr ULONG present = CM_GETIDLIST_FILTER_PRESENT;
    for (int attempt = 0; attempt < 3; ++attempt) {
        ULONG length = 0;
        if (CM_Get_Device_ID_List_SizeW(&length, nullptr, present) != CR_SUCCESS || !length) return;
        std::vector<wchar_t> ids(length);
        const auto status = CM_Get_Device_ID_ListW(nullptr, ids.data(), length, present);
        if (status == CR_BUFFER_SMALL) continue;
        if (status != CR_SUCCESS) return;
        for (auto id = ids.data(); *id; id += std::wcslen(id) + 1) {
            auto lower = Lower(id);
            if (std::find(activeIds.begin(), activeIds.end(), lower) != activeIds.end()) continue;
            Controller controller;
            if (BluetoothTarget(lower)) {
                controller.identity = BluetoothControllerIdentity(lower);
                if (controller.identity.empty()) continue;
                controller.bluetooth = true;
                controller.offline = true;
            } else if (IsUsbGamepadId(lower)) {
                DEVINST node = 0;
                ULONG flags = 0, problem = 0;
                if (CM_Locate_DevNodeW(&node, id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
                    CM_Get_DevNode_Status(&flags, &problem, node, 0) != CR_SUCCESS || problem != CM_PROB_DISABLED)
                    continue;
                controller.battery = L"Livello non letto";
                controller.paused = true;
                controller.instance = lower;
                RestoreUsbCard(controller);
            } else continue;
            controller.name = Model(lower);
            controller.instance = std::move(lower);
            if (!controller.identity.empty()) controller.shellCode = CachedShellCode(controller.identity);
            ResolveShell(controller);
            result.controllers.push_back(std::move(controller));
        }
        return;
    }
}

} // namespace

void RefreshUsbBattery(Controller& device) {
    device.battery.clear();
    device.percent = -1;
    device.batteryState = BatteryState::Unavailable;
    if (device.bluetooth || device.path.empty()) return;
    Handle file(CreateFileW(device.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr));
    if (file.value == INVALID_HANDLE_VALUE) return;
    std::vector<unsigned char> bytes(64);
    DWORD count = ReadReport(file.value, bytes);
    DecodeBattery(device, bytes, count);
}

std::wstring FactoryShellCode(std::string_view serial) {
    if (serial.size()!=17 || !std::all_of(serial.begin(),serial.end(),IsSerialCharacter)) return {};
    return {static_cast<wchar_t>(std::towupper(serial[4])), static_cast<wchar_t>(std::towupper(serial[5]))};
}

// Observed label prefixes, not unique edition identifiers. Never use as factory colours.
// Character 2 already encodes the board revision.
std::wstring EditionHint(std::string_view serial, std::wstring_view model) {
    if (model!=L"DualSense" || FactoryShellCode(serial).empty()) return {};
    static constexpr std::pair<std::string_view,const wchar_t*> examples[] = {
        {"F54C01K0H",L"NC"}, {"F54701K0H",L"NF"}, {"F44301KSE",L"NG"},
        {"G3330131W",L"NH"}, {"G22801UG3",L"NI"}, {"G33301Y71",L"NJ"},
        {"E6671257F",L"N5"}
    };
    for (auto [prefix,id] : examples)
        if (serial.starts_with(prefix)) return id;
    return {};
}

std::wstring KnownShellCode(std::wstring_view identity) {
#ifdef CON_PERSONALE
    // Fallbacks for the controller variants identified by the owner.
    for (auto [address, code] : PersonalShells) if (identity == address) return code;
#endif
    return {};
}

std::wstring FormatControllerIdentity(const unsigned char* bytes) {
    if (std::all_of(bytes, bytes + 6, [](unsigned char value) { return value == 0; }) ||
        std::all_of(bytes, bytes + 6, [](unsigned char value) { return value == 255; })) return {};
    constexpr wchar_t digits[] = L"0123456789ABCDEF";
    std::wstring identity;
    for (int i = 0; i < 6; ++i) {
        if (i) identity.push_back(L'-');
        identity.push_back(digits[bytes[i] >> 4]);
        identity.push_back(digits[bytes[i] & 15]);
    }
    return identity;
}

ScanResult ScanControllers() {
    ScanResult result;
    GUID guid{};
    HidD_GetHidGuid(&guid);
    DeviceSet devices{SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE)};
    if (devices.value == INVALID_HANDLE_VALUE) {
        result.error = L"Windows non ha restituito l’elenco dei controller. Premi Aggiorna per riprovare.";
        return result;
    }
    std::vector<std::wstring> activeIds;
    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA interfaceData{sizeof(SP_DEVICE_INTERFACE_DATA)};
        if (!SetupDiEnumDeviceInterfaces(devices.value, nullptr, &guid, index, &interfaceData)) {
            if (GetLastError() != ERROR_NO_MORE_ITEMS)
                result.error = L"Impossibile completare il rilevamento. Premi Aggiorna per riprovare.";
            break;
        }
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(devices.value, &interfaceData, nullptr, 0, &size, nullptr);
        if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        std::vector<unsigned char> buffer(size);
        auto detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA node{sizeof(SP_DEVINFO_DATA)};
        if (!SetupDiGetDeviceInterfaceDetailW(devices.value, &interfaceData, detail, size, nullptr, &node)) continue;
        std::wstring path = detail->DevicePath;
        auto normalized = Lower(path);
        const auto name = Model(normalized);
        if (!name) continue;
        auto id = ControllerId(node.DevInst);
        if (id.empty()) id = normalized;
        if (std::find(activeIds.begin(), activeIds.end(), id) != activeIds.end() || !HasGamepadUsage(path, id))
            continue;

        Controller controller;
        controller.path = std::move(path);
        controller.name = name;
        controller.bluetooth = BluetoothTarget(id) || normalized.find(L"bth") != std::wstring::npos;
        if (controller.bluetooth && BluetoothConnectionAbsent(id)) continue;
        controller.instance = id;
        // An active USB interface can be reused by an entirely different controller.
        // Never seed its identity or colour from a previous occupant of the port.
        if (controller.bluetooth) {
            controller.identity = BluetoothControllerIdentity(id);
            if (!controller.identity.empty()) controller.shellCode = CachedShellCode(controller.identity);
        }
        ReadBattery(controller, id);
        if (!controller.bluetooth) RememberUsbCard(controller);
        ResolveShell(controller);
        activeIds.push_back(std::move(id));
        result.controllers.push_back(std::move(controller));
    }
    AddKnownInterfaces(result, activeIds);
    return result;
}

void StabilizeBatteryReading(Controller& reading, const Controller& previous) {
    if (reading.paused || previous.paused || reading.path.empty() || reading.path != previous.path ||
        (!reading.identity.empty() && !previous.identity.empty() && reading.identity != previous.identity) ||
        reading.percent < 0 || previous.percent < 0 || reading.batteryState != previous.batteryState) return;
    if (reading.batteryState != BatteryState::Charging && reading.batteryState != BatteryState::OnBattery)
        return;
    if (std::abs(reading.percent - previous.percent) < 20 || reading.percent == previous.pendingPercent)
        return;

    // A large jump on an active connection must recur before it replaces the displayed level.
    reading.pendingPercent = reading.percent;
    reading.percent = previous.percent;
    reading.battery = previous.battery;
}
