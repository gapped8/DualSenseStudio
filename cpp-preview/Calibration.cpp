#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "Calibration.h"
#include "Connection.h"
#include <algorithm>
#include <hidsdi.h>
#include <hidpi.h>

void StickCalibration::Close() {
    active=0;
    samples=0;
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    file = INVALID_HANDLE_VALUE;
}

bool StickCalibration::Open(const Controller& device) {
    Close();
    if (device.bluetooth || device.offline || device.paused || device.path.empty()) return false;
    file = CreateFileW(device.path.c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    HIDD_ATTRIBUTES attr{sizeof(attr)};
    if (!HidD_GetAttributes(file,&attr) || attr.VendorID != 0x054c ||
        (attr.ProductID != 0x0ce6 && attr.ProductID != 0x0df2)) return false;
    edge = attr.ProductID == 0x0df2;
    if (device.name != (edge ? L"DualSense Edge" : L"DualSense")) return false;
    PHIDP_PREPARSED_DATA data = nullptr;
    if (!HidD_GetPreparsedData(file,&data)) return false;
    HIDP_CAPS caps{};
    auto status = HidP_GetCaps(data,&caps);
    HidD_FreePreparsedData(data);
    if (status != HIDP_STATUS_SUCCESS || caps.UsagePage != 1 || caps.Usage != 5 ||
        caps.InputReportByteLength != 64 || caps.FeatureReportByteLength < 64) return false;
    report.resize(caps.FeatureReportByteLength);
    if (!device.factoryToken.empty()) {
        if (!Send({1,0x13}) || !Receive(1,0x13,50)) return false;
        return FactoryToken({reinterpret_cast<const char*>(report.data()+4),17})==device.factoryToken;
    }
    if (!device.identity.empty()) {
        std::fill(report.begin(),report.end(),0);
        report[0]=0x09;
        std::wstring actual;
        if (HidD_GetFeature(file,report.data(),caps.FeatureReportByteLength) && report[0]==9)
            actual=FormatControllerIdentity(report.data()+1);
        // Some controllers return six zero bytes on the write handle.
        if (actual.empty() && Send({9,2}) && Receive(9,2))
            actual=FormatControllerIdentity(report.data()+4);
        if (actual!=device.identity) return false;
    }
    return true;
}

// Normal calibration is allowed only while nonvolatile storage is locked.
bool StickCalibration::TemporaryMode() {
    std::fill(report.begin(),report.end(),0);
    report[0]=0x80; report[1]=3; report[2]=3;
    const DWORD size=static_cast<DWORD>(report.size());
    if (!HidD_SetFeature(file,report.data(),size)) return false;
    for (int i=0; i<10; ++i) {
        Sleep(20);
        std::fill(report.begin(),report.end(),0);
        report[0]=0x81;
        if (!HidD_GetFeature(file,report.data(),size)) return false;
        if (report[0]==0x81 && report[1]==3 && report[2]==3 && report[3]==2)
            return report[4]==1;
    }
    return false;
}

// DualSense feature protocol, including the second commit acknowledgement on Edge.
// Reference: github.com/dualshock-tools/dualshock-tools.github.io/tree/main/js/controllers
bool StickCalibration::Command(BYTE action, BYTE target, BYTE expected) {
    std::fill(report.begin(),report.end(),0);
    report[0]=0x82; report[1]=action; report[2]=1; report[3]=target;
    const DWORD size=static_cast<DWORD>(report.size());
    if (!HidD_SetFeature(file,report.data(),size)) return false;
    Sleep(30);
    std::fill(report.begin(),report.end(),0);
    report[0]=0x83;
    if (!HidD_GetFeature(file,report.data(),size) || report[0]!=0x83 || report[1]!=1) return false;
    if (edge && expected==3 && target==1 && report[2]==3 && report[3]==0x12) return true;
    return report[2]==target && report[3]==expected;
}

bool StickCalibration::Finish(BYTE target) {
    if (!edge) return Command(2,target,2);
    return Command(2,target,1) && Command(2,target,3);
}

CalibrationResult StickCalibration::Run(const Controller& device, CalibrationAction action) {
    using Result=CalibrationResult;
    using A=CalibrationAction;
    if(action==A::SampleCenter) {
        if(active!=1 || samples>=5) return Result::Unconfirmed;
        if(!Command(3,1,1)) { Close(); return Result::Unconfirmed; }
        ++samples;
        return Result::CenterActive;
    }
    if(action==A::FinishRange || action==A::FinishCenter) {
        if(active!=(action==A::FinishRange?2:1) || (active==1 && samples<4)) return Result::Unconfirmed;
        const bool ok=Finish(active);
        Close();
        return ok ? Result::Done : Result::Unconfirmed;
    }
    if(active) return Result::Unconfirmed;
    if (!Open(device)) { Close(); return Result::Unsupported; }
    if (!TemporaryMode()) { Close(); return Result::LockedOut; }
    active=action==A::BeginCenter?1:2;
    if (!Command(1,active,1)) { Close(); return Result::Unconfirmed; }
    return active==1?Result::CenterActive:Result::RangeActive;
}

// Native port of DualShock Calibration GUI's DS5 and DS5 Edge controller methods.
// Copyright (c) 2024 the_al. MIT license in third_party/dualshock-tools/LICENSE.txt.
bool StickCalibration::Connect(const Controller& device) {
    if ((device.identity.empty() && device.factoryToken.empty()) || !Open(device)) { Close(); return false; }
    return true;
}

bool StickCalibration::Send(std::initializer_list<BYTE> command) {
    if (file==INVALID_HANDLE_VALUE || command.size()+1>report.size()) return false;
    std::fill(report.begin(),report.end(),0);
    report[0]=0x80;
    std::copy(command.begin(),command.end(),report.begin()+1);
    return HidD_SetFeature(file,report.data(),static_cast<ULONG>(report.size()));
}

bool StickCalibration::Receive(BYTE group,BYTE action,int delay) {
    for (int attempt=0;attempt<10;++attempt) {
        Sleep(attempt ? 30 : delay);
        std::fill(report.begin(),report.end(),0);
        report[0]=0x81;
        if (!HidD_GetFeature(file,report.data(),static_cast<ULONG>(report.size()))) return false;
        if (report[0]!=0x81 || report[1]!=group) continue;
        if (report[2]!=action && !(group==12 && (report[2]==2 || report[2]==4))) continue;
        if (report[3]==2 || (group==1 && action==0x13 && report[3]==3)) return true;
    }
    return false;
}

bool StickCalibration::Valid(const StickValues& values) const {
    // LL LT RL RT | LR LB RR RB | LX LY RX RY
    for (int i=0;i<4;++i) {
        const int lo=values[i], mid=values[i+8], hi=values[i+4];
        if (hi>(edge?4095:65535) || lo>=mid || mid>=hi) return false;
    }
    return true;
}

bool StickCalibration::ReadValues(StickValues& values) {
    const BYTE action=edge?4:2;
    if (!Send({12,action}) || !Receive(12,action,100)) return false;
    for (size_t i=0;i<values.size();++i)
        values[i]=WORD(report[4+2*i] | (report[5+2*i]<<8));
    return Valid(values);
}

bool StickCalibration::WriteValues(const StickValues& values) {
    if (file==INVALID_HANDLE_VALUE || !Valid(values)) return false;
    std::fill(report.begin(),report.end(),0);
    report[0]=0x80; report[1]=12; report[2]=1;
    for (size_t i=0;i<values.size();++i) {
        report[3+2*i]=BYTE(values[i]);
        report[4+2*i]=BYTE(values[i]>>8);
    }
    return HidD_SetFeature(file,report.data(),static_cast<ULONG>(report.size()));
}

bool StickCalibration::Apply(const StickValues& values) {
    if (file==INVALID_HANDLE_VALUE || !Valid(values) || !TemporaryMode() || !WriteValues(values)) return false;
    Sleep(100);
    StickValues actual{};
    return ReadValues(actual) && actual==values;
}

bool StickCalibration::Module(BYTE action,BYTE side) {
    return Send({21,action,side,BYTE(action==6?11:8)}) && Receive(21,action,200);
}

bool StickCalibration::Commit(const StickValues& expected) {
    StickValues current{};
    if (file==INVALID_HANDLE_VALUE || !TemporaryMode() || !ReadValues(current) || current!=expected)
        return false;
    bool ok=true;
    int attempted=0;
    if (edge) {
        for (BYTE side : {0,1}) {
            ++attempted;
            if (!Module(6,side)) { ok=false; break; }
        }
    }
    const bool triedUnlock=ok;
    if (ok) ok=Send({3,2,101,50,64,12}) && Receive(3,2);
    if (ok && edge) {
        Sleep(50);
        ok=ReadValues(current) && current==expected && WriteValues(current);
        Sleep(100);
    }
    // Always relock every attempted module, even after a failed acknowledgement.
    for (int side=0;side<attempted;++side)
        if (!Module(4,BYTE(side))) ok=false;
    if (triedUnlock) {
        if (edge) Sleep(100);
        bool relocked=false;
        for (int retry=0;retry<2 && !relocked;++retry)
            relocked=Send({3,1}) && Receive(3,1);
        if (!relocked) ok=false;
        Sleep(250);
    }
    return ok && TemporaryMode() && ReadValues(current) && current==expected;
}

bool StickCalibration::Reboot() {
    return file!=INVALID_HANDLE_VALUE && TemporaryMode() && Send({1,1});
}

StickCalibration::Info StickCalibration::Details() {
    Info info;
    if (file==INVALID_HANDLE_VALUE) return info;
    auto hex=[&](int pos,int count) {
        std::wstring out;
        while(count--) {
            BYTE b=report[pos+count];
            out+=L"0123456789ABCDEF"[b>>4];
            out+=L"0123456789ABCDEF"[b&15];
        }
        return out;
    };
    if (Send({1,19}) && Receive(1,19,50) &&
        !FactoryToken({reinterpret_cast<const char*>(report.data()+4),17}).empty())
        info.serial.assign(report.begin()+4,report.begin()+21);
    std::fill(report.begin(),report.end(),0);
    report[0]=0x20;
    if (HidD_GetFeature(file,report.data(),ULONG(report.size())) && report[0]==0x20) {
        for(int i=1;i<20;++i) {
            if(i==12) info.build+=L' ';
            if(report[i]>=32 && report[i]<127) info.build+=wchar_t(report[i]);
        }
        info.firmware=hex(28,4);
        info.update=WORD(report[44]+256*report[45]);
        info.details=L"Hardware\t"+hex(24,4)+L"\r\nTipo firmware\t"+hex(20,2)+
            L"\r\nSerie software\t"+hex(22,2)+L"\r\nAggiornamento\t"+hex(44,2)+
            L"\r\nComponenti FW\t"+hex(48,4)+L"   /   "+hex(52,4)+L"   /   "+hex(56,4);
        info.debug=L"Report firmware 0x20  /  byte 0-59\r\n";
        for(int i=0;i<60;++i) info.debug+=hex(i,1)+(i%15==14?L"\r\n":L" ");
    }
    if (Send({2,6}) && Receive(2,6)) {
        int mv=report[4]+256*report[5];
        if (mv>0 && mv<65535) info.voltage=std::to_wstring(mv)+L" mV";
    }
    info.debug+=TemporaryMode()?L"\r\nMemoria permanente protetta":L"\r\nProtezione memoria non confermata";
    return info;
}

std::wstring StickCalibration::Stats(WORD update) {
    const wchar_t* missing=L"Contatori non disponibili per questo firmware o risposta USB incompleta.";
    if(update<(edge?0x0177:0x0453) || !Send({0x70,1})) return missing;
    std::array<BYTE,336> data{};
    int pages=0;
    for(int n=0;n<24 && pages<6;++n) {
        std::fill(report.begin(),report.end(),0);
        report[0]=0x81;
        if(!HidD_GetFeature(file,report.data(),ULONG(report.size()))) return missing;
        if(report[0]!=0x81 || report[1]!=0x70 || report[2]!=1 || (report[3]!=2 && report[3]!=3)) {
            Sleep(10);
            continue;
        }
        std::copy_n(report.begin()+4,56,data.begin()+56*pages++);
        if(report[3]==2) break;
    }
    if(pages!=6) return missing;
    auto count=[&](int offset,int bytes=4) {
        unsigned v=0;
        for(int i=bytes;i>0;--i) v=(v<<8)|data[offset+i];
        return v==(bytes==4?0xffffffffu:0xffffu)?0u:v;
    };
    auto duration=[&](int pos) {
        unsigned t=count(pos);
        return std::to_wstring(t/3600)+L" h "+std::to_wstring(t/60%60)+L" min "+std::to_wstring(t%60)+L" s";
    };
    std::wstring out=L"UTILIZZO TOTALE\r\nAttivo\t"+duration(21)+L"\r\nIn carica\t"+duration(25)+
        L"\r\nVibrazione\t"+duration(29)+L"\r\nGrilletti L2 / R2\t"+duration(33)+L"   /   "+duration(37)+
        L"\r\nRicariche complete\t"+std::to_wstring(count(60,2))+L"\r\nConnessioni USB\t"+std::to_wstring(count(66,2))+
        L"\r\nBluetooth\t"+std::to_wstring(count(68,2))+L"\r\n\r\nPRESSIONI DEI TASTI\r\n";
    const wchar_t* standard[]={L"L2",L"L3",L"R1",L"R2",L"R3"};
    const wchar_t* stops[]={L"L2 (1)",L"L2 (2)",L"L2 (3)",L"R1",L"R2 (1)",L"R2 (2)",L"R2 (3)"};
    int pos=edge?86:110;
    auto add=[&](const wchar_t* name) {
        out+=std::wstring(name)+L"\t"+std::to_wstring(count(pos))+L"\r\n";
        pos+=4;
    };
    for(auto name:{L"Su",L"Giu",L"Sinistra",L"Destra",L"Triangolo",L"Croce",L"Quadrato",L"Cerchio",L"L1"}) add(name);
    if(edge) { for(auto name:stops) add(name); }
    else { for(auto name:standard) add(name); }
    for(auto name:{L"Tocchi touchpad",L"Clic touchpad",L"Options",L"Create",L"PS",L"Mute"}) add(name);
    if(edge) {
        add(L"LB"); add(L"RB");
        pos=182+29; add(L"L3"); add(L"Fn sinistro");
        pos=219+29; add(L"R3"); add(L"Fn destro");
    }
    return out;
}
