#include <windows.h>
#include <string>
#include <cassert>
#include <map>
#include "../cpp-preview/Roster.h"

static std::map<std::wstring,std::wstring> values;
static LONG ReadValue(HKEY, LPCWSTR, LPCWSTR name, DWORD, DWORD*, void* out, DWORD* size) {
    if (!values.contains(name)) return ERROR_FILE_NOT_FOUND;
    const auto& value=values.at(name);
    DWORD bytes=(value.size()+1)*sizeof(wchar_t);
    if (*size<bytes) return ERROR_MORE_DATA;
    memcpy(out,value.c_str(),bytes);
    *size=bytes;
    return ERROR_SUCCESS;
}
static LONG SaveValue(HKEY,LPCWSTR,LPCWSTR name,DWORD,const void* data,DWORD) {
    values[name]=static_cast<const wchar_t*>(data);
    return ERROR_SUCCESS;
}
#define RegGetValueW ReadValue
#define RegSetKeyValueW SaveValue
#include "../cpp-preview/Controllers.cpp"

int main() {
    ControllerRoster roster(false);
    Controller live;
    live.instance=L"port";
    live.path=L"hid";
    live.name=L"DualSense";
    live.shellCode=L"02";
    live.factoryToken=L"1234567890ABCDEF12345678";
    values[L"link:port"]=L"01-02-03-04-05-06";
    auto pause=[] {
        Controller c;
        c.instance=L"port";
        c.paused=true;
        RestoreUsbCard(c);
        return c;
    };
    assert(pause().UnidentifiedUsb());
    roster.Cards({live});
    RememberUsbCard(live);
    auto cards=roster.Cards({pause()});
    assert(cards.size()==1 && cards.front().paused && cards.front().shellCode==L"02");
    live.identity=values[L"link:port"];
    live.shellCode=L"00";
    RememberUsbCard(live);
    assert(pause().identity==live.identity && pause().factoryToken.empty());
    live.identity.clear();
    live.factoryToken.clear();
    RememberUsbCard(live);
    assert(pause().UnidentifiedUsb());
}
