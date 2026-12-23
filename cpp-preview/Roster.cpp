#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <string_view>
#include <utility>
#include "PadArt.h"
#include "Roster.h"

namespace {

constexpr wchar_t Key[] = L"Software\\DualSense Studio\\Cpp";
constexpr wchar_t Value[] = L"ControllerRoster";

bool ValidColor(std::wstring_view code) {
    if (HasModelPrefix(code)) code.remove_prefix(1);
    return code.empty() || (code.size() == 2 &&
        code.find_first_not_of(L"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ") == code.npos);
}

bool Learnable(const std::wstring& raw) {
    return raw.size()==2 && ValidColor(raw) && StyleFor(raw).code.empty();
}

int Rank(const Controller& controller) {
    return controller.offline ? 0 : controller.paused ? 1 : controller.bluetooth ? 2 : 3;
}

} // namespace

bool MissingEdition(const std::wstring& id) {
    for(auto edition:{L"N5",L"NC",L"NF",L"NG",L"NH",L"NI",L"NJ",L"NK",L"NL",L"NM"})
        if(id==edition) return true;
    return false;
}

const std::wstring& RosterKey(const Controller& controller) {
    if (!controller.identity.empty()) return controller.identity;
    if (!controller.factoryToken.empty()) return controller.factoryToken;
    return controller.instance;
}

ControllerRoster::Iterator ControllerRoster::Find(const std::wstring& key) {
    return std::find_if(entries.begin(), entries.end(), [&](const Entry& entry) { return entry.key == key; });
}

void ControllerRoster::Load() {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, Key, Value, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t) || bytes > 65536) return;
    std::wstring data(bytes / sizeof(wchar_t) + 1, L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, Key, Value, RRF_RT_REG_SZ, nullptr, data.data(), &bytes) != ERROR_SUCCESS)
        return;
    data.resize(data.find(L'\0'));
    const std::wstring_view content(data);
    for (size_t start = 0; start < content.size();) {
        const auto next = content.find(L'\n', start);
        const auto line = content.substr(start, next == content.npos ? next : next - start);
        start = next == content.npos ? content.size() : next + 1;
        // A separate line type keeps factory codes distinct from per-pad overrides.
        if (line.size()==6 && line[0]==L'@' && line[3]==L'=') {
            std::wstring raw(line.substr(1,2)), artwork(line.substr(4,2));
            if (Learnable(raw) && MissingEdition(artwork)) learned[raw]=artwork;
            continue;
        }
        std::wstring_view fields[5];
        size_t field = 0, position = 0;
        for (; field < 4; ++field) {
            const auto end = line.find(L'|', position);
            if (end == line.npos) break;
            fields[field] = line.substr(position, end - position);
            position = end + 1;
        }
        if (field != 4) continue;
        fields[4] = line.substr(position);
        if (fields[0].empty() || fields[0].size() > 256 ||
            (fields[1] != L"0" && fields[1] != L"1") || !ValidColor(fields[2]) ||
            !ValidColor(fields[3]) || (fields[4] != L"0" && fields[4] != L"1")) continue;
        std::wstring key(fields[0]);
        if (Find(key) == entries.end()) entries.push_back({std::move(key),
            std::wstring(fields[2]), std::wstring(fields[3]), fields[1] == L"1", fields[4] == L"1"});
    }
    saved = std::move(data);
}

bool ControllerRoster::Save() {
    if (!persistent) return true;
    std::wstring value;
    for (const auto& entry : entries) {
        value += entry.key + (entry.edge ? L"|1|" : L"|0|") + entry.automaticColor + L"|" +
            entry.chosenColor + (entry.removed ? L"|1\n" : L"|0\n");
    }
    for (const auto& [raw,artwork] : learned) value+=L"@"+raw+L"="+artwork+L"\n";
    if (value == saved) return true;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, Key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    auto result = RegSetValueExW(key, Value, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
        static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    if (result != ERROR_SUCCESS) return false;
    saved = std::move(value);
    return true;
}

std::vector<Controller> ControllerRoster::Cards(const std::vector<Controller>& detected) {
    for (const auto& device : detected) {
        if (device.UnidentifiedUsb()) continue;
        const auto& key = RosterKey(device);
        if (key.empty() || key.find_first_of(L"|\n\r") != key.npos) continue;
        auto entry = Find(key);
        if (entry == entries.end()) {
            // Windows keeps paired Bluetooth interfaces after disconnection.
            // Only a live device can recreate a deleted card.
            if (device.offline) continue;
            entries.push_back({key, {}, {}, device.name == L"DualSense Edge"});
            entry = entries.end() - 1;
        }
        if (!device.shellCode.empty() && ValidColor(device.shellCode) && (!device.offline || entry->automaticColor.empty()))
            entry->automaticColor = device.shellCode;
    }
    for (auto& entry : entries) {
        if (entry.automaticColor.empty()) entry.automaticColor = KnownShellCode(entry.key);
    }
    Save();

    std::vector<Controller> cards;
    for (const auto& entry : entries) {
        if (entry.removed) continue;
        if (std::any_of(detected.begin(),detected.end(),[&](const auto& c){
            return !c.bluetooth && !c.path.empty() && c.instance==entry.key;
        })) continue;
        const Controller* best = nullptr;
        for (const auto& device : detected) {
            if (RosterKey(device) == entry.key && (!best || Rank(device) > Rank(*best))) best = &device;
        }
        Controller card;
        if (best) card = *best;
        else {
            card.instance = entry.key;
            card.name = entry.edge ? L"DualSense Edge" : L"DualSense";
            card.offline = true;
        }
        card.shellCode = entry.automaticColor;
        ResolveColor(card);
        card.appearanceOverride = entry.chosenColor;
        if (!entry.chosenColor.empty() && !HasModelPrefix(entry.chosenColor))
            card.appearanceOverride.insert(0, 1, entry.edge ? L'E' : L'D');
        cards.push_back(std::move(card));
    }
    for (const auto& device : detected)
        if (device.UnidentifiedUsb()) cards.push_back(device);
    return cards;
}

bool ControllerRoster::Remove(const std::wstring& key) {
    auto entry = Find(key);
    if (entry == entries.end()) return false;
    entry->removed = true;
    return Save();
}

bool ControllerRoster::SetColor(const std::wstring& key, const std::wstring& code) {
    auto entry = Find(key);
    if (entry == entries.end() || !ValidColor(code)) return false;
    entry->chosenColor = code;
    return Save();
}

void ControllerRoster::ResolveColor(Controller& c) const {
    c.factoryColor=c.shellCode;
    if(c.name!=L"DualSense") return;
    auto match=learned.find(c.factoryColor);
    if(match!=learned.end()) c.shellCode=match->second;
}

bool ControllerRoster::SetFactoryColor(const std::wstring& key,const std::wstring& raw,const std::wstring& artwork) {
    auto entry=Find(key);
    if(entry==entries.end() || entry->edge || entry->automaticColor!=raw || !Learnable(raw) ||
       (!artwork.empty() && !MissingEdition(artwork))) return false;
    auto previous=learned;
    auto choice=entry->chosenColor;
    if(artwork.empty()) learned.erase(raw);
    else {
        learned[raw]=artwork;
        entry->chosenColor.clear();
    }
    if(Save()) return true;
    learned=std::move(previous);
    entry->chosenColor=choice;
    return false;
}

bool ControllerRoster::HasRemoved() const {
    return std::any_of(entries.begin(), entries.end(), [](const Entry& entry) { return entry.removed; });
}

bool ControllerRoster::ClearRemoved() {
    auto previous = entries;
    std::erase_if(entries, [](const Entry& entry) { return entry.removed; });
    if (Save()) return true;
    entries = std::move(previous);
    return false;
}

bool ControllerRoster::HideOffline(const std::vector<Controller>& cards) {
    for (const auto& card : cards) {
        if (!card.offline) continue;
        auto entry = Find(RosterKey(card));
        if (entry != entries.end()) entry->removed = true;
    }
    return Save();
}

bool ControllerRoster::RestoreRemoved() {
    for (auto& entry : entries) entry.removed = false;
    return Save();
}
