#pragma once

#include <windows.h>
#include <array>
#include <optional>
#include "Controllers.h"

struct LightProfile {
    std::array<COLORREF, 4> colors{RGB(255, 0, 0), RGB(0, 191, 255), RGB(50, 205, 50), RGB(147, 112, 219)};
    int count = 1;
    int interval = 1000;
    int brightness = 100;
    COLORREF Output(int index) const;
    bool operator==(const LightProfile&) const = default;
};

std::optional<LightProfile> EditLightProfile(HWND owner, LightProfile profile);
std::optional<LightProfile> ReadLightProfile(const Controller& controller);
bool SaveLightProfile(const Controller& controller, const LightProfile& profile);
enum class LightSendResult { Failed, StartingBluetooth, Sent };
bool SetUsbStandby(const Controller& controller, bool standby);
LightSendResult SendLightbar(const Controller& controller, COLORREF color, bool initialize, bool release = false);


enum class VibrationPhase { Left, Right, Both, Complete, Cancelled, Failed, StopFailed };
struct VibrationStep { VibrationPhase phase; BYTE left, right; DWORD duration; };
// DualSense and Edge expose the same two independent rumble channels.
inline constexpr std::array<VibrationStep,3> VibrationSteps{{
    {VibrationPhase::Left,180,0,800}, {VibrationPhase::Right,0,180,800},
    {VibrationPhase::Both,160,160,900}
}};
VibrationPhase TestVibration(const Controller& controller, HANDLE cancel, HWND window, UINT message);

enum class TriggerStatus { Active, Released, Failed, ReleaseFailed };
TriggerStatus TestTriggers(const Controller& controller, HANDLE cancel, HWND window, UINT message);
