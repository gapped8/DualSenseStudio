#pragma once

#include "Controllers.h"
#include <map>

bool MissingEdition(const std::wstring& id);
const std::wstring& RosterKey(const Controller& controller);

class ControllerRoster {
public:
    explicit ControllerRoster(bool persistent = true) : persistent(persistent) {}
    void Load();
    std::vector<Controller> Cards(const std::vector<Controller>& detected);
    bool Remove(const std::wstring& key);
    bool SetColor(const std::wstring& key, const std::wstring& code);
    bool SetFactoryColor(const std::wstring& key, const std::wstring& raw, const std::wstring& artwork);
    void ResolveColor(Controller& device) const;
    bool HasRemoved() const;
    bool RestoreRemoved();
    bool ClearRemoved();
    bool HideOffline(const std::vector<Controller>& cards);

private:
    struct Entry {
        std::wstring key, automaticColor, chosenColor;
        bool edge = false;
        bool removed = false;
    };

    using Iterator = std::vector<Entry>::iterator;
    Iterator Find(const std::wstring& key);
    bool Save();
    std::vector<Entry> entries;
    std::map<std::wstring,std::wstring> learned;
    std::wstring saved;
    bool persistent;
};
