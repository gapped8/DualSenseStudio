#pragma once

#include "Controllers.h"
#include <string_view>
#include <windows.h>
std::wstring FactoryToken(std::string_view serial);

struct ConnectionResult {
    std::wstring message;
    bool needsAuthorization = false;
};

bool IsUsbGamepadId(std::wstring_view id);
bool CanChangeConnection(const Controller& controller);
bool BluetoothConnectionAbsent(std::wstring_view id);
std::wstring BluetoothControllerIdentity(std::wstring_view id);
ConnectionResult ChangeConnection(const Controller& controller);
ConnectionResult RequestUsbAuthorization(HWND owner, const Controller& controller);
DWORD ConfigureUsbAuthorization(const std::wstring& id, const std::wstring& callerSid);
