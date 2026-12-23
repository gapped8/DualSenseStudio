#include "../cpp-preview/InputTest.cpp"
#include <cassert>
#include "../cpp-preview/Roster.h"
#include <cstdio>

// Replay two completed HID reads in the same worker tick, with no physical device.
static unsigned sample = 0;
static BOOL FakeRead(HANDLE, void* bytes, DWORD, DWORD*, OVERLAPPED* op) {
    auto p = static_cast<BYTE*>(bytes);
    p[0]=1;
    p[1]=sample ? 128 : 255;
    p[2]=p[3]=p[4]=128;
    p[5]=sample ? 0 : 255;
    p[8]=sample ? 8 : 0x28;
    ++sample;
    SetEvent(op->hEvent);
    return TRUE;
}
static BOOL FakeResult(HANDLE, OVERLAPPED*, DWORD* count, BOOL) {
    *count=64;
    return TRUE;
}
#define ReadFile FakeRead
#define GetOverlappedResult FakeResult
#include "../cpp-preview/PadInput.cpp"
#undef ReadFile
#undef GetOverlappedResult

struct InputReplay {
    static void Run() {
        PadInputReader reader;
        reader.event=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        reader.report.resize(64);
        HANDLE stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        assert(stop && reader.event && reader.BeginRead());
        Reading data;
        PadInput p;
        for(int i=0;i<2;++i) {
            assert(reader.ReadNext(p,stop)==PadReadResult::Sample);
            data.Publish(p);
        }
        assert(!data.current.buttons && data.held[1] && data.leftPeak==255);
        assert(data.current.leftTrigger==0 && !CircularityError(data.left));
        assert(std::any_of(data.left.begin(),data.left.end(),[](auto point){return point.distance>=255*255;}));
        SetEvent(stop);
        assert(reader.ReadNext(p,stop)==PadReadResult::Stopped);
        CloseHandle(stop);
        data.Reset();
        for (int i=0;i<360;i++) {
            double a=i*std::numbers::pi/180;
            RecordPoint(data.left,std::lround(127.5+127.5*std::cos(a)),std::lround(127.5+127.5*std::sin(a)));
        }
        assert(CircularityError(data.left).value()<1);
        data.Reset();
        assert(!CircularityError(data.left) && !data.leftPeak);
    }
};
void CalibrationReplay();
void ColorReplay() {
    // All factory codes listed in ds5_color, plus the Edge colourways.
    const wchar_t* codes[]={L"00",L"01",L"02",L"03",L"04",L"05",L"06",L"07",L"08",L"09",
        L"10",L"11",L"12",L"13",L"14",L"15",L"30",L"Z1",L"Z2",L"Z3",L"Z4",L"Z5",L"Z6",L"Z7",
        L"Z8",L"Z9",L"ZA",L"ZB",L"ZC",L"ZD",L"ZE",L"ZF",L"ZH",L"ZI",L"ZJ",L"ZK",L"ZM"};
    for(bool withAddress:{false,true}) {
        ControllerRoster roster(false);
        Controller c;
        c.instance=L"same-port"; c.path=L"same-path";
        auto card=[&] {
            auto cards=roster.Cards({c});
            auto it=std::find_if(cards.begin(),cards.end(),[](auto& v){return !v.offline;});
            assert(it!=cards.end() && it->shellCode==c.shellCode);
            return *it;
        };
        for(bool edge:{false,true}) {
            c.name=edge?L"DualSense Edge":L"DualSense";
            for(auto code:codes) {
                c.shellCode=code;
                if(edge && c.shellCode!=L"00" && c.shellCode!=L"01" && c.shellCode!=L"30") continue;
                c.factoryToken=c.name+c.shellCode;
                if(withAddress) c.identity=L"mac-"+c.factoryToken;
                assert(card().appearanceOverride.empty());
                assert(!StyleFor(c.shellCode).code.empty());
                assert(roster.SetColor(RosterKey(c),L"D06"));
                assert(card().appearanceOverride==L"D06");
            }
        }
        c.identity.clear(); c.factoryToken.clear(); c.shellCode.clear();
        assert(card().appearanceOverride.empty());
        c.name=L"DualSense"; c.shellCode=L"30"; c.factoryToken=c.name+c.shellCode;
        if(withAddress) c.identity=L"mac-"+c.factoryToken;
        assert(card().appearanceOverride==L"D06");
        assert(roster.SetColor(RosterKey(c),L""));
        assert(card().appearanceOverride.empty());
    }
    for(auto edition:{L"N5",L"NC",L"NF",L"NG",L"NH",L"NI",L"NJ",L"NK",L"NL",L"NM"}) {
        ControllerRoster roster(false);
        Controller c;
        c.name=L"DualSense"; c.path=L"usb"; c.instance=L"port";
        c.factoryToken=L"first"; c.shellCode=L"XX"; // synthetic unassigned code
        assert(roster.Cards({c})[0].shellCode==L"XX");
        assert(roster.SetFactoryColor(L"first",L"XX",edition));
        c.factoryToken=L"second";
        auto card=roster.Cards({c}).back();
        assert(card.shellCode==edition && card.factoryColor==L"XX" && card.appearanceOverride.empty());
        assert(roster.SetColor(L"second",L"D06"));
        assert(roster.Cards({c}).back().appearanceOverride==L"D06");
        assert(roster.SetFactoryColor(L"second",L"XX",L""));
        assert(roster.Cards({c}).back().shellCode==L"XX");
        c.shellCode=L"30";
        roster.Cards({c});
        assert(!roster.SetFactoryColor(L"second",L"30",edition));
        assert(roster.HideOffline(roster.Cards({c})));
        assert(roster.HasRemoved() && roster.Cards({c}).size()==1);
        assert(roster.RestoreRemoved() && roster.Cards({c}).size()==2);
        assert(roster.Remove(L"first") && roster.ClearRemoved());
        auto remaining=roster.Cards({c});
        assert(!roster.HasRemoved() && remaining.size()==1);
        assert(RosterKey(remaining.front())==L"second" && remaining.front().appearanceOverride==L"D06");
    }
    std::puts("OK: 10 local edition associations, new controller, override, removal and protected factory codes");
    for (auto [prefix,expected] : std::initializer_list<std::pair<std::string,const wchar_t*>>{
        {"F54C01K0H",L"NC"},{"F54701K0H",L"NF"},{"F44301KSE",L"NG"},{"G3330131W",L"NH"},
        {"G22801UG3",L"NI"},{"G33301Y71",L"NJ"},{"E6671257F",L"N5"},
        {"F43901KSE",L""},{"F44101KSE",L""},{"F55401K0H",L""},{"F54801K0H",L""},
        {"G32A01Y71",L""},{"F54901K0H",L""},{"G11301SL4",L""},{"E54812HNC",L""}}) {
        auto serial=prefix+"00000000";
        assert(EditionHint(serial,L"DualSense")==expected);
        assert(EditionHint(serial,L"DualSense Edge").empty());
        assert(EditionHint(prefix,L"DualSense").empty());
        assert(FactoryShellCode(serial)==(prefix[4]=='0'?L"01":L"12"));
    }
    std::puts("OK: 7 candidate prefixes and 8 control prefixes, no automatic overrides");
    assert(StyleFor(L"Z9").code==L"NN" && StyleFor(L"Z9").name==L"Alpine Green EWC 25");
    assert(StyleFor(L"01").name==L"Midnight Black");
    assert(StyleFor(L"ZZ").code.empty());
    // Synthetic suffixes keep the manufacturer's two-character field at positions 5 and 6.
    auto checkEdition=[](std::string prefix, const wchar_t* expected, const wchar_t* artwork) {
        prefix.resize(17,'0');
        auto code=FactoryShellCode(prefix);
        assert(code==expected && StyleFor(code).code==artwork);
    };
    checkEdition("E557Z8ZPP",L"Z8",L"NE");
    checkEdition("F666ZIGFL",L"ZI",L"N7");
    checkEdition("F667ZIGFL",L"ZI",L"N7");
    checkEdition("F664ZJEAS",L"ZJ",L"N9");
    checkEdition("TESTZH",L"ZH",L"N6");
    checkEdition("TESTZK",L"ZK",L"N8");
    checkEdition("TESTZM",L"ZM",L"N4");
    checkEdition("TESTZ7",L"Z7",L"Z7");
    checkEdition("TESTzc",L"ZC",L"ZC");
    assert(FactoryShellCode("E557Z8").empty());
    assert(FactoryShellCode("E557Z80000000000!").empty());
    std::puts("OK: 37 DualSense codes, 3 Edge finishes, shared port with/without address, manual choices and reconnect");
}

int main(){
    ColorReplay();
    {
        ControllerRoster roster(false);
        Controller usb,bt;
        usb.name=bt.name=L"DualSense";
        usb.shellCode=bt.shellCode=L"02";
        usb.path=L"usb";
        usb.factoryToken=L"serial";
        bt.bluetooth=true;
        bt.identity=L"paired";
        bt.offline=true;
        assert(roster.Cards({bt}).empty());
        assert(roster.Cards({usb,bt}).size()==1);
        bt.offline=false;
        bt.path=L"bluetooth";
        assert(roster.Cards({usb,bt}).size()==2);
        assert(roster.SetColor(L"serial",L"D02"));
        bt.offline=true;
        bt.path.clear();
        assert(roster.Cards({usb,bt}).size()==2);
        assert(roster.Remove(L"paired") && roster.ClearRemoved());
        for(int i=0;i<3;++i) {
            auto cards=roster.Cards({bt,usb});
            assert(cards.size()==1 && !cards.front().offline && cards.front().appearanceOverride==L"D02");
        }
        bt.offline=false;
        bt.path=L"bluetooth";
        assert(roster.Cards({usb,bt}).size()==2);
        std::puts("OK: deleted Bluetooth card stays gone until reconnect, same-colour USB preserved");
    }
    CalibrationReplay();
    InputReplay::Run();
    {
        Controller first, second;
        first.name=L"DualSense"; first.path=L"first";
        second.name=L"DualSense Edge"; second.path=L"second";
        TestState state(first,true);
        state.light=[](const Controller& c){return c.path==L"second" ? RGB(0,255,0) : RGB(255,0,0);};
        state.shared.leftPeak=255;
        state.visible.current.buttons=8;
        state.hasSignal=true;
        SelectController(state,second);
        assert(state.controller.path==second.path && state.repaintFace && !state.hasSignal);
        assert(state.shared.leftPeak==0 && !state.visible.current.buttons && state.led==RGB(0,255,0));
        SelectController(state,first);
        assert(state.controller.path==first.path && state.led==RGB(255,0,0));
        std::puts("OK: switch controllers and clear previous input");
    }
    for (char rev='1';rev<='6';++rev) {
        std::string serial(17,'A');
        serial[1]=rev;
        assert(BoardRevision(serial,L"DualSense")==std::wstring(L"BDM-0")+wchar_t(rev)+L"0");
        assert(BoardRevision(serial,L"DualSense Edge")==(rev<='2' ? std::wstring(L"HMB-0")+wchar_t(rev)+L"0" : L""));
    }
    assert(BoardRevision("A7AAAAAAAAAAAAAAA",L"DualSense").empty());
    assert(BoardRevision("A1",L"DualSense").empty());
    assert(BoardRevision("A1-AAAAAAAAAAAAAA",L"DualSense").empty());
    const auto& sequence=VibrationSteps;
    assert(sequence[0].left && !sequence[0].right);
    assert(!sequence[1].left && sequence[1].right);
    assert(sequence[2].left && sequence[2].right);
    for (auto step : sequence) assert(step.duration>650);
    std::puts("OK: BDM, HMB and unknown revisions");
    std::puts("OK: left, right, both and impulse duration");
    std::puts("OK: fast press/release, trigger peak, stick samples, shutdown, circularity, reset");
}

