#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "PadInput.h"

#include <hidsdi.h>
#include <hidpi.h>

bool DecodePadInput(std::span<const std::uint8_t> report, bool bluetooth, PadInput& input) {
    if (report.empty()) return false;
    const bool basic = bluetooth && report[0] == 0x01;
    const bool fullBluetooth = bluetooth && !basic;
    const std::size_t start = fullBluetooth ? 2 : 1;
    if (report[0] != (fullBluetooth ? 0x31 : 0x01) || report.size() < (basic ? 10 : start + 10))
        return false;

    // Basic Bluetooth puts the buttons before the analog triggers.
    const std::size_t triggers = start + (basic ? 7 : 4);
    const std::size_t buttons = start + (basic ? 4 : 7);
    input.leftX = report[start];
    input.leftY = report[start + 1];
    input.rightX = report[start + 2];
    input.rightY = report[start + 3];
    input.leftTrigger = report[triggers];
    input.rightTrigger = report[triggers + 1];
    input.hat = report[buttons] & 0x0f;
    input.buttons = static_cast<std::uint32_t>(report[buttons] >> 4) |
        (static_cast<std::uint32_t>(report[buttons + 1]) << 4) |
        (static_cast<std::uint32_t>(report[buttons + 2] & (basic ? 0x03 : 0xff)) << 12);
    input.hasExtendedButtons = !basic;
    return true;
}

PadInputReader::~PadInputReader() {
    Close();
}

bool PadInputReader::Open(const Controller& controller) {
    Close();
    if (controller.paused || controller.path.empty()) return false;

    file = CreateFileW(controller.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    PHIDP_PREPARSED_DATA data = nullptr;
    if (!HidD_GetPreparsedData(file, &data)) {
        Close();
        return false;
    }
    HIDP_CAPS caps{};
    const auto status = HidP_GetCaps(data, &caps);
    HidD_FreePreparsedData(data);
    if (status != HIDP_STATUS_SUCCESS || caps.UsagePage != 1 || caps.Usage != 5 ||
        caps.InputReportByteLength < (controller.bluetooth ? 10 : 11)) {
        Close();
        return false;
    }

    bluetooth = controller.bluetooth;
    report.resize(caps.InputReportByteLength);
    event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (event && BeginRead()) return true;

    Close();
    return false;
}

bool PadInputReader::BeginRead() {
    ResetEvent(event);
    operation = {};
    operation.hEvent = event;
    reading = ReadFile(file, report.data(), static_cast<DWORD>(report.size()), nullptr, &operation) ||
        GetLastError() == ERROR_IO_PENDING;
    return reading;
}

PadReadResult PadInputReader::ReadNext(PadInput& input, HANDLE stop) {
    HANDLE events[]{stop, event};
    while (reading) {
        const auto ready = WaitForMultipleObjects(2, events, FALSE, INFINITE);
        if (ready == WAIT_OBJECT_0) return PadReadResult::Stopped;
        if (ready != WAIT_OBJECT_0 + 1) break;
        DWORD count = 0;
        reading = false;
        if (!GetOverlappedResult(file, &operation, &count, FALSE) || !count || count > report.size()) break;
        const bool valid = DecodePadInput(std::span(report.data(),count), bluetooth, input);
        BeginRead();
        // Return each sample before consuming another, even if the next read failed.
        if (valid) return PadReadResult::Sample;
    }
    return PadReadResult::Disconnected;
}

void PadInputReader::Close() {
    if (file != INVALID_HANDLE_VALUE) {
        if (reading) {
            CancelIoEx(file, &operation);
            DWORD count = 0;
            // The buffer and OVERLAPPED must outlive completion of the cancellation.
            GetOverlappedResult(file, &operation, &count, TRUE);
        }
        CloseHandle(file);
        file = INVALID_HANDLE_VALUE;
    }
    reading = false;
    if (event) {
        CloseHandle(event);
        event = nullptr;
    }
}
