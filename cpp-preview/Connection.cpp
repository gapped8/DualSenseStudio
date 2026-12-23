#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <bluetoothapis.h>
#include <cfgmgr32.h>
#include <cfg.h>
#include <sddl.h>
#include <shellapi.h>
#include <initguid.h>
#include <taskschd.h>

#include <array>
#include <cstdlib>
#include <cwctype>
#include "Connection.h"

namespace {

template <class T> struct ComObject {
    T* value = nullptr;
    ~ComObject() { if (value) value->Release(); }
    T* operator->() const { return value; }
    ComObject() = default;
    ComObject(const ComObject&) = delete;
};

struct ComSession {
    HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComSession() { if (SUCCEEDED(status)) CoUninitialize(); }
};

struct TextValue {
    BSTR value = nullptr;
    TextValue() = default;
    explicit TextValue(const wchar_t* text) : value(SysAllocString(text)) {}
    ~TextValue() { SysFreeString(value); }
    TextValue(const TextValue&) = delete;
};

struct WinHandle {
    HANDLE value = nullptr;
    ~WinHandle() { if (value) CloseHandle(value); }
};

std::wstring CurrentUserSid(bool requireElevation = false) {
    WinHandle token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value)) return {};
    DWORD bytes = 0;
    if (requireElevation) {
        TOKEN_ELEVATION elevation{};
        if (!GetTokenInformation(token.value, TokenElevation, &elevation, sizeof(elevation), &bytes) ||
            !elevation.TokenIsElevated) return {};
    }
    GetTokenInformation(token.value, TokenUser, nullptr, 0, &bytes);
    if (!bytes) return {};
    std::vector<unsigned char> data(bytes);
    if (!GetTokenInformation(token.value, TokenUser, data.data(), bytes, &bytes)) return {};
    wchar_t* sid = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid, &sid)) return {};
    std::wstring result(sid);
    LocalFree(sid);
    return result;
}

struct Radios {
    HANDLE radio = nullptr;
    BLUETOOTH_FIND_RADIO_PARAMS params{sizeof(BLUETOOTH_FIND_RADIO_PARAMS)};
    HBLUETOOTH_RADIO_FIND search = BluetoothFindFirstRadio(&params, &radio);
    ~Radios() {
        if (radio) CloseHandle(radio);
        if (search) BluetoothFindRadioClose(search);
    }
    bool Next() {
        if (radio) CloseHandle(radio);
        radio = nullptr;
        return search && BluetoothFindNextRadio(search, &radio);
    }
};

ULONGLONG RadioAddress(std::wstring_view id) {
    if (!id.starts_with(L"bthenum\\{00001124-0000-1000-8000-00805f9b34fb}_vid&000"))
        return 0;
    const auto model = id.find(L"054c_pid&0ce6\\");
    if (model == std::wstring_view::npos && id.find(L"054c_pid&0df2\\") == std::wstring_view::npos)
        return 0;
    const auto start = id.rfind(L'&');
    if (start == std::wstring_view::npos || id.size() != start + 23 || id[start + 13] != L'_') return 0;
    ULONGLONG address = 0;
    for (wchar_t digit : id.substr(start + 1, 12)) {
        if (digit < L'0' || (digit > L'9' && digit < L'a') || digit > L'f') return 0;
        address = (address << 4) | static_cast<unsigned>(digit <= L'9' ? digit - L'0' : digit - L'a' + 10);
    }
    return address;
}

std::wstring DisconnectBluetooth(const Controller& controller) {
    ULONGLONG address = RadioAddress(controller.instance);
    if (!address) return L"Indirizzo Bluetooth del controller non disponibile.";
    constexpr DWORD disconnect = 0x41000c;
    Radios radios;
    if (radios.search) do {
        DWORD bytes = 0;
        if (!DeviceIoControl(radios.radio, disconnect, &address, sizeof(address), nullptr, 0, &bytes, nullptr))
            continue;
        for (int attempt = 0; attempt < 12; ++attempt) {
            BLUETOOTH_DEVICE_INFO device{sizeof(BLUETOOTH_DEVICE_INFO)};
            device.Address.ullLong = address;
            if (BluetoothGetDeviceInfo(radios.radio, &device) == ERROR_SUCCESS && !device.fConnected)
                return L"Bluetooth scollegato. Premi PS sul controller per ricollegarlo.";
            Sleep(100);
        }
        break;
    } while (radios.Next());
    return L"Windows non ha confermato lo scollegamento Bluetooth.";
}

bool UsbState(const std::wstring& id, bool enabled) {
    auto writableId = id;
    DEVINST node = 0;
    ULONG flags = 0, problem = 0;
    return CM_Locate_DevNodeW(&node, writableId.data(), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
        CM_Get_DevNode_Status(&flags, &problem, node, 0) == CR_SUCCESS &&
        (enabled ? problem == 0 && (flags & DN_STARTED) : problem == CM_PROB_DISABLED);
}

std::wstring TaskToken(const std::wstring& id) {
    std::string input;
    input.reserve(id.size());
    for (wchar_t ch : id) input.push_back(static_cast<char>(std::towupper(ch)));
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    std::array<UCHAR, 32> hash{};
    BCRYPT_HASH_HANDLE handle = nullptr;
    auto result = BCryptCreateHash(algorithm, &handle, nullptr, 0, nullptr, 0, 0);
    if (result >= 0) {
        result = BCryptHashData(handle, reinterpret_cast<UCHAR*>(input.data()), static_cast<ULONG>(input.size()), 0);
        if (result >= 0) result = BCryptFinishHash(handle, hash.data(), static_cast<ULONG>(hash.size()), 0);
        BCryptDestroyHash(handle);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (result < 0) return {};
    std::wstring token;
    for (size_t j = 0; j < 12; ++j) {
        constexpr wchar_t hex[] = L"0123456789ABCDEF";
        token.push_back(hex[hash[j] >> 4]);
        token.push_back(hex[hash[j] & 15]);
    }
    return token;
}

bool SameText(BSTR actual, const std::wstring& expected) {
    return actual && CompareStringOrdinal(actual, static_cast<int>(SysStringLen(actual)),
        expected.c_str(), static_cast<int>(expected.size()), TRUE) == CSTR_EQUAL;
}

std::wstring SystemFolder() {
    wchar_t directory[MAX_PATH]{};
    const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
    return length && length < MAX_PATH ? std::wstring(directory, length) : L"";
}

std::wstring TaskArguments(const std::wstring& id, bool enable) {
    return (enable ? L"/enable-device \"" : L"/disable-device \"") + id + (enable ? L"\"" : L"\" /force");
}

std::wstring TaskName(const std::wstring& token, bool enable, bool background) {
    return L"DualSense Studio USB " + token + (enable ? L" On" : L" Off") + (background ? L" Background" : L"");
}

bool OpenTaskFolder(ComObject<ITaskService>& service, ComObject<ITaskFolder>& root) {
    VARIANT empty{};
    TextValue path(L"\\");
    return SUCCEEDED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
        IID_ITaskService, reinterpret_cast<void**>(&service.value))) &&
        SUCCEEDED(service->Connect(empty, empty, empty, empty)) &&
        SUCCEEDED(service->GetFolder(path.value, &root.value));
}

bool MissingTask(HRESULT status) {
    return status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || status == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}

bool IsApprovedTask(IRegisteredTask* task, const std::wstring& id, bool enable, bool background) {
    ComObject<ITaskDefinition> definition;
    ComObject<IPrincipal> principal;
    ComObject<IActionCollection> actions;
    ComObject<IAction> action;
    ComObject<IExecAction> executable;
    LONG count = 0;
    TASK_RUNLEVEL_TYPE runLevel{};
    TASK_LOGON_TYPE logonType{};
    if (FAILED(task->get_Definition(&definition.value)) ||
        FAILED(definition->get_Principal(&principal.value)) || FAILED(principal->get_RunLevel(&runLevel)) ||
        FAILED(principal->get_LogonType(&logonType)) || runLevel != TASK_RUNLEVEL_HIGHEST ||
        logonType != (background ? TASK_LOGON_S4U : TASK_LOGON_INTERACTIVE_TOKEN) ||
        FAILED(definition->get_Actions(&actions.value)) || FAILED(actions->get_Count(&count)) || count != 1 ||
        FAILED(actions->get_Item(1, &action.value)) ||
        FAILED(action->QueryInterface(IID_IExecAction, reinterpret_cast<void**>(&executable.value)))) return false;

    const auto directory = SystemFolder();
    if (directory.empty()) return false;
    TextValue path, command;
    return SUCCEEDED(executable->get_Path(&path.value)) && SUCCEEDED(executable->get_Arguments(&command.value)) &&
        SameText(path.value, directory + L"\\pnputil.exe") && SameText(command.value, TaskArguments(id, enable));
}

ConnectionResult ChangeUsb(const Controller& controller) {
    const auto& id = controller.instance;
    const bool enable = controller.paused;
    const wchar_t* success = enable ? L"Comandi USB riattivati." : L"Comandi USB in pausa.";
    if (UsbState(id, enable)) return {success};
    const auto token = TaskToken(id);
    ComSession com;
    ComObject<ITaskService> service;
    ComObject<ITaskFolder> root;
    if (token.empty() || FAILED(com.status) || !OpenTaskFolder(service, root))
        return {L"Impossibile accedere alle autorizzazioni USB di Windows."};

    bool missing = true;
    for (bool background : {true, false}) {
        TextValue name(TaskName(token, enable, background).c_str());
        ComObject<IRegisteredTask> task;
        const HRESULT lookup = root->GetTask(name.value, &task.value);
        if (FAILED(lookup)) {
            missing = missing && MissingTask(lookup);
            continue;
        }
        if (!IsApprovedTask(task.value, id, enable, background)) return {L"Autorizzazione USB non valida."};
        VARIANT empty{};
        ComObject<IRunningTask> run;
        if (FAILED(task->Run(empty, &run.value))) return {L"Windows ha rifiutato il comando USB autorizzato."};
        const auto deadline = GetTickCount64() + 8000;
        do {
            if (UsbState(id, enable)) return {success};
            Sleep(100);
        } while (GetTickCount64() < deadline);
        if (run.value) {
            TASK_STATE state{};
            if (SUCCEEDED(run->get_State(&state)) && (state == TASK_STATE_QUEUED || state == TASK_STATE_RUNNING))
                run->Stop();
        }
        return {UsbState(id, enable) ? success : L"Windows non ha cambiato lo stato USB del controller."};
    }
    if (missing) return {L"Premi Autorizza USB per configurare i comandi di questo controller.", true};
    return {L"Windows non ha consentito la lettura delle autorizzazioni USB."};
}

bool RegisterUsbTask(ITaskService* service, ITaskFolder* root, const std::wstring& token,
    const std::wstring& id, const std::wstring& sid, bool enable) {
    TextValue name(TaskName(token, enable, true).c_str());
    ComObject<IRegisteredTask> existing;
    auto status = root->GetTask(name.value, &existing.value);
    if (SUCCEEDED(status)) return IsApprovedTask(existing.value, id, enable, true);
    if (!MissingTask(status)) return false;

    const auto directory = SystemFolder();
    if (directory.empty()) return false;
    TextValue user(sid.c_str());
    TextValue duration(L"PT30S");
    TextValue path((directory + L"\\pnputil.exe").c_str());
    TextValue working(directory.c_str());
    TextValue arguments(TaskArguments(id, enable).c_str());
    // Grant the configuring Windows account permission to read and run this fixed task.
    TextValue security((L"O:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FRFX;;;" + sid + L")").c_str());
    if (!name.value || !user.value || !duration.value || !path.value || !working.value ||
        !arguments.value || !security.value) return false;
    ComObject<ITaskDefinition> definition;
    ComObject<IPrincipal> principal;
    ComObject<ITaskSettings> settings;
    ComObject<IActionCollection> actions;
    ComObject<IAction> action;
    ComObject<IExecAction> executable;
    if (FAILED(service->NewTask(0, &definition.value)) ||
        FAILED(definition->get_Principal(&principal.value)) || FAILED(principal->put_UserId(user.value)) ||
        FAILED(principal->put_LogonType(TASK_LOGON_S4U)) || FAILED(principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST)) ||
        FAILED(definition->get_Settings(&settings.value)) ||
        FAILED(settings->put_AllowDemandStart(VARIANT_TRUE)) ||
        FAILED(settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE)) ||
        FAILED(settings->put_StopIfGoingOnBatteries(VARIANT_FALSE)) ||
        FAILED(settings->put_ExecutionTimeLimit(duration.value)) ||
        FAILED(definition->get_Actions(&actions.value)) || FAILED(actions->Create(TASK_ACTION_EXEC, &action.value)) ||
        FAILED(action->QueryInterface(IID_IExecAction, reinterpret_cast<void**>(&executable.value))) ||
        FAILED(executable->put_Path(path.value)) || FAILED(executable->put_Arguments(arguments.value)) ||
        FAILED(executable->put_WorkingDirectory(working.value))) return false;

    VARIANT account{}, password{}, acl{};
    account.vt = VT_BSTR;
    account.bstrVal = user.value;
    acl.vt = VT_BSTR;
    acl.bstrVal = security.value;
    ComObject<IRegisteredTask> registered;
    return SUCCEEDED(root->RegisterTaskDefinition(name.value, definition.value, TASK_CREATE | TASK_DONT_ADD_PRINCIPAL_ACE,
        account, password, TASK_LOGON_S4U, acl, &registered.value));
}

} // namespace

std::wstring FactoryToken(std::string_view serial) {
    if (serial.size()!=17 || serial.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcdefghijklmnopqrstuvwxyz")!=serial.npos) return {};
    return TaskToken(std::wstring(serial.begin(),serial.end()));
}

bool IsUsbGamepadId(std::wstring_view id) {
    constexpr std::wstring_view model = L"usb\\vid_054c&pid_0ce6&mi_03\\";
    constexpr std::wstring_view edge = L"usb\\vid_054c&pid_0df2&mi_03\\";
    if ((!id.starts_with(model) && !id.starts_with(edge)) || id.size() <= model.size() ||
        id.size() >= MAX_DEVICE_ID_LEN) return false;
    return id.substr(model.size()).find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789_&-") ==
        std::wstring_view::npos;
}

bool CanChangeConnection(const Controller& controller) {
    return !controller.offline &&
        (controller.bluetooth ? RadioAddress(controller.instance) != 0 : IsUsbGamepadId(controller.instance));
}

bool BluetoothConnectionAbsent(std::wstring_view id) {
    const auto address = RadioAddress(id);
    if (!address) return false;
    bool found = false;
    Radios radios;
    if (radios.search) do {
        BLUETOOTH_DEVICE_INFO device{sizeof(BLUETOOTH_DEVICE_INFO)};
        device.Address.ullLong = address;
        if (BluetoothGetDeviceInfo(radios.radio, &device) != ERROR_SUCCESS) continue;
        if (device.fConnected) return false;
        found = true;
    } while (radios.Next());
    return found;
}

std::wstring BluetoothControllerIdentity(std::wstring_view id) {
    const auto address = RadioAddress(id);
    unsigned char bytes[6]{};
    for (int i = 0; i < 6; ++i) bytes[i] = static_cast<unsigned char>(address >> (8 * i));
    return FormatControllerIdentity(bytes);
}

ConnectionResult ChangeConnection(const Controller& controller) {
    if (!CanChangeConnection(controller)) return {L"Comando non disponibile per questa connessione."};
    return controller.bluetooth ? ConnectionResult{DisconnectBluetooth(controller)} : ChangeUsb(controller);
}

DWORD ConfigureUsbAuthorization(const std::wstring& id, const std::wstring& callerSid) {
    if (!IsUsbGamepadId(id)) return ERROR_INVALID_PARAMETER;
    const auto sid = CurrentUserSid(true);
    if (sid.empty()) return ERROR_ELEVATION_REQUIRED;
    if (sid != callerSid) return ERROR_LOGON_FAILURE;
    DEVINST node{};
    auto device = id;
    if (CM_Locate_DevNodeW(&node, device.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return ERROR_DEVICE_NOT_CONNECTED;

    const auto token = TaskToken(id);
    ComSession com;
    ComObject<ITaskService> service;
    ComObject<ITaskFolder> root;
    if (token.empty() || FAILED(com.status) || !OpenTaskFolder(service, root) ||
        !RegisterUsbTask(service.value, root.value, token, id, sid, true) ||
        !RegisterUsbTask(service.value, root.value, token, id, sid, false)) return ERROR_ACCESS_DENIED;
    return ERROR_SUCCESS;
}

ConnectionResult RequestUsbAuthorization(HWND owner, const Controller& controller) {
    if (controller.bluetooth || !IsUsbGamepadId(controller.instance))
        return {L"Interfaccia USB non riconosciuta."};
    std::wstring executable(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    const auto sid = CurrentUserSid();
    if (length == 0 || length >= executable.size() || sid.empty())
        return {L"Impossibile avviare l’autorizzazione USB.", true};
    executable.resize(length);
    const auto arguments = L"--autorizza-usb \"" + controller.instance + L"\" " + sid;
    SHELLEXECUTEINFOW launch{sizeof(SHELLEXECUTEINFOW)};
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    launch.hwnd = owner;
    launch.lpVerb = L"runas";
    launch.lpFile = executable.c_str();
    launch.lpParameters = arguments.c_str();
    launch.nShow = SW_HIDE;
    if (!ShellExecuteExW(&launch)) {
        if (GetLastError() == ERROR_CANCELLED) return {L"Autorizzazione USB annullata.", true};
        return {L"Windows non ha avviato l’autorizzazione USB.", true};
    }
    WinHandle process{launch.hProcess};
    DWORD code = ERROR_ACCESS_DENIED;
    if (process.value && WaitForSingleObject(process.value, INFINITE) == WAIT_OBJECT_0 &&
        GetExitCodeProcess(process.value, &code) && code == ERROR_SUCCESS) {
        return {L"Comandi USB autorizzati per questo controller."};
    }
    if (code == ERROR_LOGON_FAILURE)
        return {L"Conferma l’autorizzazione con l’account Windows che usa l’app.", true};
    if (code == ERROR_DEVICE_NOT_CONNECTED) return {L"Ricollega il controller e riprova.", true};
    return {L"Windows non ha registrato i comandi USB per questo controller.", true};
}
