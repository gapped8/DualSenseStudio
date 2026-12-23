#pragma once
#include <windows.h>
#include <array>
#include <bitset>
#include <cmath>
#include <functional>
#include <initializer_list>
#include "Controllers.h"

using StickValues = std::array<WORD,12>;
struct CalibrationLap {
    std::bitset<48> sectors;
    int laps=0;
    void record(int x,int y) {
        const double dx=x-127.5, dy=y-127.5;
        if(laps>=4 || dx*dx+dy*dy<=102*102) return;
        sectors.set(int(std::atan2(dy,dx)*24/3.141592653589793+48.5)%48);
        if(sectors.count()>=46) { ++laps; sectors.reset(); }
    }
    double fraction() const { return (laps+sectors.count()/48.0)/4; }
};
struct CalibrationInput {
    bool signal=false, centered=false, tracking=false;
    CalibrationLap left,right;
    int lx=128,ly=128,rx=128,ry=128;
};
enum class Capture { Read, Start, Stop };
using CaptureInput=std::function<CalibrationInput(Capture)>;
void ShowAdvanced(HWND owner,const Controller& controller,bool preview,const CaptureInput& input,int initialPage);
enum class CalibrationAction { BeginCenter, SampleCenter, FinishCenter, BeginRange, FinishRange };
enum class CalibrationResult { Done, CenterActive, RangeActive, Unsupported, LockedOut, Unconfirmed };

class StickCalibration {
public:
    StickCalibration() = default;
    StickCalibration(const StickCalibration&) = delete;
    ~StickCalibration() { Close(); }
    void Close();
    CalibrationResult Run(const Controller& device, CalibrationAction action);

    bool Connect(const Controller& device);
    bool ReadValues(StickValues& values);
    bool Apply(const StickValues& values);
    bool Commit(const StickValues& expected);
    bool Reboot();
    struct Info {
        std::wstring serial, build, firmware, voltage, details, debug;
        WORD update=0;
    };
    Info Details();
    std::wstring Stats(WORD update);
    bool Valid(const StickValues& values) const;
private:
    bool Send(std::initializer_list<BYTE> command);
    bool Receive(BYTE group, BYTE action, int delay=15);
    bool WriteValues(const StickValues& values);
    bool Module(BYTE action, BYTE side);

    HANDLE file = INVALID_HANDLE_VALUE;
    std::vector<unsigned char> report;
    bool edge = false;
    BYTE active=0;
    int samples=0;
    bool Open(const Controller& device);
    bool TemporaryMode();
    bool Command(BYTE action, BYTE target, BYTE expected);
    bool Finish(BYTE target);
};
