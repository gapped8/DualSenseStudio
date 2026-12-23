#pragma once

#include <windows.h>

#include <cstdint>
#include <span>
#include <vector>

#include "Controllers.h"

struct PadInput {
    int leftX = 128;
    int leftY = 128;
    int rightX = 128;
    int rightY = 128;
    int leftTrigger = 0;
    int rightTrigger = 0;
    int hat = 8;
    std::uint32_t buttons = 0;
    bool hasExtendedButtons = false;
};

bool DecodePadInput(std::span<const std::uint8_t> report, bool bluetooth, PadInput& input);

enum class PadReadResult { Stopped, Sample, Disconnected };

class PadInputReader {
public:
    PadInputReader() = default;
    ~PadInputReader();
    PadInputReader(const PadInputReader&) = delete;
    PadInputReader& operator=(const PadInputReader&) = delete;

    bool Open(const Controller& controller);
    PadReadResult ReadNext(PadInput& input, HANDLE stop);
    void Close();

private:
    friend struct InputReplay;
    bool BeginRead();

    HANDLE file = INVALID_HANDLE_VALUE;
    HANDLE event = nullptr;
    OVERLAPPED operation{};
    std::vector<std::uint8_t> report;
    bool bluetooth = false;
    bool reading = false;
};
