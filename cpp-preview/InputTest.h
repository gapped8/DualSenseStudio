#pragma once

#include <windows.h>
#include <functional>
#include <optional>
#include "Controllers.h"

using ControllerList = std::function<std::vector<Controller>()>;
using LightReader = std::function<std::optional<COLORREF>(const Controller&)>;
void ShowInputTest(HWND owner, const Controller& controller, bool demo, LightReader light, ControllerList devices = {});
