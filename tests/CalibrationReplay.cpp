#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../cpp-preview/Calibration.h"
#include <algorithm>
#include <hidsdi.h>
#include <hidpi.h>
#include <cassert>
#include <cstdio>

namespace {
bool edge, locked;
unsigned finishes, samples, writes;
BYTE action,target,group,op;
StickValues dataValues;
bool failModule;
unsigned modules, pageIndex;

BOOL SetReport(HANDLE, BYTE* bytes,DWORD) {
    ++writes;
    if (bytes[0]==0x80) {
        group=bytes[1]; op=bytes[2];
        if(group==0x70) pageIndex=0;
        if (group==12 && op==1) {
            for (int i=0;i<12;++i) dataValues[i]=bytes[3+2*i]+256*bytes[4+2*i];
        } else if (group==3 && op!=3) locked=op==1;
        else if (group==21) {
            if (op==6) modules|=1u<<bytes[3];
            else modules&=~(1u<<bytes[3]);
            if (failModule && op==6) return FALSE;
        }
        return TRUE;
    }
    assert(locked && bytes[0]==0x82 && bytes[2]==1);
    action=bytes[1];
    target=bytes[3];
    if (action==1) finishes=samples=0;
    if (action==2) ++finishes;
    if (action==3) ++samples;
    return TRUE;
}
BOOL GetReport(HANDLE,BYTE* bytes,DWORD) {
    if (bytes[0]==9) {
        for(int i=1;i<=6;++i) bytes[i]=BYTE(i);
    } else if (bytes[0]==0x81) {
        bytes[1]=group; bytes[2]=op; bytes[3]=2; bytes[4]=group==3 && locked;
        if (group==0x70) {
            bytes[3]=pageIndex==5?2:3;
            if(pageIndex==0) { bytes[26]=16; bytes[27]=14; }
            if(pageIndex==1) bytes[4+(edge?87:111)-56]=42;
            ++pageIndex;
        }
        if (group==12) {
            assert(op==(edge?4:2));
            for(int i=0;i<12;++i) {
                bytes[4+2*i]=BYTE(dataValues[i]);
                bytes[5+2*i]=BYTE(dataValues[i]>>8);
            }
        }
    } else {
        assert(bytes[0]==0x83);
        bytes[1]=1; bytes[2]=target;
        bytes[3]=action!=2 ? 1 : !edge ? 2 : finishes==1 ? 1 : 3;
    }
    return TRUE;
}
BOOL Attributes(HANDLE,HIDD_ATTRIBUTES* attr) {
    attr->VendorID=0x054c;
    attr->ProductID=edge ? 0x0df2 : 0x0ce6;
    return TRUE;
}
NTSTATUS Caps(PHIDP_PREPARSED_DATA,HIDP_CAPS* caps) {
    caps->UsagePage=1; caps->Usage=5;
    caps->InputReportByteLength=caps->FeatureReportByteLength=64;
    return HIDP_STATUS_SUCCESS;
}
}
#define CreateFileW(...) CreateEventW(nullptr,TRUE,FALSE,nullptr)
#define HidD_GetAttributes Attributes
#define HidD_GetPreparsedData(...) TRUE
#define HidD_FreePreparsedData(...) TRUE
#define HidP_GetCaps Caps
#define HidD_SetFeature SetReport
#define HidD_GetFeature GetReport
#define Sleep(ms) ((void)0)
#include "../cpp-preview/Calibration.cpp"

void CalibrationReplay() {
    using A=CalibrationAction;
    using R=CalibrationResult;
    for (bool isEdge : {false,true}) {
        edge=isEdge;
        Controller c;
        c.name=edge ? L"DualSense Edge" : L"DualSense";
        c.path=L"mock";
        StickCalibration session;
        c.bluetooth=true;
        writes=0;
        assert(session.Run(c,A::BeginCenter)==R::Unsupported && writes==0);
        c.bluetooth=false;
        locked=false;
        assert(session.Run(c,A::BeginCenter)==R::LockedOut && writes==1);
        locked=true;
        for(int total:{4,5}) {
            assert(session.Run(c,A::BeginCenter)==R::CenterActive);
            assert(session.Run(c,A::FinishCenter)==R::Unconfirmed);
            for(int i=0;i<total;++i) assert(session.Run(c,A::SampleCenter)==R::CenterActive);
            assert(session.Run(c,A::FinishCenter)==R::Done && samples==total && target==1);
        }
        CalibrationLap lap;
        for(int i=0;i<360;++i) lap.record(127,128);
        assert(lap.laps==0 && lap.sectors.none());
        for(int i=0;i<1440;++i) {
            double a=i*3.141592653589793/180;
            lap.record(128+int(125*cos(a)),128+int(125*sin(a)));
        }
        assert(lap.laps==4 && lap.fraction()==1);
        assert(finishes==(edge?2:1));
        assert(session.Run(c,A::BeginRange)==R::RangeActive && target==2);
        assert(session.Run(c,A::FinishRange)==R::Done && finishes==(edge?2:1));
        assert(session.Run(c,A::FinishRange)==R::Unconfirmed);

        c.identity=L"wrong";
        assert(!session.Connect(c));
        c.identity=L"01-02-03-04-05-06";
        assert(session.Connect(c));
        dataValues={100,101,102,103,3500,3501,3502,3503,2000,2001,2002,2003};
        StickValues v{};
        assert(session.ReadValues(v) && v==dataValues);
        v[8]=0;
        writes=0;
        assert(!session.Apply(v) && !writes);
        v[8]=2010;
        assert(!session.Commit(v) && locked);
        assert(session.Apply(v) && v==dataValues);
        assert(session.Commit(v) && locked && !modules);
        if (edge) {
            failModule=true;
            assert(!session.Commit(v) && locked && !modules);
            v[4]=4096;
            assert(!session.Valid(v));
        }
        writes=0;
        session.Stats(0);
        assert(writes==0);
        auto counters=session.Stats(0x630);
        assert(pageIndex==6 && counters.find(L"1 h 0 min 0 s")!=std::wstring::npos);
        assert(counters.find(L"Su\t42")!=std::wstring::npos);
        assert(session.Reboot() && group==1 && op==1);
    }
    std::puts("OK: advanced USB identity, validation, temporary apply, commit, module recovery and reboot");
    std::puts("OK: USB only, temporary mode, DualSense and Edge center/range");
}
