// ScreenPad Controller - mon remplaçant pour ASUS ScreenXpert (ScreenPad Plus)
// tout est dans ce fichier, c'est pas ouf niveau archi mais au moins ça build avec une seule commande
//
//   ScreenPadController.exe              -> la barre sur le ScreenPad (tourne en user normal)
//   ScreenPadController.exe --service    -> le helper (service SYSTEM) : power + backlight du ScreenPad
//   ScreenPadController.exe --install    -> (admin) copie dans Program Files + install / start du service
//   ScreenPadController.exe --setup      -> (admin) pareil que --install + coupe ScreenXpert
//   ScreenPadController.exe --uninstall  -> (admin) vire le service
//   ScreenPadController.exe --asus off|on-> (admin) désactive / réactive les services ASUS ScreenXpert
//
// note: le backlight passe par l'ACPI ASUS (classe WMI AsusAtkWmi_WMNB), admin only.
// device 0x00050031 = power du ScreenPad, 0x00050032 = backlight (0-255).
// j'ai trouvé les IDs dans le driver linux asus-wmi, merci à eux
// sans le helper on fallback sur une gamma ramp, mais windows bloque en dessous de ~50% :(

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <objbase.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <commdlg.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <shellscalingapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wbemidl.h>
#include <sddl.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <string>
#include <vector>
#include <map>
#include <functional>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <cstdarg>
#include <exception>

using namespace Gdiplus;

// ============================================================================ constantes
static const wchar_t* APP_NAME = L"ScreenPad Controller";
static const wchar_t* APP_VER = L"1.0.3";
static const wchar_t* SVC_NAME = L"ScreenPadHelper";
static const wchar_t* SVC_DISPLAY = L"ScreenPad Controller Helper";
static const wchar_t* PIPE_NAME = L"\\\\.\\pipe\\ScreenPadHelper";
static const wchar_t* RUN_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* RUN_VALUE = L"ScreenPadController";
static const wchar_t* HKLM_KEY = L"SOFTWARE\\ScreenPadController";
static const DWORD DEV_PAD_POWER = 0x00050031;
static const DWORD DEV_PAD_LIGHT = 0x00050032;
static const wchar_t* ASUS_SERVICES[] = { L"AsusScreenXpert", L"AsusScreenXpertHostService" };
static const wchar_t* ASUS_PROCESSES[] = { L"AsusAgni.exe", L"AsusAgniService.exe", L"AsusScreenXpertUI.exe", L"AsusScreenXpertReunion.exe",
                                           L"AsusLinkToScreenXpert.exe", L"AsusScreenPad.exe", L"AsusLibra.exe" };

#define WM_APP_SHOW (WM_APP + 1)
#define WM_APP_UNLOCKKB (WM_APP + 2)
#define WM_APP_SETUP (WM_APP + 3)

enum { T_TICK = 1, T_SLOW, T_APPLY, T_LAUNCH, T_CLIP, T_DRAG };
enum { HK_BAR = 1, HK_MOUSE };

// ============================================================================ langue (EN / FR)
static int g_langSetting = 0;      // 0 = suit windows, 1 = english, 2 = français
static bool g_fr = false;
static void ResolveLang() {
    if (g_langSetting == 1) g_fr = false;
    else if (g_langSetting == 2) g_fr = true;
    else g_fr = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_FRENCH;
}
static const wchar_t* T(const wchar_t* en, const wchar_t* fr) { return g_fr ? fr : en; }

// ============================================================================ petits utils
static std::wstring ExePath() {
    wchar_t p[MAX_PATH]; GetModuleFileNameW(NULL, p, MAX_PATH); return p;
}
static std::wstring InstallDir() {
    PWSTR pf = nullptr; std::wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, NULL, &pf))) { r = pf; r += L"\\ScreenPadController"; }
    CoTaskMemFree(pf); return r;
}
static std::wstring InstalledExe() { return InstallDir() + L"\\ScreenPadController.exe"; }
static bool SamePath(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }
static std::wstring Fmt(const wchar_t* f, ...) {
    wchar_t buf[512]; va_list ap; va_start(ap, f); _vsnwprintf_s(buf, _countof(buf), _TRUNCATE, f, ap); va_end(ap); return buf;
}

static std::wstring g_logPath;
static void Log(const wchar_t* f, ...) {
    if (g_logPath.empty()) return;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExW(g_logPath.c_str(), GetFileExInfoStandard, &fa) && fa.nFileSizeLow > 256 * 1024)
        MoveFileExW(g_logPath.c_str(), (g_logPath + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, g_logPath.c_str(), L"a, ccs=UTF-8") || !fp) return;
    SYSTEMTIME st; GetLocalTime(&st);
    fwprintf(fp, L"%04d-%02d-%02d %02d:%02d:%02d  ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    va_list ap; va_start(ap, f); vfwprintf(fp, f, ap); va_end(ap);
    fputwc(L'\n', fp); fclose(fp);
}

// ============================================================================ ACPI ASUS via WMI (marche que en admin, d'où le service)
class AtkWmi {
    IWbemServices* svc = nullptr;
    std::wstring path;
public:
    ~AtkWmi() { if (svc) svc->Release(); }
    bool Ready() const { return svc && !path.empty(); }
    bool Init() {
        IWbemLocator* loc = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WbemLocator, 0, CLSCTX_INPROC_SERVER, IID_IWbemLocator, (void**)&loc))) return false;
        BSTR ns = SysAllocString(L"ROOT\\WMI");
        HRESULT hr = loc->ConnectServer(ns, NULL, NULL, NULL, 0, NULL, NULL, &svc);
        SysFreeString(ns); loc->Release();
        if (FAILED(hr)) { svc = nullptr; return false; }
        CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, NULL, RPC_C_AUTHN_LEVEL_CALL,
                          RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE);
        IEnumWbemClassObject* en = nullptr;
        BSTR lang = SysAllocString(L"WQL"), q = SysAllocString(L"SELECT * FROM AsusAtkWmi_WMNB");
        hr = svc->ExecQuery(lang, q, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &en);
        SysFreeString(lang); SysFreeString(q);
        if (FAILED(hr) || !en) return false;
        IWbemClassObject* obj = nullptr; ULONG n = 0;
        if (en->Next(WBEM_INFINITE, 1, &obj, &n) == S_OK && n == 1) {
            VARIANT v; VariantInit(&v);
            if (SUCCEEDED(obj->Get(L"__PATH", 0, &v, 0, 0)) && v.vt == VT_BSTR) path = v.bstrVal;
            VariantClear(&v); obj->Release();
        }
        en->Release();
        return !path.empty();
    }
    bool Call(const wchar_t* method, DWORD dev, bool hasCtrl, DWORD ctrl, DWORD* outVal) {
        if (!Ready()) return false;
        IWbemClassObject *cls = nullptr, *inDef = nullptr, *in = nullptr, *out = nullptr;
        BSTR cn = SysAllocString(L"AsusAtkWmi_WMNB");
        HRESULT hr = svc->GetObject(cn, 0, NULL, &cls, NULL);
        SysFreeString(cn);
        if (FAILED(hr) || !cls) return false;
        bool ok = false;
        if (SUCCEEDED(cls->GetMethod(method, 0, &inDef, NULL)) && inDef && SUCCEEDED(inDef->SpawnInstance(0, &in))) {
            VARIANT v; VariantInit(&v); v.vt = VT_I4; v.lVal = (LONG)dev;
            in->Put(L"Device_ID", 0, &v, 0);
            if (hasCtrl) { v.lVal = (LONG)ctrl; in->Put(L"Control_status", 0, &v, 0); }
            BSTR p = SysAllocString(path.c_str()), m = SysAllocString(method);
            hr = svc->ExecMethod(p, m, 0, NULL, in, &out, NULL);
            SysFreeString(p); SysFreeString(m);
            if (SUCCEEDED(hr)) {
                ok = true;
                if (out && outVal) {
                    VARIANT r; VariantInit(&r);
                    if (SUCCEEDED(out->Get(hasCtrl ? L"result" : L"device_status", 0, &r, 0, 0))) {
                        if (r.vt == VT_I4) *outVal = (DWORD)r.lVal;
                        else if (r.vt == VT_UI4) *outVal = r.ulVal;
                    }
                    VariantClear(&r);
                }
            }
        }
        if (out) out->Release();
        if (in) in->Release();
        if (inDef) inDef->Release();
        cls->Release();
        return ok;
    }
    bool Get(DWORD dev, DWORD* val) { return Call(L"DSTS", dev, false, 0, val); }
    bool Set(DWORD dev, DWORD val) { DWORD r = 0; return Call(L"DEVS", dev, true, val, &r); }
};

// ============================================================================ le service helper (tourne en SYSTEM)
static SERVICE_STATUS_HANDLE g_ssh;
static SERVICE_STATUS g_sst;
static HANDLE g_svcStop, g_svcWake;

static void SvcSetState(DWORD s) {
    g_sst.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_sst.dwCurrentState = s;
    g_sst.dwControlsAccepted = (s == SERVICE_RUNNING)
        ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_POWEREVENT | SERVICE_ACCEPT_SESSIONCHANGE) : 0;
    g_sst.dwWin32ExitCode = NO_ERROR;
    g_sst.dwWaitHint = (s == SERVICE_START_PENDING || s == SERVICE_STOP_PENDING) ? 5000 : 0;
    SetServiceStatus(g_ssh, &g_sst);
}

static DWORD WINAPI SvcCtrl(DWORD code, DWORD type, LPVOID, LPVOID) {
    switch (code) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        SvcSetState(SERVICE_STOP_PENDING); SetEvent(g_svcStop); return NO_ERROR;
    case SERVICE_CONTROL_POWEREVENT:
        if (type == PBT_APMRESUMEAUTOMATIC || type == PBT_APMRESUMESUSPEND) SetEvent(g_svcWake);
        return NO_ERROR;
    case SERVICE_CONTROL_SESSIONCHANGE:
        // on ne réveille PLUS au logon/unlock : c'était ça qui rallumait le ScreenPad après une extinction manuelle
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE: return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static DWORD RegGetDw(HKEY root, const wchar_t* key, const wchar_t* name, DWORD def) {
    DWORD v = def, sz = sizeof(v);
    if (RegGetValueW(root, key, name, RRF_RT_REG_DWORD, NULL, &v, &sz) != ERROR_SUCCESS) return def;
    return v;
}
static void RegSetDw(HKEY root, const wchar_t* key, const wchar_t* name, DWORD v) {
    HKEY k; if (RegCreateKeyExW(root, key, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, name, 0, REG_DWORD, (BYTE*)&v, sizeof(v)); RegCloseKey(k);
    }
}

// état que le service a lui-même demandé (-1 = inconnu, on ne sait pas encore)
static int g_expectPower = -1;

// "éteint" pour l'utilisateur = alimentation coupée OU rétroéclairage à 0 (le choix 0 % du raccourci)
static int g_expectOff = -1;   // -1 = inconnu, sinon 1 si le service a demandé "éteint"

// si le ScreenPad passe éteint / allumé sans que le service l'ait demandé, c'est l'utilisateur
// (raccourci clavier, G-Helper...) : on le retient dans UserOff pour ne pas le rallumer au réveil
static void SvcWatchPower(AtkWmi& wmi) {
    DWORD s = 0, light = 0;
    if (!wmi.Get(DEV_PAD_POWER, &s)) return;
    if (!wmi.Get(DEV_PAD_LIGHT, &light)) return;
    int off = ((s & 1) == 0 || (light & 0xFF) == 0) ? 1 : 0;
    if (g_expectOff == -1) { g_expectOff = off; return; }
    if (off != g_expectOff) {
        RegSetDw(HKEY_LOCAL_MACHINE, HKLM_KEY, L"UserOff", off ? 1 : 0);
        g_expectOff = off;
    }
}

// rallume le ScreenPad (boot / sortie de veille) SAUF si l'utilisateur l'a éteint lui-même (flag UserOff)
static void SvcPowerOnAndRestore(AtkWmi& wmi) {
    if (RegGetDw(HKEY_LOCAL_MACHINE, HKLM_KEY, L"UserOff", 0) == 1) return;
    g_expectPower = 1;
    g_expectOff = 0;
    wmi.Set(DEV_PAD_POWER, 1);
    DWORD b = RegGetDw(HKEY_LOCAL_MACHINE, HKLM_KEY, L"Backlight", 0xFFFFFFFF);
    if (b != 0xFFFFFFFF) wmi.Set(DEV_PAD_LIGHT, std::min<DWORD>(b, 255));
}

static std::string SvcHandle(AtkWmi& wmi, const char* cmd) {
    int v = 0;
    if (cmd[0] == '?') return wmi.Ready() ? "OK" : "NOWMI";
    if (cmd[0] == 'B' && sscanf_s(cmd + 1, "%d", &v) == 1) {
        v = std::max(0, std::min(255, v));
        g_expectOff = (v == 0) ? 1 : 0;
        if (!wmi.Set(DEV_PAD_LIGHT, (DWORD)v)) return "ERR";
        RegSetDw(HKEY_LOCAL_MACHINE, HKLM_KEY, L"Backlight", (DWORD)v);
        return "OK";
    }
    if (cmd[0] == 'P' && sscanf_s(cmd + 1, "%d", &v) == 1) {
        // P 0 = l'utilisateur éteint le ScreenPad : on le retient, le service ne le rallume plus tout seul
        RegSetDw(HKEY_LOCAL_MACHINE, HKLM_KEY, L"UserOff", v ? 0 : 1);
        g_expectPower = v ? 1 : 0;
        g_expectOff = v ? 0 : 1;
        return wmi.Set(DEV_PAD_POWER, v ? 1 : 0) ? "OK" : "ERR";
    }
    if (cmd[0] == 'G') {
        DWORD s = 0; if (!wmi.Get(DEV_PAD_LIGHT, &s)) return "ERR";
        char b[32]; sprintf_s(b, "V %u", (unsigned)(s & 0xFF)); return b;
    }
    return "BAD";
}

static void WINAPI SvcMain(DWORD, LPWSTR*) {
    g_ssh = RegisterServiceCtrlHandlerExW(SVC_NAME, SvcCtrl, NULL);
    if (!g_ssh) return;
    SvcSetState(SERVICE_START_PENDING);
    g_svcStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_svcWake = CreateEventW(NULL, FALSE, FALSE, NULL);
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL);
    SvcSetState(SERVICE_RUNNING);

    AtkWmi wmi;
    for (int i = 0; i < 60 && !wmi.Init(); i++) {         // au boot WMI est pas toujours prêt, du coup on retry pendant 1 min
        if (WaitForSingleObject(g_svcStop, 1000) == WAIT_OBJECT_0) break;
    }
    if (wmi.Ready()) SvcPowerOnAndRestore(wmi);

    PSECURITY_DESCRIPTOR sd = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)", SDDL_REVISION_1, &sd, NULL);
    SECURITY_ATTRIBUTES sa = { sizeof(sa), sd, FALSE };

    bool running = true;
    while (running) {
        HANDLE pipe = CreateNamedPipeW(PIPE_NAME, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 256, 256, 0, &sa);
        if (pipe == INVALID_HANDLE_VALUE) { if (WaitForSingleObject(g_svcStop, 1000) == WAIT_OBJECT_0) break; continue; }
        OVERLAPPED ov = {}; ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        bool connected = false;
        BOOL c = ConnectNamedPipe(pipe, &ov);
        DWORD e = GetLastError();
        if (c || e == ERROR_PIPE_CONNECTED) connected = true;
        else if (e == ERROR_IO_PENDING) {
            for (;;) {
                HANDLE hs[3] = { ov.hEvent, g_svcStop, g_svcWake };
                DWORD w = WaitForMultipleObjects(3, hs, FALSE, 2000);   // timeout = on regarde l'état réel (G-Helper / raccourci)
                if (w == WAIT_TIMEOUT) { if (wmi.Ready()) SvcWatchPower(wmi); continue; }
                if (w == WAIT_OBJECT_0) { connected = true; break; }
                if (w == WAIT_OBJECT_0 + 2) {              // retour de veille / login : on rallume le ScreenPad, sinon il reste noir des fois
                    if (!wmi.Ready()) wmi.Init();
                    if (wmi.Ready()) SvcPowerOnAndRestore(wmi);
                    continue;
                }
                running = false; CancelIo(pipe); break;
            }
        }
        if (connected) {
            char buf[64] = {}; DWORD rd = 0;
            ResetEvent(ov.hEvent);
            if (!ReadFile(pipe, buf, sizeof(buf) - 1, &rd, &ov)) {
                if (GetLastError() == ERROR_IO_PENDING && WaitForSingleObject(ov.hEvent, 2000) == WAIT_OBJECT_0)
                    GetOverlappedResult(pipe, &ov, &rd, FALSE);
                else { CancelIo(pipe); rd = 0; }
            }
            buf[std::min<DWORD>(rd, sizeof(buf) - 1)] = 0;
            std::string reply = rd ? SvcHandle(wmi, buf) : "BAD";
            DWORD wr = 0; ResetEvent(ov.hEvent);
            if (!WriteFile(pipe, reply.c_str(), (DWORD)reply.size(), &wr, &ov) && GetLastError() == ERROR_IO_PENDING)
                WaitForSingleObject(ov.hEvent, 2000);
            FlushFileBuffers(pipe);
            DisconnectNamedPipe(pipe);
        }
        CloseHandle(ov.hEvent);
        CloseHandle(pipe);
    }
    if (sd) LocalFree(sd);
    CoUninitialize();
    SvcSetState(SERVICE_STOPPED);
}

static bool PipeCmd(const char* cmd, std::string* reply = nullptr) {
    char buf[64] = {}; DWORD rd = 0;
    if (!CallNamedPipeW(PIPE_NAME, (LPVOID)cmd, (DWORD)strlen(cmd), buf, sizeof(buf) - 1, &rd, 300)) return false;
    buf[std::min<DWORD>(rd, sizeof(buf) - 1)] = 0;
    if (reply) *reply = buf;
    return true;
}

// ============================================================================ commandes admin (--install, --setup, --asus...)
static bool WaitServiceState(SC_HANDLE s, DWORD want, int ms) {
    SERVICE_STATUS st;
    for (int t = 0; t < ms; t += 200) {
        if (!QueryServiceStatus(s, &st)) return false;
        if (st.dwCurrentState == want) return true;
        Sleep(200);
    }
    return false;
}

static void KillProcessesByName(const wchar_t* const* names, size_t n) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe = { sizeof(pe) };
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        for (size_t i = 0; i < n; i++) if (_wcsicmp(pe.szExeFile, names[i]) == 0) {
            HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
            if (h) { TerminateProcess(h, 0); CloseHandle(h); }
        }
    }
    CloseHandle(snap);
}

static int CmdInstall() {
    std::wstring dir = InstallDir(), dst = InstalledExe(), src = ExePath();
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm) return 2;
    SC_HANDLE s = OpenServiceW(scm, SVC_NAME, SERVICE_ALL_ACCESS);
    if (s) { SERVICE_STATUS st; ControlService(s, SERVICE_CONTROL_STOP, &st); WaitServiceState(s, SERVICE_STOPPED, 8000); }
    CreateDirectoryW(dir.c_str(), NULL);
    if (!SamePath(src, dst)) {
        bool copied = false;
        for (int i = 0; i < 20 && !(copied = CopyFileW(src.c_str(), dst.c_str(), FALSE) != 0); i++) Sleep(250);
        if (!copied) { if (s) CloseServiceHandle(s); CloseServiceHandle(scm); return 3; }
    }
    std::wstring bin = L"\"" + dst + L"\" --service";
    if (!s) s = CreateServiceW(scm, SVC_NAME, SVC_DISPLAY, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                               SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, bin.c_str(), NULL, NULL, NULL, NULL, NULL);
    else ChangeServiceConfigW(s, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE, bin.c_str(),
                              NULL, NULL, NULL, NULL, NULL, SVC_DISPLAY);
    if (!s) { CloseServiceHandle(scm); return 4; }
    SERVICE_DESCRIPTIONW d = { (LPWSTR)L"Turns the ScreenPad on at boot and controls its backlight for ScreenPad Controller." };
    ChangeServiceConfig2W(s, SERVICE_CONFIG_DESCRIPTION, &d);
    SERVICE_FAILURE_ACTIONSW fa = {}; SC_ACTION act[2] = { { SC_ACTION_RESTART, 2000 }, { SC_ACTION_RESTART, 5000 } };
    fa.dwResetPeriod = 86400; fa.cActions = 2; fa.lpsaActions = act;
    ChangeServiceConfig2W(s, SERVICE_CONFIG_FAILURE_ACTIONS, &fa);
    StartServiceW(s, 0, NULL);
    WaitServiceState(s, SERVICE_RUNNING, 8000);
    CloseServiceHandle(s); CloseServiceHandle(scm);
    return 0;
}

static int CmdUninstall() {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm) return 2;
    SC_HANDLE s = OpenServiceW(scm, SVC_NAME, SERVICE_ALL_ACCESS);
    if (s) {
        SERVICE_STATUS st; ControlService(s, SERVICE_CONTROL_STOP, &st); WaitServiceState(s, SERVICE_STOPPED, 8000);
        DeleteService(s); CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, HKLM_KEY);
    return 0;
}

static int CmdAsus(bool enable) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!scm) return 2;
    for (auto name : ASUS_SERVICES) {
        SC_HANDLE s = OpenServiceW(scm, name, SERVICE_ALL_ACCESS);
        if (!s) continue;
        ChangeServiceConfigW(s, SERVICE_NO_CHANGE, enable ? SERVICE_AUTO_START : SERVICE_DISABLED, SERVICE_NO_CHANGE,
                             NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        SERVICE_STATUS st;
        if (enable) StartServiceW(s, 0, NULL);
        else { ControlService(s, SERVICE_CONTROL_STOP, &st); WaitServiceState(s, SERVICE_STOPPED, 6000); }
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    if (!enable) KillProcessesByName(ASUS_PROCESSES, _countof(ASUS_PROCESSES));
    return 0;
}

static bool AsusServicesEnabled() {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return false;
    bool enabled = false;
    for (auto name : ASUS_SERVICES) {
        SC_HANDLE s = OpenServiceW(scm, name, SERVICE_QUERY_CONFIG);
        if (!s) continue;
        BYTE buf[8192]; DWORD need = 0;
        auto qc = (QUERY_SERVICE_CONFIGW*)buf;
        if (QueryServiceConfigW(s, qc, sizeof(buf), &need) && qc->dwStartType != SERVICE_DISABLED) enabled = true;
        CloseServiceHandle(s);
    }
    CloseServiceHandle(scm);
    return enabled;
}

static DWORD RunElevated(const std::wstring& args, HWND owner) {
    std::wstring exe = ExePath();
    std::wstring dir = exe.substr(0, exe.find_last_of(L'\\'));
    SHELLEXECUTEINFOW se = { sizeof(se) };
    se.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    se.hwnd = owner; se.lpVerb = L"runas"; se.lpFile = exe.c_str(); se.lpParameters = args.c_str();
    se.lpDirectory = dir.c_str(); se.nShow = SW_HIDE;
    if (!ShellExecuteExW(&se) || !se.hProcess) return 0xFFFFFFFF;
    WaitForSingleObject(se.hProcess, 60000);
    DWORD code = 1; GetExitCodeProcess(se.hProcess, &code); CloseHandle(se.hProcess);
    return code;
}

// ============================================================================ settings (ini)
struct Config {
    int brightness = 100;          // en %
    bool dark = true;
    bool batterySaver = true;
    bool autostart = true;
    int side = 1;                  // 0 = gauche, 1 = droite
    int autoHide = 10;             // en secondes, 0 = jamais
    int launchSize = 1;            // 0 = 1/3, 1 = moitié, 2 = full
    std::wstring items = L"bright,move,swap,desktop,mic";
    std::vector<std::wstring> apps;
    std::wstring wallpaper;
} g_cfg;
static std::wstring g_ini;

static int IniInt(const wchar_t* sec, const wchar_t* key, int def) { return GetPrivateProfileIntW(sec, key, def, g_ini.c_str()); }
static std::wstring IniStr(const wchar_t* sec, const wchar_t* key, const wchar_t* def) {
    wchar_t b[2048]; GetPrivateProfileStringW(sec, key, def, b, _countof(b), g_ini.c_str()); return b;
}
static void IniSet(const wchar_t* sec, const wchar_t* key, const std::wstring& v) { WritePrivateProfileStringW(sec, key, v.c_str(), g_ini.c_str()); }
static void IniSetInt(const wchar_t* sec, const wchar_t* key, int v) { IniSet(sec, key, std::to_wstring(v)); }

// le settings.ini a une copie de backup (settings.ini.bak). si au démarrage le fichier est vide,
// cassé ou absent, on reprend le .bak au lieu de tout remettre par défaut (même idée que AIO Lite)
static bool IniLooksValid(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) || fa.nFileSizeLow < 10) return false;
    wchar_t b[16]; return GetPrivateProfileStringW(L"Display", L"Brightness", L"", b, _countof(b), path.c_str()) > 0;
}
static void BackupConfig() { CopyFileW(g_ini.c_str(), (g_ini + L".bak").c_str(), FALSE); }

static void LoadConfig() {
    PWSTR ad = nullptr; SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, NULL, &ad);
    std::wstring dir = std::wstring(ad) + L"\\ScreenPadController"; CoTaskMemFree(ad);
    CreateDirectoryW(dir.c_str(), NULL);
    g_ini = dir + L"\\settings.ini";
    g_logPath = dir + L"\\log.txt";
    std::wstring bak = g_ini + L".bak";
    if (!IniLooksValid(g_ini) && IniLooksValid(bak)) {
        CopyFileW(bak.c_str(), g_ini.c_str(), FALSE);
        Log(L"settings.ini missing or damaged, restored from settings.ini.bak");
    }
    g_cfg.brightness = std::max(5, std::min(100, IniInt(L"Display", L"Brightness", 100)));
    g_cfg.dark = IniInt(L"Display", L"Dark", 1) != 0;
    g_cfg.batterySaver = IniInt(L"Display", L"BatterySaver", 1) != 0;
    g_cfg.wallpaper = IniStr(L"Display", L"Wallpaper", L"");
    g_cfg.autostart = IniInt(L"App", L"Autostart", 1) != 0;
    g_langSetting = std::max(0, std::min(2, IniInt(L"App", L"Language", 0)));
    g_cfg.side = IniInt(L"ControlCenter", L"Side", 1) ? 1 : 0;
    g_cfg.autoHide = IniInt(L"ControlCenter", L"AutoHide", 10);
    g_cfg.items = IniStr(L"ControlCenter", L"Items", L"bright,move,swap,desktop,mic");
    g_cfg.launchSize = std::max(0, std::min(2, IniInt(L"Window", L"LaunchSize", 1)));
    g_cfg.apps.clear();
    int n = IniInt(L"Launcher", L"Count", 0);
    for (int i = 0; i < n; i++) { auto p = IniStr(L"Launcher", (L"App" + std::to_wstring(i)).c_str(), L""); if (!p.empty()) g_cfg.apps.push_back(p); }
    ResolveLang();
}

static void SaveConfig() {
    IniSetInt(L"Display", L"Brightness", g_cfg.brightness);
    IniSetInt(L"Display", L"Dark", g_cfg.dark);
    IniSetInt(L"Display", L"BatterySaver", g_cfg.batterySaver);
    IniSet(L"Display", L"Wallpaper", g_cfg.wallpaper);
    IniSetInt(L"App", L"Autostart", g_cfg.autostart);
    IniSetInt(L"App", L"Language", g_langSetting);
    IniSetInt(L"ControlCenter", L"Side", g_cfg.side);
    IniSetInt(L"ControlCenter", L"AutoHide", g_cfg.autoHide);
    IniSet(L"ControlCenter", L"Items", g_cfg.items);
    IniSetInt(L"Window", L"LaunchSize", g_cfg.launchSize);
    WritePrivateProfileSectionW(L"Launcher", L"\0", g_ini.c_str());
    IniSetInt(L"Launcher", L"Count", (int)g_cfg.apps.size());
    for (size_t i = 0; i < g_cfg.apps.size(); i++) IniSet(L"Launcher", (L"App" + std::to_wstring(i)).c_str(), g_cfg.apps[i]);
    if (IniLooksValid(g_ini)) BackupConfig();
    else Log(L"warning: settings.ini could not be written (%s)", g_ini.c_str());
}

static const wchar_t* STARTUP_LNK_NAME = L"ScreenPad Controller.lnk";
static const wchar_t* APPROVED_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\";

// autostart = un raccourci dans le dossier Startup (comme ça il apparait dans Task Manager > Startup apps)
// + l'état "enabled" (02) / "disabled" (03) dans StartupApproved\StartupFolder.
// sur mon win11 les entrées sans cet état se lancent juste pas au boot, j'ai mis du temps à capter
static void ApplyAutostart() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {   // on vire l'ancienne entrée Run (utilisée avant, plus maintenant)
        RegDeleteValueW(k, RUN_VALUE); RegCloseKey(k);
    }
    if (RegOpenKeyExW(HKEY_CURRENT_USER, (std::wstring(APPROVED_KEY) + L"Run").c_str(), 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
        RegDeleteValueW(k, RUN_VALUE); RegCloseKey(k);
    }
    PWSTR dir = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Startup, 0, NULL, &dir))) return;
    std::wstring lnk = std::wstring(dir) + L"\\" + STARTUP_LNK_NAME;
    CoTaskMemFree(dir);
    if (g_cfg.autostart) {
        // toujours lancer la copie installée (Program Files) si elle existe, même si là on tourne depuis le dossier build
        std::wstring exe = GetFileAttributesW(InstalledExe().c_str()) != INVALID_FILE_ATTRIBUTES ? InstalledExe() : ExePath();
        std::wstring wd = exe.substr(0, exe.find_last_of(L'\\'));
        IShellLinkW* sl = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) {
            sl->SetPath(exe.c_str());
            sl->SetWorkingDirectory(wd.c_str());
            sl->SetDescription(APP_NAME);
            sl->SetIconLocation(exe.c_str(), 0);
            IPersistFile* pf = nullptr;
            if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf)))) { pf->Save(lnk.c_str(), TRUE); pf->Release(); }
            sl->Release();
        }
    } else DeleteFileW(lnk.c_str());
    HKEY a;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, (std::wstring(APPROVED_KEY) + L"StartupFolder").c_str(),
                        0, NULL, 0, KEY_SET_VALUE, NULL, &a, NULL) == ERROR_SUCCESS) {
        BYTE state[12] = { (BYTE)(g_cfg.autostart ? 2 : 3) };
        RegSetValueExW(a, STARTUP_LNK_NAME, 0, REG_BINARY, state, sizeof(state));
        RegCloseKey(a);
    }
}

// ============================================================================ items du Control Center
enum ItemId { I_BRIGHT, I_MOVE, I_SWAP, I_DESKTOP, I_MIC, I_KBD, I_MOUSE, I_SNIP, I_CLIP, I_PRTSC, I_G1, I_G2, I_G3, I_G4, I_ORG, I_COUNT };
struct ItemDef { const wchar_t* key; const wchar_t* nameEn; const wchar_t* nameFr; const wchar_t* descEn; const wchar_t* descFr; wchar_t glyph; };
static const ItemDef ITEMS[I_COUNT] = {
    { L"bright",  L"Brightness",        L"Luminosité",       L"ScreenPad brightness",                     L"Régler la luminosité du ScreenPad",              0xE706 },
    { L"move",    L"App Navigator",     L"App Navigator",    L"Send the active window to the other screen", L"Envoyer la fenêtre active sur l'autre écran",  0xE8A7 },
    { L"swap",    L"Task Swap",         L"Task Swap",        L"Swap the windows of both screens",         L"Échanger les fenêtres des deux écrans",          0xE8AB },
    { L"desktop", L"ScreenPad desktop", L"Bureau ScreenPad", L"Minimize / restore the ScreenPad windows",  L"Réduire / restaurer les fenêtres du ScreenPad",  0xE80F },
    { L"mic",     L"Microphone",        L"Microphone",       L"Mute / unmute the microphone",             L"Couper / réactiver le micro",                    0xE720 },
    { L"kbd",     L"Keyboard Lock",     L"Keyboard Lock",    L"Lock the keyboard (Ctrl+Alt+K unlocks)",   L"Bloquer le clavier (Ctrl+Alt+K débloque)",       0xE765 },
    { L"mouse",   L"Mouse Locker",      L"Mouse Locker",     L"Keep the mouse on the main screen",        L"Garder la souris sur l'écran principal",         0xE962 },
    { L"snip",    L"Snipping Tool",     L"Capture d'écran",  L"Capture part of the screen",               L"Capture d'une zone de l'écran",                  0xE924 },
    { L"clip",    L"Clipboard",         L"Presse-papiers",   L"Clipboard history",                        L"Historique du presse-papiers",                   0xE77F },
    { L"prtsc",   L"Print Screen",      L"Impr. écran",      L"Copy the whole screen",                    L"Copier tout l'écran",                            0xE7F4 },
    { L"g1",      L"Task Group 1",      L"Task Group 1",     L"Restore window group 1",                   L"Restaurer le groupe de fenêtres 1",              0xE7C4 },
    { L"g2",      L"Task Group 2",      L"Task Group 2",     L"Restore window group 2",                   L"Restaurer le groupe de fenêtres 2",              0xE7C4 },
    { L"g3",      L"Task Group 3",      L"Task Group 3",     L"Restore window group 3",                   L"Restaurer le groupe de fenêtres 3",              0xE7C4 },
    { L"g4",      L"Task Group 4",      L"Task Group 4",     L"Restore window group 4",                   L"Restaurer le groupe de fenêtres 4",              0xE7C4 },
    { L"org",     L"Organizer",         L"Organizer",        L"Snap the active window on the ScreenPad",  L"Caler la fenêtre active sur le ScreenPad",       0xE8F1 },
};
static const wchar_t* ItemName(int i) { return T(ITEMS[i].nameEn, ITEMS[i].nameFr); }
static const wchar_t* ItemDesc(int i) { return T(ITEMS[i].descEn, ITEMS[i].descFr); }

static std::vector<int> ItemList() {
    std::vector<int> r; size_t a = 0;
    std::wstring s = g_cfg.items + L",";
    for (size_t b; (b = s.find(L',', a)) != std::wstring::npos; a = b + 1) {
        std::wstring k = s.substr(a, b - a);
        for (int i = 0; i < I_COUNT; i++) if (k == ITEMS[i].key && std::find(r.begin(), r.end(), i) == r.end()) r.push_back(i);
    }
    return r;
}
static void SetItemList(const std::vector<int>& v) {
    std::wstring s; for (int i : v) { if (!s.empty()) s += L","; s += ITEMS[i].key; }
    g_cfg.items = s;
}

// ============================================================================ écrans
struct Mon { HMONITOR h = 0; RECT rc = {}, work = {}; std::wstring dev; bool primary = false; };
static Mon g_pad, g_main;
static bool g_havePad = false;
static float g_s = 1.f;
static int S(float v) { return (int)lroundf(v * g_s); }
static float SF(float v) { return v * g_s; }

static BOOL CALLBACK MonEnum(HMONITOR h, HDC, LPRECT, LPARAM p) {
    auto v = (std::vector<Mon>*)p;
    MONITORINFOEXW mi = {}; mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(h, &mi)) {
        Mon m; m.h = h; m.rc = mi.rcMonitor; m.work = mi.rcWork; m.dev = mi.szDevice; m.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
        v->push_back(m);
    }
    return TRUE;
}
// TODO: tester sur d'autres laptops Duo, j'ai que le GX550LXS sous la main
static void FindMonitors() {
    std::vector<Mon> v; EnumDisplayMonitors(NULL, NULL, MonEnum, (LPARAM)&v);
    bool had = g_havePad;
    g_havePad = false; double best = 0;
    for (auto& m : v) if (m.primary) g_main = m;
    for (auto& m : v) {
        if (m.primary) continue;
        double w = m.rc.right - m.rc.left, h = m.rc.bottom - m.rc.top, ar = w / std::max(1.0, h);
        if (ar >= 2.5 && ar > best) { best = ar; g_pad = m; g_havePad = true; }   // le ScreenPad Plus c'est l'écran hyper large (ratio > 2.5), pas trouvé mieux pour le détecter
    }
    if (!g_havePad) g_pad = g_main;
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(g_pad.h, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    g_s = dx / 96.f;
    if (had != g_havePad || !had)
        Log(L"ScreenPad %s (%s %ldx%ld, dpi %u)", g_havePad ? L"found" : L"not found", g_pad.dev.c_str(),
            g_pad.rc.right - g_pad.rc.left, g_pad.rc.bottom - g_pad.rc.top, dx);
}
static bool OnPad(HWND h) { return g_havePad && MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) == g_pad.h; }

// ============================================================================ luminosité
static bool g_hw = false;               // true si le helper répond sur le pipe
static bool g_gammaDimmed = false;
static ULONGLONG g_hwRetry = 0;

static bool BatterySaverOn() {
    SYSTEM_POWER_STATUS st; return GetSystemPowerStatus(&st) && (st.SystemStatusFlag & 1);
}
static bool SetGamma(float f) {
    if (g_pad.dev.empty()) return false;
    HDC dc = CreateDCW(L"DISPLAY", g_pad.dev.c_str(), NULL, NULL);
    if (!dc) return false;
    bool ok = false;
    for (; f <= 1.0001f && !ok; f += 0.05f) {           // windows refuse les ramps trop sombres, donc on remonte de 5% jusqu'à ce que ça passe
        WORD ramp[3][256];
        for (int i = 0; i < 256; i++) { WORD v = (WORD)std::min(65535.f, i * 257.f * std::min(1.f, f)); ramp[0][i] = ramp[1][i] = ramp[2][i] = v; }
        ok = SetDeviceGammaRamp(dc, ramp) != 0;
    }
    DeleteDC(dc);
    return ok;
}
static int EffectiveBrightness() {
    int p = g_cfg.brightness;
    if (g_cfg.batterySaver && BatterySaverOn()) p = p * 6 / 10;
    return std::max(3, p);
}
static void ProbeHelper() {
    bool was = g_hw;
    std::string r; g_hw = PipeCmd("?", &r) && r == "OK";
    g_hwRetry = GetTickCount64();
    if (g_hw != was) Log(L"helper service %s", g_hw ? L"connected" : L"not available (gamma mode)");
}
static void ApplyBrightness() {
    // l'utilisateur a éteint le ScreenPad (raccourci / G-Helper / interrupteur) : on ne réécrit pas la luminosité par-dessus
    if (RegGetDw(HKEY_LOCAL_MACHINE, HKLM_KEY, L"UserOff", 0) == 1) return;
    int p = EffectiveBrightness();
    if (g_hw) {
        char cmd[16]; sprintf_s(cmd, "B %d", (int)lround(p * 255.0 / 100.0));
        std::string r;
        if (PipeCmd(cmd, &r) && r == "OK") {
            if (g_gammaDimmed) { SetGamma(1.f); g_gammaDimmed = false; }
            return;
        }
        Log(L"helper did not accept the brightness command (%S)", r.c_str());
        g_hw = false;
    }
    SetGamma(p / 100.f);
    g_gammaDimmed = p < 100;
}

// ============================================================================ micro
static std::vector<IAudioEndpointVolume*> CaptureVolumes() {
    std::vector<IAudioEndpointVolume*> r;
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) return r;
    IMMDeviceCollection* col = nullptr;
    if (SUCCEEDED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col))) {
        UINT n = 0; col->GetCount(&n);
        for (UINT i = 0; i < n; i++) {
            IMMDevice* d = nullptr;
            if (SUCCEEDED(col->Item(i, &d))) {
                IAudioEndpointVolume* v = nullptr;
                if (SUCCEEDED(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, NULL, (void**)&v))) r.push_back(v);
                d->Release();
            }
        }
        col->Release();
    }
    en->Release();
    return r;
}
static bool MicMuted() {
    auto v = CaptureVolumes(); bool any = !v.empty(), muted = true;
    for (auto p : v) { BOOL m = FALSE; p->GetMute(&m); if (!m) muted = false; p->Release(); }
    return any && muted;
}
static void SetMicMuted(bool m) {
    for (auto p : CaptureVolumes()) { p->SetMute(m, NULL); p->Release(); }
}

// ============================================================================ gestion des fenêtres
static HWND g_bar, g_panel, g_dot;

static bool IsAppWindow(HWND h) {
    if (!IsWindowVisible(h) || h == g_bar || h == g_panel || h == g_dot) return false;
    if (GetWindow(h, GW_OWNER)) return false;
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return false;
    if (GetWindowTextLengthW(h) == 0) return false;
    int cloaked = 0; DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (cloaked) return false;
    wchar_t cls[64] = {}; GetClassNameW(h, cls, 64);
    static const wchar_t* skip[] = { L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"Windows.UI.Core.CoreWindow" };
    for (auto s : skip) if (!wcscmp(cls, s)) return false;
    return true;
}
static std::vector<HWND> AppWindows() {
    std::vector<HWND> v;
    EnumWindows([](HWND h, LPARAM p) -> BOOL { if (IsAppWindow(h)) ((std::vector<HWND>*)p)->push_back(h); return TRUE; }, (LPARAM)&v);
    return v;
}
static void MoveToMon(HWND h, const Mon& from, const Mon& to) {
    if (IsIconic(h)) return;
    bool mx = IsZoomed(h) != 0;
    if (mx) ShowWindow(h, SW_RESTORE);
    RECT r; GetWindowRect(h, &r);
    RECT f = from.work, t = to.work;
    double sx = double(t.right - t.left) / std::max(1L, f.right - f.left);
    double sy = double(t.bottom - t.top) / std::max(1L, f.bottom - f.top);
    int w = std::min<int>(t.right - t.left, (int)((r.right - r.left) * sx));
    int hh = std::min<int>(t.bottom - t.top, (int)((r.bottom - r.top) * sy));
    int x = t.left + (int)((r.left - f.left) * sx), y = t.top + (int)((r.top - f.top) * sy);
    x = std::max<int>(t.left, std::min<int>(x, t.right - w));
    y = std::max<int>(t.top, std::min<int>(y, t.bottom - hh));
    SetWindowPos(h, NULL, x, y, w, hh, SWP_NOZORDER | SWP_NOACTIVATE);
    if (mx) ShowWindow(h, SW_MAXIMIZE);
}
static void PlaceOnPad(HWND h, int mode) {
    if (!g_havePad) return;
    RECT t = g_pad.work;
    if (IsZoomed(h) || IsIconic(h)) ShowWindow(h, SW_RESTORE);
    int W = t.right - t.left, H = t.bottom - t.top;
    int w = mode == 0 ? W / 3 : mode == 1 ? W / 2 : W;
    SetWindowPos(h, NULL, t.left, t.top, w, H, SWP_NOZORDER | SWP_NOACTIVATE);
    if (mode == 2) ShowWindow(h, SW_MAXIMIZE);
}
static void ActionMove() {
    HWND h = GetForegroundWindow();
    if (!h || !IsAppWindow(h) || !g_havePad) return;
    if (OnPad(h)) MoveToMon(h, g_pad, g_main); else MoveToMon(h, g_main, g_pad);
}
static void ActionSwap() {
    if (!g_havePad) return;
    std::vector<HWND> onPad, onMain;
    for (HWND h : AppWindows()) {
        if (IsIconic(h)) continue;
        HMONITOR m = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
        if (m == g_pad.h) onPad.push_back(h); else if (m == g_main.h) onMain.push_back(h);
    }
    for (HWND h : onMain) MoveToMon(h, g_main, g_pad);
    for (HWND h : onPad) MoveToMon(h, g_pad, g_main);
}
static std::vector<HWND> g_padMinimized;
static void ActionDesktop() {
    if (!g_padMinimized.empty()) {
        for (HWND h : g_padMinimized) if (IsWindow(h)) ShowWindow(h, SW_RESTORE);
        g_padMinimized.clear(); return;
    }
    for (HWND h : AppWindows()) if (OnPad(h) && !IsIconic(h)) { ShowWindow(h, SW_MINIMIZE); g_padMinimized.push_back(h); }
}
static void SendKeys(std::vector<WORD> keys) {
    std::vector<INPUT> in;
    for (WORD k : keys) { INPUT i = {}; i.type = INPUT_KEYBOARD; i.ki.wVk = k; in.push_back(i); }
    for (auto it = keys.rbegin(); it != keys.rend(); ++it) { INPUT i = {}; i.type = INPUT_KEYBOARD; i.ki.wVk = *it; i.ki.dwFlags = KEYEVENTF_KEYUP; in.push_back(i); }
    SendInput((UINT)in.size(), in.data(), sizeof(INPUT));
}

// keyboard lock (hook clavier low level, Ctrl+Alt+K passe quand même pour débloquer)
static HHOOK g_kbHook;
static bool g_kbdLocked = false;
static LRESULT CALLBACK KbProc(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION && g_kbdLocked) {
        auto k = (KBDLLHOOKSTRUCT*)l;
        DWORD vk = k->vkCode;
        bool mod = vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
        if (mod) return CallNextHookEx(NULL, code, w, l);
        if (vk == 'K' && (w == WM_KEYDOWN || w == WM_SYSKEYDOWN) && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_MENU) & 0x8000)) {
            PostMessageW(g_bar, WM_APP_UNLOCKKB, 0, 0);
        }
        return 1;
    }
    return CallNextHookEx(NULL, code, w, l);
}
static void SetKbdLock(bool on) {
    g_kbdLocked = on;
    if (on && !g_kbHook) g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, KbProc, GetModuleHandleW(NULL), 0);
    if (!on && g_kbHook) { UnhookWindowsHookEx(g_kbHook); g_kbHook = NULL; }
}

// mouse locker : ClipCursor sur l'écran principal, à refaire en boucle car windows le reset tout seul
static bool g_mouseLocked = false;
static void SetMouseLock(bool on) {
    g_mouseLocked = on;
    if (on) { ClipCursor(&g_main.rc); SetTimer(g_bar, T_CLIP, 200, NULL); }
    else { KillTimer(g_bar, T_CLIP); ClipCursor(NULL); }
}

// task groups : on garde l'exe + la position de chaque fenêtre dans l'ini
static std::wstring ProcPath(HWND h) {
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return L"";
    wchar_t b[MAX_PATH]; DWORD n = MAX_PATH; std::wstring r;
    if (QueryFullProcessImageNameW(p, 0, b, &n)) r = b;
    CloseHandle(p); return r;
}
static int GroupCount(int g) { return IniInt((L"Group" + std::to_wstring(g)).c_str(), L"Count", 0); }
static void GroupCapture(int g) {
    std::wstring sec = L"Group" + std::to_wstring(g);
    WritePrivateProfileSectionW(sec.c_str(), L"\0", g_ini.c_str());
    int n = 0;
    for (HWND h : AppWindows()) {
        if (IsIconic(h)) continue;
        std::wstring exe = ProcPath(h);
        if (exe.empty()) continue;
        RECT r; GetWindowRect(h, &r);
        IniSet(sec.c_str(), (L"W" + std::to_wstring(n)).c_str(),
               Fmt(L"%d|%d|%d|%d|%d|%s", r.left, r.top, r.right - r.left, r.bottom - r.top, IsZoomed(h) ? 1 : 0, exe.c_str()));
        n++;
    }
    IniSetInt(sec.c_str(), L"Count", n);
}
static void GroupClear(int g) { WritePrivateProfileSectionW((L"Group" + std::to_wstring(g)).c_str(), L"\0", g_ini.c_str()); }
static void GroupRestore(int g) {
    std::wstring sec = L"Group" + std::to_wstring(g);
    int n = GroupCount(g);
    std::vector<HWND> wins = AppWindows(), used;
    for (int i = 0; i < n; i++) {
        std::wstring line = IniStr(sec.c_str(), (L"W" + std::to_wstring(i)).c_str(), L"");
        int x, y, w, h, mx; wchar_t exe[MAX_PATH] = {};
        if (swscanf_s(line.c_str(), L"%d|%d|%d|%d|%d|%259[^\n]", &x, &y, &w, &h, &mx, exe, (unsigned)_countof(exe)) != 6) continue;
        HWND found = NULL;
        for (HWND hw : wins) if (std::find(used.begin(), used.end(), hw) == used.end() && SamePath(ProcPath(hw), exe)) { found = hw; break; }
        if (!found) { ShellExecuteW(NULL, L"open", exe, NULL, NULL, SW_SHOWNORMAL); continue; }
        used.push_back(found);
        if (IsIconic(found) || IsZoomed(found)) ShowWindow(found, SW_RESTORE);
        SetWindowPos(found, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        if (mx) ShowWindow(found, SW_MAXIMIZE);
    }
}

// launcher (apps épinglées)
static HWND g_launchBefore;
static ULONGLONG g_launchStart;
static void LaunchApp(const std::wstring& path) {
    g_launchBefore = GetForegroundWindow();
    SHELLEXECUTEINFOW se = { sizeof(se) };
    se.fMask = SEE_MASK_FLAG_NO_UI; se.lpFile = path.c_str(); se.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&se)) { g_launchStart = GetTickCount64(); SetTimer(g_bar, T_LAUNCH, 150, NULL); }
}
static std::map<std::wstring, Bitmap*> g_iconCache;
static Bitmap* AppIcon(const std::wstring& path) {
    auto it = g_iconCache.find(path);
    if (it != g_iconCache.end()) return it->second;
    Bitmap* bmp = nullptr;
    SHFILEINFOW sfi = {};
    if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX)) {
        IImageList* il = nullptr;
        if (SUCCEEDED(SHGetImageList(SHIL_JUMBO, IID_IImageList, (void**)&il))) {
            HICON hi = NULL;
            if (SUCCEEDED(il->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &hi)) && hi) {
                ICONINFO ii = {};
                if (GetIconInfo(hi, &ii)) {
                    BITMAP bm = {}; GetObject(ii.hbmColor, sizeof(bm), &bm);
                    int w = bm.bmWidth, h = bm.bmHeight;
                    std::vector<DWORD> px(w * h);
                    BITMAPINFO bi = {}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB };
                    HDC dc = GetDC(NULL);
                    GetDIBits(dc, ii.hbmColor, 0, h, px.data(), &bi, DIB_RGB_COLORS);
                    ReleaseDC(NULL, dc);
                    // Bitmap::FromHICON perd la transparence, donc on lit les pixels à la main
                    bool alpha = false; for (DWORD p : px) if (p >> 24) { alpha = true; break; }
                    if (!alpha) for (auto& p : px) p |= 0xFF000000;
                    Bitmap tmp(w, h, w * 4, PixelFormat32bppARGB, (BYTE*)px.data());
                    bmp = tmp.Clone(0, 0, w, h, PixelFormat32bppARGB);
                    DeleteObject(ii.hbmColor); DeleteObject(ii.hbmMask);
                }
                DestroyIcon(hi);
            }
            il->Release();
        }
    }
    g_iconCache[path] = bmp;
    return bmp;
}
static std::wstring AppName(const std::wstring& path) {
    std::wstring n = PathFindFileNameW(path.c_str());
    size_t d = n.find_last_of(L'.'); if (d != std::wstring::npos) n = n.substr(0, d);
    return n;
}

// wallpaper du ScreenPad (IDesktopWallpaper, ça marche écran par écran)
static bool SetPadWallpaper(const std::wstring& path) {
    IDesktopWallpaper* dw = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(DesktopWallpaper), NULL, CLSCTX_ALL, IID_PPV_ARGS(&dw)))) return false;
    UINT n = 0; dw->GetMonitorDevicePathCount(&n);
    bool ok = false;
    for (UINT i = 0; i < n; i++) {
        LPWSTR id = nullptr;
        if (SUCCEEDED(dw->GetMonitorDevicePathAt(i, &id)) && id) {
            RECT r;
            if (SUCCEEDED(dw->GetMonitorRECT(id, &r)) && r.left == g_pad.rc.left && r.top == g_pad.rc.top)
                ok = SUCCEEDED(dw->SetWallpaper(id, path.c_str()));
            CoTaskMemFree(id);
        }
    }
    dw->Release();
    return ok;
}

// résolution / Hz du ScreenPad
struct Mode { DWORD w, h, hz; };
static std::vector<Mode> PadModes() {
    std::vector<Mode> v;
    DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
    for (DWORD i = 0; EnumDisplaySettingsExW(g_pad.dev.c_str(), i, &dm, 0); i++) {
        if (dm.dmBitsPerPel != 32) continue;
        Mode m = { dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency };
        if (std::none_of(v.begin(), v.end(), [&](const Mode& o) { return o.w == m.w && o.h == m.h && o.hz == m.hz; })) v.push_back(m);
    }
    std::sort(v.begin(), v.end(), [](const Mode& a, const Mode& b) { return a.w != b.w ? a.w > b.w : a.h != b.h ? a.h > b.h : a.hz > b.hz; });
    return v;
}
static Mode CurrentPadMode() {
    DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
    EnumDisplaySettingsW(g_pad.dev.c_str(), ENUM_CURRENT_SETTINGS, &dm);
    return { dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency };
}
static bool g_modal = false;
static void ApplyMode(const Mode& m) {
    Mode old = CurrentPadMode();
    auto set = [](const Mode& x) {
        DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
        dm.dmPelsWidth = x.w; dm.dmPelsHeight = x.h; dm.dmDisplayFrequency = x.hz; dm.dmBitsPerPel = 32;
        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL;
        return ChangeDisplaySettingsExW(g_pad.dev.c_str(), &dm, NULL, CDS_UPDATEREGISTRY, NULL) == DISP_CHANGE_SUCCESSFUL;
    };
    if (!set(m)) { MessageBoxW(g_bar, T(L"This mode could not be applied.", L"Ce mode n'a pas pu être appliqué."), APP_NAME, MB_ICONWARNING | MB_TOPMOST); return; }
    typedef int(WINAPI * MBT)(HWND, LPCWSTR, LPCWSTR, UINT, WORD, DWORD);
    auto mbt = (MBT)GetProcAddress(GetModuleHandleW(L"user32.dll"), "MessageBoxTimeoutW");
    const wchar_t* q = T(L"Keep these display settings?\nGoing back to the previous settings in 15 seconds.",
                         L"Conserver ces paramètres d'affichage ?\nRetour automatique aux anciens paramètres dans 15 secondes.");
    g_modal = true;
    int r = mbt ? mbt(NULL, q, APP_NAME, MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND, 0, 15000)
                : MessageBoxW(NULL, q, APP_NAME, MB_YESNO | MB_TOPMOST);
    g_modal = false;
    if (r != IDYES) set(old);
}

// ============================================================================ dessin (GDI+)
struct Theme { Color bg, bar, card, text, sub, line, hover; };
static Theme TH() {
    if (g_cfg.dark) return { Color(255, 22, 22, 25), Color(255, 15, 15, 17), Color(255, 36, 36, 40), Color(255, 244, 244, 246),
                             Color(255, 146, 146, 152), Color(255, 46, 46, 52), Color(255, 42, 42, 48) };
    return { Color(255, 247, 247, 249), Color(255, 233, 233, 237), Color(255, 255, 255, 255), Color(255, 22, 22, 26),
             Color(255, 104, 104, 112), Color(255, 216, 216, 222), Color(255, 220, 220, 228) };
}
static const Color ACC(255, 224, 20, 74);
static const Color WHITE(255, 255, 255, 255);
static const wchar_t* g_iconFont = L"Segoe Fluent Icons";

static void RoundPath(GraphicsPath& p, const RectF& r, float rad) {
    float d = std::min(rad * 2, std::min(r.Width, r.Height));
    if (d <= 0.5f) { p.AddRectangle(r); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90); p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90); p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}
static void FillRound(Graphics& g, const Color& c, const RectF& r, float rad) {
    GraphicsPath p; RoundPath(p, r, rad); SolidBrush b(c); g.FillPath(&b, &p);
}
static void Txt(Graphics& g, const std::wstring& s, const RectF& r, float px, const Color& c, int style = FontStyleRegular,
                StringAlignment h = StringAlignmentNear, bool icon = false, bool wrap = false) {
    FontFamily ff(icon ? g_iconFont : L"Segoe UI");
    Font f(&ff, px, style, UnitPixel);
    StringFormat sf; sf.SetAlignment(h);
    sf.SetLineAlignment(wrap ? StringAlignmentNear : StringAlignmentCenter);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);
    if (!wrap) sf.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush b(c);
    g.DrawString(s.c_str(), -1, &f, r, &sf, &b);
}
static std::wstring G(wchar_t c) { return std::wstring(1, c); }

template <class F> static void PaintBuffered(HWND h, F draw) {
    PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
    RECT rc; GetClientRect(h, &rc);
    int w = std::max(1L, rc.right), hh = std::max(1L, rc.bottom);
    HDC mdc = CreateCompatibleDC(dc);
    HBITMAP bm = CreateCompatibleBitmap(dc, w, hh);
    HGDIOBJ old = SelectObject(mdc, bm);
    {
        Graphics g(mdc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        draw(g, (float)w, (float)hh);
    }
    BitBlt(dc, 0, 0, w, hh, mdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old); DeleteObject(bm); DeleteDC(mdc);
    EndPaint(h, &ps);
}

// ============================================================================ état de l'UI
enum Page { PG_NONE, PG_BRIGHT, PG_LAUNCH, PG_SETTINGS, PG_RES, PG_ITEMS, PG_GROUPS, PG_ABOUT, PG_ORG };
static Page g_page = PG_NONE;
static bool g_barShown = true;
static bool g_micMuted = false;
static bool g_asusEnabled = true;
static ULONGLONG g_lastAct;
static int g_barHover = -100;
static const float BAR_W = 60, CELL = 54, PANEL_W = 360;

struct Hit { RectF r; int kind; std::function<void()> fn; std::function<void()> alt; };   // kind 0 = tap, 1 = slider
static std::vector<Hit> g_hits;
static float g_scroll = 0, g_contentH = 0, g_viewH = 0;
static RectF g_sliderTrack; static int g_sliderMin = 5;
static bool g_sliding = false, g_dragScroll = false;
static POINT g_down; static float g_scrollStart; static int g_pressHit = -1;

static void Activity() { g_lastAct = GetTickCount64(); }
static void Redraw() { if (g_bar) InvalidateRect(g_bar, NULL, FALSE); if (g_panel) InvalidateRect(g_panel, NULL, FALSE); }

static RECT PadArea() { return g_havePad ? g_pad.work : g_main.work; }
static void UpdateDot();
static void LayoutWindows() {
    RECT r = PadArea(); int H = r.bottom - r.top;
    int bw = S(BAR_W), pw = S(PANEL_W);
    int bx = g_cfg.side ? r.right - bw : r.left;
    SetWindowPos(g_bar, HWND_TOPMOST, bx, r.top, bw, H, SWP_NOACTIVATE);
    int px = g_cfg.side ? bx - pw : bx + bw;
    SetWindowPos(g_panel, HWND_TOPMOST, px, r.top, pw, H, SWP_NOACTIVATE);
    UpdateDot();
    Redraw();
}
static void ClosePanel() { g_page = PG_NONE; ShowWindow(g_panel, SW_HIDE); Redraw(); }
static void OpenPage(Page p) {
    g_page = p; g_scroll = 0;
    SetWindowPos(g_panel, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    Redraw();
}
static void TogglePage(Page p) { if (g_page == p) ClosePanel(); else OpenPage(p); }
static void ShowBar() {
    g_barShown = true; Activity();
    ShowWindow(g_dot, SW_HIDE);
    SetWindowPos(g_bar, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    Redraw();
}
static void HideBar() {
    ClosePanel(); g_barShown = false;
    ShowWindow(g_bar, SW_HIDE);
    SetWindowPos(g_dot, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// ---------------------------------------------------------------- le petit trait rouge quand la barre est cachée
static void UpdateDot() {
    RECT r = PadArea(); int H = r.bottom - r.top;
    int w = S(14), h = S(84);
    int x = g_cfg.side ? r.right - w : r.left, y = r.top + (H - h) / 2;
    HDC sdc = GetDC(NULL); HDC mdc = CreateCompatibleDC(sdc);
    BITMAPINFO bi = {}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP bm = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old = SelectObject(mdc, bm);
    {
        Bitmap b(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        Graphics g(&b);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.Clear(Color(1, 0, 0, 0));                                     // alpha 1 = invisible mais cliquable (à 0 les clics passent à travers)
        float pw = SF(4.5f), ph = h - SF(24);
        RectF pill(g_cfg.side ? w - pw - SF(3) : SF(3), (h - ph) / 2, pw, ph);
        FillRound(g, Color(150, 224, 20, 74), pill, pw / 2);
    }
    POINT pt = { x, y }, src = { 0, 0 }; SIZE sz = { w, h };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_dot, sdc, &pt, &sz, mdc, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mdc, old); DeleteObject(bm); DeleteDC(mdc); ReleaseDC(NULL, sdc);
}

// ---------------------------------------------------------------- la barre
static int MaxBarItems() {
    RECT r = PadArea(); float H = (r.bottom - r.top) / g_s;
    return std::max(1, (int)((H - 2 * CELL - 34) / CELL));
}
static bool ItemActive(int id) {
    switch (id) {
    case I_BRIGHT: return g_page == PG_BRIGHT;
    case I_DESKTOP: return !g_padMinimized.empty();
    case I_MIC: return g_micMuted;
    case I_KBD: return g_kbdLocked;
    case I_MOUSE: return g_mouseLocked;
    }
    return false;
}
static int BarHit(int ypx) {
    RECT r = PadArea(); float H = (float)(r.bottom - r.top), y = (float)ypx;
    auto v = ItemList(); int n = std::min<int>((int)v.size(), MaxBarItems());
    for (int i = 0; i < n; i++) if (y >= SF(10 + i * CELL) && y < SF(10 + (i + 1) * CELL)) return i;
    if (y >= H - SF(2 * CELL + 12) && y < H - SF(CELL + 12)) return -2;
    if (y >= H - SF(CELL + 12) && y < H - SF(12)) return -3;
    return -100;
}
static void DrawBar(Graphics& g, float W, float H) {
    Theme t = TH(); g.Clear(t.bar);
    auto v = ItemList(); int n = std::min<int>((int)v.size(), MaxBarItems());
    for (int i = 0; i < n; i++) {
        int id = v[i];
        RectF cell(SF(7), SF(10 + i * CELL) + SF(2), W - SF(14), SF(CELL - 4));
        bool act = ItemActive(id);
        if (act) FillRound(g, ACC, cell, SF(12));
        else if (g_barHover == i) FillRound(g, t.hover, cell, SF(12));
        wchar_t glyph = ITEMS[id].glyph;
        if (id == I_KBD && g_kbdLocked) glyph = 0xE72E;
        Txt(g, G(glyph), cell, SF(21), act ? WHITE : t.text, FontStyleRegular, StringAlignmentCenter, true);
        if (id >= I_G1 && id <= I_G4) Txt(g, std::to_wstring(id - I_G1 + 1), RectF(cell.X + cell.Width - SF(16), cell.Y + cell.Height - SF(18), SF(14), SF(14)), SF(10), act ? WHITE : t.sub, FontStyleBold);
        if (id == I_MIC && g_micMuted) {
            Pen p(WHITE, SF(2)); float cx = cell.X + cell.Width / 2, cy = cell.Y + cell.Height / 2;
            g.DrawLine(&p, cx - SF(11), cy - SF(11), cx + SF(11), cy + SF(11));
        }
    }
    float z = H - SF(2 * CELL + 24);
    SolidBrush lineB(t.line); g.FillRectangle(&lineB, SF(10), z - SF(1), W - SF(20), std::max(1.f, SF(1)));
    LinearGradientBrush lg(PointF(0, z), PointF(W, H), t.bar, g_cfg.dark ? Color(255, 110, 12, 40) : Color(255, 248, 196, 212));
    g.FillRectangle(&lg, 0.f, z, W, H - z);
    struct { int hit; wchar_t glyph; Page pg; } bottom[2] = { { -2, 0xF0E2, PG_LAUNCH }, { -3, 0xE713, PG_SETTINGS } };
    for (int i = 0; i < 2; i++) {
        RectF cell(SF(7), H - SF((2 - i) * CELL + 12) + SF(2), W - SF(14), SF(CELL - 4));
        bool open = g_page == bottom[i].pg || (bottom[i].pg == PG_SETTINGS && g_page >= PG_SETTINGS);
        if (open) FillRound(g, Color(90, 255, 255, 255), cell, SF(12));
        else if (g_barHover == bottom[i].hit) FillRound(g, Color(40, 255, 255, 255), cell, SF(12));
        Txt(g, G(bottom[i].glyph), cell, SF(21), g_cfg.dark ? WHITE : t.text, FontStyleRegular, StringAlignmentCenter, true);
    }
}
static void RunItem(int id) {
    switch (id) {
    case I_BRIGHT: TogglePage(PG_BRIGHT); break;
    case I_MOVE: ActionMove(); break;
    case I_SWAP: ActionSwap(); break;
    case I_DESKTOP: ActionDesktop(); break;
    case I_MIC: SetMicMuted(!g_micMuted); g_micMuted = MicMuted(); break;
    case I_KBD: SetKbdLock(!g_kbdLocked); break;
    case I_MOUSE: SetMouseLock(!g_mouseLocked); break;
    case I_SNIP: ShellExecuteW(NULL, L"open", L"ms-screenclip:", NULL, NULL, SW_SHOWNORMAL); break;
    case I_CLIP: SendKeys({ VK_LWIN, 'V' }); break;
    case I_PRTSC: SendKeys({ VK_SNAPSHOT }); break;
    case I_ORG: TogglePage(PG_ORG); break;
    default:
        if (id >= I_G1 && id <= I_G4) { int g = id - I_G1 + 1; if (GroupCount(g)) GroupRestore(g); else OpenPage(PG_GROUPS); }
    }
    Redraw();
}

// ---------------------------------------------------------------- briques du panneau (row, toggle, segmented...)
struct Ctx { Graphics& g; float y, W, pad, top, bottom; Theme t; };
static void AddHit(Ctx& c, RectF r, std::function<void()> fn, int kind = 0, std::function<void()> alt = nullptr) {
    if (r.Y + r.Height < c.top || r.Y > c.bottom) return;
    float y0 = std::max(r.Y, c.top), y1 = std::min(r.Y + r.Height, c.bottom);
    g_hits.push_back({ RectF(r.X, y0, r.Width, y1 - y0), kind, fn, alt });
}
static void Section(Ctx& c, const wchar_t* label) {
    c.y += SF(14);
    Txt(c.g, label, RectF(c.pad, c.y, c.W - 2 * c.pad, SF(20)), SF(12), ACC, FontStyleBold);
    c.y += SF(24);
}
enum { V_TEXT, V_ON, V_OFF, V_NEXT, V_NONE };
static void Row(Ctx& c, const std::wstring& title, const std::wstring& sub, int vk, const std::wstring& value = L"",
                std::function<void()> fn = nullptr, std::function<void()> alt = nullptr) {
    float h = sub.empty() ? SF(46) : SF(60);
    float right = c.W - c.pad, vw = 0;
    if (vk == V_ON || vk == V_OFF) {
        vw = SF(46); RectF tg(right - vw, c.y + (h - SF(26)) / 2, vw, SF(26));
        bool on = vk == V_ON;
        FillRound(c.g, on ? ACC : c.t.line, tg, SF(13));
        float k = SF(20); RectF knob(on ? tg.X + tg.Width - k - SF(3) : tg.X + SF(3), tg.Y + SF(3), k, k);
        FillRound(c.g, WHITE, knob, k / 2);
    } else if (vk == V_NEXT || vk == V_TEXT) {
        if (vk == V_NEXT) { vw = SF(16); Txt(c.g, G(0xE76C), RectF(right - vw, c.y, vw, h), SF(11), c.t.sub, FontStyleRegular, StringAlignmentCenter, true); }
        if (!value.empty()) {
            float tw = SF(130); Txt(c.g, value, RectF(right - vw - tw - SF(4), c.y, tw, h), SF(13), c.t.sub, FontStyleRegular, StringAlignmentFar);
            vw += tw + SF(4);
        }
    }
    float tw = c.W - 2 * c.pad - vw - SF(8);
    if (sub.empty()) Txt(c.g, title, RectF(c.pad, c.y, tw, h), SF(15), c.t.text);
    else {
        Txt(c.g, title, RectF(c.pad, c.y + SF(9), tw, SF(22)), SF(15), c.t.text);
        Txt(c.g, sub, RectF(c.pad, c.y + SF(31), tw, SF(20)), SF(12), c.t.sub);
    }
    SolidBrush lb(c.t.line); c.g.FillRectangle(&lb, c.pad, c.y + h, c.W - 2 * c.pad, std::max(1.f, SF(1)));
    if (fn) AddHit(c, RectF(0, c.y, c.W, h), fn, 0, alt);
    c.y += h + SF(1);
}
static void Segmented(Ctx& c, const std::wstring& title, const std::vector<std::wstring>& opts, int sel, std::function<void(int)> fn) {
    if (!title.empty()) { Txt(c.g, title, RectF(c.pad, c.y + SF(6), c.W - 2 * c.pad, SF(24)), SF(15), c.t.text); c.y += SF(34); }
    float w = c.W - 2 * c.pad; RectF box(c.pad, c.y, w, SF(36));
    FillRound(c.g, c.t.card, box, SF(10));
    float sw = w / opts.size();
    for (size_t i = 0; i < opts.size(); i++) {
        RectF sr(c.pad + i * sw + SF(3), c.y + SF(3), sw - SF(6), SF(30));
        if ((int)i == sel) FillRound(c.g, ACC, sr, SF(8));
        Txt(c.g, opts[i], sr, SF(12.5f), (int)i == sel ? WHITE : c.t.text, FontStyleRegular, StringAlignmentCenter);
        int idx = (int)i; AddHit(c, sr, [fn, idx] { fn(idx); });
    }
    c.y += SF(36) + SF(14);
}
static void Button(Ctx& c, RectF r, const std::wstring& label, bool primary, std::function<void()> fn) {
    FillRound(c.g, primary ? ACC : c.t.card, r, SF(9));
    Txt(c.g, label, r, SF(12.5f), primary ? WHITE : c.t.text, FontStyleRegular, StringAlignmentCenter);
    AddHit(c, r, fn);
}
static void Note(Ctx& c, const std::wstring& s, float h = 40) {
    Txt(c.g, s, RectF(c.pad, c.y, c.W - 2 * c.pad, SF(h)), SF(12), c.t.sub, FontStyleRegular, StringAlignmentNear, false, true);
    c.y += SF(h);
}

// ---------------------------------------------------------------- les pages du panneau
static std::wstring ModeText(const Mode& m) { return Fmt(L"%u × %u · %u Hz", m.w, m.h, m.hz); }
static void ToggleAsus();
static void RunSetup(const wchar_t* args);
static void QuitApp();

static void PageBrightness(Ctx& c) {
    c.y += SF(4);
    g_sliderMin = g_hw ? 5 : 50;                 // en mode gamma on descend pas sous ~50%, cf SetGamma
    if (g_cfg.brightness < g_sliderMin) g_cfg.brightness = g_sliderMin;
    Txt(c.g, std::to_wstring(g_cfg.brightness) + L" %", RectF(c.pad, c.y, c.W - 2 * c.pad, SF(54)), SF(40), c.t.text, FontStyleBold, StringAlignmentCenter);
    c.y += SF(64);
    float tw = c.W - 2 * c.pad - SF(80);
    RectF track(c.pad + SF(40), c.y + SF(16), tw, SF(8));
    Txt(c.g, G(0xE706), RectF(c.pad, c.y, SF(24), SF(40)), SF(14), c.t.sub, FontStyleRegular, StringAlignmentCenter, true);
    Txt(c.g, G(0xE706), RectF(c.W - c.pad - SF(24), c.y, SF(24), SF(40)), SF(20), c.t.text, FontStyleRegular, StringAlignmentCenter, true);
    float f = std::max(0.f, (g_cfg.brightness - g_sliderMin) / float(100 - g_sliderMin));
    FillRound(c.g, c.t.line, track, SF(4));
    FillRound(c.g, ACC, RectF(track.X, track.Y, std::max(SF(8), track.Width * f), track.Height), SF(4));
    float k = SF(26); RectF knob(track.X + track.Width * f - k / 2, track.Y + track.Height / 2 - k / 2, k, k);
    FillRound(c.g, WHITE, knob, k / 2);
    Pen kp(ACC, SF(3)); GraphicsPath kpath; RoundPath(kpath, knob, k / 2); c.g.DrawPath(&kp, &kpath);
    g_sliderTrack = track;
    AddHit(c, RectF(track.X - SF(14), c.y - SF(4), track.Width + SF(28), SF(48)), nullptr, 1);
    c.y += SF(56);
    Segmented(c, L"", { L"25 %", L"50 %", L"75 %", L"100 %" }, -1, [](int i) {
        g_cfg.brightness = (i + 1) * 25; PipeCmd("P 1"); ApplyBrightness(); SaveConfig(); Redraw(); });
    Row(c, L"ScreenPad Plus battery saver", T(L"Lower the brightness in battery saver mode", L"Baisse la luminosité en mode économiseur"),
        g_cfg.batterySaver ? V_ON : V_OFF, L"",
        [] { g_cfg.batterySaver = !g_cfg.batterySaver; SaveConfig(); ApplyBrightness(); Redraw(); });
    c.y += SF(8);
    Note(c, g_hw ? T(L"Hardware backlight (ScreenPad Helper service running).", L"Rétroéclairage matériel (service ScreenPad Helper actif).")
                 : T(L"Software mode (50 to 100 %). Install the helper in Settings › System to drive the real backlight down to 5 %.",
                     L"Mode logiciel (50 à 100 %). Installe le service dans Settings › Système pour piloter le vrai rétroéclairage jusqu'à 5 %."), 48);
}

static void PageLauncher(Ctx& c) {
    c.y += SF(14);
    int cols = 3; float gap = SF(10), cw = (c.W - 2 * c.pad - gap * (cols - 1)) / cols, chh = SF(96);
    size_t n = g_cfg.apps.size();
    for (size_t i = 0; i <= n; i++) {
        int col = (int)(i % cols), row = (int)(i / cols);
        RectF cell(c.pad + col * (cw + gap), c.y + row * (chh + gap), cw, chh);
        FillRound(c.g, c.t.card, cell, SF(12));
        if (i < n) {
            const std::wstring path = g_cfg.apps[i];
            Bitmap* ic = AppIcon(path);
            float is = SF(40);
            if (ic) c.g.DrawImage(ic, RectF(cell.X + (cw - is) / 2, cell.Y + SF(14), is, is));
            Txt(c.g, AppName(path), RectF(cell.X + SF(6), cell.Y + SF(60), cw - SF(12), SF(26)), SF(12), c.t.text, FontStyleRegular, StringAlignmentCenter);
            AddHit(c, cell, [path] { LaunchApp(path); }, 0, [i] {
                std::wstring q = Fmt(T(L"Remove \"%s\" from the Launcher?", L"Retirer « %s » du Launcher ?"), AppName(g_cfg.apps[i]).c_str());
                if (MessageBoxW(g_bar, q.c_str(), APP_NAME, MB_YESNO | MB_TOPMOST) == IDYES) {
                    g_cfg.apps.erase(g_cfg.apps.begin() + i); SaveConfig(); Redraw();
                } });
        } else {
            Txt(c.g, G(0xE710), RectF(cell.X, cell.Y + SF(10), cw, SF(48)), SF(22), c.t.sub, FontStyleRegular, StringAlignmentCenter, true);
            Txt(c.g, T(L"Add", L"Ajouter"), RectF(cell.X, cell.Y + SF(60), cw, SF(26)), SF(12), c.t.sub, FontStyleRegular, StringAlignmentCenter);
            AddHit(c, cell, [] {
                wchar_t file[MAX_PATH] = {};
                OPENFILENAMEW of = { sizeof(of) };
                of.hwndOwner = g_bar; of.lpstrFile = file; of.nMaxFile = MAX_PATH;
                of.lpstrFilter = g_fr ? L"Applications et raccourcis\0*.exe;*.lnk;*.url;*.bat\0Tous les fichiers\0*.*\0"
                                      : L"Apps and shortcuts\0*.exe;*.lnk;*.url;*.bat\0All files\0*.*\0";
                of.Flags = OFN_FILEMUSTEXIST | OFN_NODEREFERENCELINKS;
                g_modal = true; BOOL ok = GetOpenFileNameW(&of); g_modal = false; Activity();
                if (ok) { g_cfg.apps.push_back(file); SaveConfig(); }
                Redraw();
            });
        }
    }
    c.y += ((n + cols) / cols) * (chh + gap) + SF(6);
    Segmented(c, T(L"Size of opened windows", L"Taille des fenêtres ouvertes"),
              { T(L"One-third", L"Un tiers"), T(L"Half", L"Moitié"), T(L"Full", L"Plein") }, g_cfg.launchSize,
              [](int i) { g_cfg.launchSize = i; SaveConfig(); Redraw(); });
    Note(c, T(L"Tap an app to open it on the ScreenPad. Long press (or right click) to remove it.",
              L"Touche une app pour l'ouvrir sur le ScreenPad. Appui long (ou clic droit) pour la retirer."), 40);
}

static void PickWallpaper() {
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW of = { sizeof(of) };
    of.hwndOwner = g_bar; of.lpstrFile = file; of.nMaxFile = MAX_PATH;
    of.lpstrFilter = L"Images\0*.jpg;*.jpeg;*.png;*.bmp\0";
    of.Flags = OFN_FILEMUSTEXIST;
    g_modal = true; BOOL ok = GetOpenFileNameW(&of); g_modal = false; Activity();
    if (ok) {
        if (SetPadWallpaper(file)) { g_cfg.wallpaper = file; SaveConfig(); }
        else MessageBoxW(g_bar, T(L"Could not set this wallpaper on the ScreenPad.", L"Impossible d'appliquer ce fond d'écran au ScreenPad."),
                         APP_NAME, MB_ICONWARNING | MB_TOPMOST);
    }
    Redraw();
}

static void PageSettings(Ctx& c) {
    Section(c, L"SCREENPAD PLUS DISPLAY");
    Row(c, T(L"Brightness", L"Luminosité"), L"", V_NEXT, std::to_wstring(g_cfg.brightness) + L" %", [] { OpenPage(PG_BRIGHT); });
    Row(c, T(L"Background", L"Fond d'écran"),
        g_cfg.wallpaper.empty() ? T(L"Windows wallpaper", L"Fond de Windows") : std::wstring(PathFindFileNameW(g_cfg.wallpaper.c_str())),
        V_TEXT, T(L"Browse…", L"Parcourir…"), PickWallpaper);
    Segmented(c, T(L"Theme", L"Thème"), { T(L"Dark", L"Sombre"), T(L"Light", L"Clair") }, g_cfg.dark ? 0 : 1,
              [](int i) { g_cfg.dark = i == 0; SaveConfig(); UpdateDot(); Redraw(); });
    Row(c, T(L"Resolution", L"Résolution"), L"", V_NEXT,
        g_havePad ? ModeText(CurrentPadMode()) : T(L"No ScreenPad", L"ScreenPad absent"), [] { OpenPage(PG_RES); });

    Section(c, L"CONTROL CENTER");
    Row(c, T(L"Customize Control Center", L"Personnaliser le Control Center"),
        Fmt(T(L"%d items shown", L"%d éléments affichés"), (int)ItemList().size()), V_NEXT, L"", [] { OpenPage(PG_ITEMS); });
    Segmented(c, T(L"Position", L"Position"), { T(L"Left", L"Gauche"), T(L"Right", L"Droite") }, g_cfg.side,
              [](int i) { g_cfg.side = i; SaveConfig(); LayoutWindows(); });
    int ah = g_cfg.autoHide == 0 ? 0 : g_cfg.autoHide <= 5 ? 1 : g_cfg.autoHide <= 10 ? 2 : 3;
    Segmented(c, T(L"Auto-hide", L"Masquer automatiquement"), { T(L"Never", L"Jamais"), L"5 s", L"10 s", L"30 s" }, ah,
              [](int i) { static const int v[] = { 0, 5, 10, 30 }; g_cfg.autoHide = v[i]; SaveConfig(); Redraw(); });

    Section(c, L"WINDOW CONTROL");
    Segmented(c, T(L"Default app size (Launcher)", L"Taille par défaut (Launcher)"),
              { T(L"One-third", L"Un tiers"), T(L"Half", L"Moitié"), T(L"Full", L"Plein") }, g_cfg.launchSize,
              [](int i) { g_cfg.launchSize = i; SaveConfig(); Redraw(); });
    Row(c, L"Task Groups", T(L"Capture and restore 4 window groups", L"Capturer et restaurer 4 groupes de fenêtres"), V_NEXT, L"",
        [] { OpenPage(PG_GROUPS); });

    Section(c, T(L"POWER", L"ÉNERGIE"));
    Row(c, L"ScreenPad Plus battery saver", T(L"Lower the brightness in battery saver mode", L"Baisse la luminosité en mode économiseur"),
        g_cfg.batterySaver ? V_ON : V_OFF, L"",
        [] { g_cfg.batterySaver = !g_cfg.batterySaver; SaveConfig(); ApplyBrightness(); Redraw(); });

    Section(c, T(L"SYSTEM", L"SYSTÈME"));
    // interrupteur de l'écran : éteint = reste éteint (le flag UserOff est dans HKLM, géré par le service)
    bool padOn = RegGetDw(HKEY_LOCAL_MACHINE, HKLM_KEY, L"UserOff", 0) != 1;
    Row(c, T(L"ScreenPad on", L"ScreenPad allumé"),
        T(L"Off stays off after restart or wake", L"Éteint = reste éteint après redémarrage ou veille"),
        padOn ? V_ON : V_OFF, L"",
        [padOn] { PipeCmd(padOn ? "P 0" : "P 1"); Log(L"ScreenPad power set by user: %s", padOn ? L"off" : L"on"); Redraw(); });
    Row(c, T(L"Hardware backlight", L"Rétroéclairage matériel"),
        g_hw ? T(L"ScreenPad Helper service running", L"Service ScreenPad Helper actif")
             : T(L"Helper not installed (admin, once)", L"Service non installé (droits admin, une fois)"),
        g_hw ? V_TEXT : V_NEXT, g_hw ? T(L"On", L"Actif") : T(L"Install", L"Installer"),
        g_hw ? std::function<void()>() : std::function<void()>([] { RunSetup(L"--install"); }));
    Row(c, T(L"Start with Windows", L"Démarrer avec Windows"), L"", g_cfg.autostart ? V_ON : V_OFF, L"",
        [] { g_cfg.autostart = !g_cfg.autostart; SaveConfig(); ApplyAutostart(); Redraw(); });
    Row(c, L"ASUS ScreenXpert",
        g_asusEnabled ? T(L"ASUS services running (can block the ScreenPad)", L"Services ASUS actifs (peuvent bloquer le ScreenPad)")
                      : T(L"ASUS services turned off", L"Services ASUS désactivés"),
        V_TEXT, g_asusEnabled ? T(L"Turn off", L"Désactiver") : T(L"Turn back on", L"Réactiver"), ToggleAsus);
    Segmented(c, T(L"Language", L"Langue"), { L"Auto", L"English", L"Français" }, g_langSetting,
              [](int i) { g_langSetting = i; ResolveLang(); SaveConfig(); Redraw(); });
    Row(c, T(L"About", L"À propos"), L"", V_NEXT, Fmt(L"Version %s", APP_VER), [] { OpenPage(PG_ABOUT); });
    c.y += SF(10);
}

static void PageResolution(Ctx& c) {
    if (!g_havePad) { Note(c, T(L"The ScreenPad was not found.", L"Le ScreenPad n'est pas détecté."), 30); return; }
    Mode cur = CurrentPadMode();
    Section(c, T(L"SCREENPAD MODES", L"MODES DU SCREENPAD"));
    for (const Mode& m : PadModes()) {
        bool isCur = m.w == cur.w && m.h == cur.h && m.hz == cur.hz;
        Row(c, ModeText(m), L"", isCur ? V_TEXT : V_NONE, isCur ? T(L"Current", L"Actuel") : L"",
            isCur ? std::function<void()>() : std::function<void()>([m] { ApplyMode(m); Redraw(); }));
    }
    c.y += SF(8);
    Note(c, T(L"After a change you have 15 seconds to confirm, otherwise the previous mode comes back.",
              L"Après un changement, tu as 15 secondes pour confirmer, sinon l'ancien mode revient."), 40);
}

static void PageItems(Ctx& c) {
    auto list = ItemList();
    Section(c, T(L"SHOWN IN THE BAR", L"AFFICHÉS DANS LA BARRE"));
    for (size_t k = 0; k < list.size(); k++) {
        int id = list[k];
        Row(c, ItemName(id), ItemDesc(id), V_ON, L"", [id] {
            auto v = ItemList(); if (v.size() <= 1) return;
            v.erase(std::remove(v.begin(), v.end(), id), v.end()); SetItemList(v); SaveConfig(); Redraw(); });
        if (k > 0) {
            RectF up(c.W - c.pad - SF(46) - SF(44), c.y - SF(61) + SF(14), SF(34), SF(34));
            FillRound(c.g, c.t.card, up, SF(8));
            Txt(c.g, G(0xE70E), up, SF(12), c.t.text, FontStyleRegular, StringAlignmentCenter, true);
            AddHit(c, up, [id] { auto v = ItemList(); auto it = std::find(v.begin(), v.end(), id);
                if (it != v.end() && it != v.begin()) { std::iter_swap(it, it - 1); SetItemList(v); SaveConfig(); Redraw(); } });
        }
    }
    Section(c, T(L"AVAILABLE", L"DISPONIBLES"));
    for (int id = 0; id < I_COUNT; id++) {
        if (std::find(list.begin(), list.end(), id) != list.end()) continue;
        Row(c, ItemName(id), ItemDesc(id), V_OFF, L"", [id] { auto v = ItemList(); v.push_back(id); SetItemList(v); SaveConfig(); Redraw(); });
    }
    c.y += SF(6);
    Note(c, Fmt(T(L"The bar shows up to %d items. The arrow moves an item up.",
                  L"La barre affiche jusqu'à %d éléments. La flèche fait monter un élément."), MaxBarItems()), 40);
}

static void PageGroups(Ctx& c) {
    Note(c, T(L"Arrange your windows on both screens, then \"Capture\". \"Restore\" puts them back (and relaunches closed apps).",
              L"Place tes fenêtres sur les deux écrans, puis « Capturer ». « Restaurer » les remet en place (et relance les apps fermées)."), 56);
    for (int g = 1; g <= 4; g++) {
        int n = GroupCount(g);
        Txt(c.g, Fmt(L"Task Group %d", g), RectF(c.pad, c.y + SF(6), c.W - 2 * c.pad, SF(24)), SF(15), c.t.text);
        Txt(c.g, n ? Fmt(T(L"%d windows", L"%d fenêtres"), n) : T(L"Empty", L"Vide"),
            RectF(c.pad, c.y + SF(6), c.W - 2 * c.pad, SF(24)), SF(12), c.t.sub, FontStyleRegular, StringAlignmentFar);
        c.y += SF(36);
        float bw = (c.W - 2 * c.pad - SF(16)) / 3;
        Button(c, RectF(c.pad, c.y, bw, SF(34)), T(L"Capture", L"Capturer"), true, [g] { GroupCapture(g); Redraw(); });
        Button(c, RectF(c.pad + bw + SF(8), c.y, bw, SF(34)), T(L"Restore", L"Restaurer"), false, [g] { GroupRestore(g); });
        Button(c, RectF(c.pad + 2 * (bw + SF(8)), c.y, bw, SF(34)), T(L"Clear", L"Vider"), false, [g] { GroupClear(g); Redraw(); });
        c.y += SF(34) + SF(18);
    }
    Note(c, T(L"Add \"Task Group 1-4\" in Customize Control Center to launch them from the bar.",
              L"Ajoute « Task Group 1-4 » dans Personnaliser le Control Center pour les lancer depuis la barre."), 40);
}

static void PageAbout(Ctx& c) {
    Row(c, APP_NAME, T(L"Lightweight replacement for ASUS ScreenXpert", L"Remplacement léger d'ASUS ScreenXpert"), V_TEXT, Fmt(L"v%s", APP_VER));
    Row(c, L"ScreenPad", g_havePad ? g_pad.dev : T(L"Not found", L"Non détecté"), V_TEXT,
        g_havePad ? Fmt(L"%ld × %ld", g_pad.rc.right - g_pad.rc.left, g_pad.rc.bottom - g_pad.rc.top) : L"");
    Row(c, T(L"Brightness", L"Luminosité"), g_hw ? T(L"Hardware backlight", L"Rétroéclairage matériel") : T(L"Software gamma", L"Gamma logiciel"), V_NONE);
    Section(c, T(L"SHORTCUTS", L"RACCOURCIS"));
    Row(c, T(L"Show / hide the bar", L"Afficher / masquer la barre"), L"", V_TEXT, L"Ctrl+Alt+S");
    Row(c, L"Mouse Locker", L"", V_TEXT, L"Ctrl+Alt+M");
    Row(c, T(L"Unlock the keyboard", L"Débloquer le clavier"), L"", V_TEXT, L"Ctrl+Alt+K");
    c.y += SF(16);
    Button(c, RectF(c.pad, c.y, c.W - 2 * c.pad, SF(40)), T(L"Quit ScreenPad Controller", L"Quitter ScreenPad Controller"), true, QuitApp);
    c.y += SF(56);
}

// ---------------------------------------------------------------- organizer : caler la fenêtre active sur une "tranche" du ScreenPad
// x / w = fractions de la largeur de l'écran ScreenPad (0..1)
struct Layout { const wchar_t* en; const wchar_t* fr; float x, w; };
static const Layout LAYOUTS[] = {
    { L"Left 1/3",  L"Gauche 1/3",  0.f,        1.f / 3 },
    { L"Left 1/2",  L"Gauche 1/2",  0.f,        0.5f },
    { L"Left 2/3",  L"Gauche 2/3",  0.f,        2.f / 3 },
    { L"Right 1/3", L"Droite 1/3",  2.f / 3,    1.f / 3 },
    { L"Right 1/2", L"Droite 1/2",  0.5f,       0.5f },
    { L"Right 2/3", L"Droite 2/3",  1.f / 3,    2.f / 3 },
    { L"Full",      L"Plein",       0.f,        1.f },
};

// caler la fenêtre active sur le ScreenPad : si elle est sur l'écran principal, on la ramène d'abord
static void SnapForeground(float x, float w) {
    HWND h = GetForegroundWindow();
    if (!h || !IsAppWindow(h) || !g_havePad) return;
    if (!OnPad(h)) MoveToMon(h, g_main, g_pad);
    if (IsZoomed(h) || IsIconic(h)) ShowWindow(h, SW_RESTORE);
    RECT t = g_pad.work;
    int W = t.right - t.left, H = t.bottom - t.top;
    SetWindowPos(h, NULL, t.left + (int)lroundf(x * W), t.top, (int)lroundf(w * W), H, SWP_NOZORDER | SWP_NOACTIVATE);
}

// ---------------------------------------------------------------- action menu : cadre qui apparait quand tu glisses une fenêtre
// zones en fractions de la zone de travail du ScreenPad. x/y/w/h = la case dessinée, snapX/snapW = où la fenêtre se cale
struct Zone { float x, y, w, h, snapX, snapW; const wchar_t* en; const wchar_t* fr; };
static const Zone ZONES[] = {
    { 0.f,        0.f, 1.f / 3, 0.6f, 0.f,        1.f / 3, L"Left 1/3",  L"Gauche 1/3" },
    { 1.f / 3,    0.f, 1.f / 3, 0.6f, 1.f / 3,    1.f / 3, L"Center 1/3", L"Milieu 1/3" },
    { 2.f / 3,    0.f, 1.f / 3, 0.6f, 2.f / 3,    1.f / 3, L"Right 1/3", L"Droite 1/3" },
    { 0.f,        0.6f, 1.f / 3, 0.4f, 0.f,       0.5f,    L"Left 1/2",  L"Gauche 1/2" },
    { 1.f / 3,    0.6f, 1.f / 3, 0.4f, 0.f,       1.f,     L"Full",      L"Plein" },
    { 2.f / 3,    0.6f, 1.f / 3, 0.4f, 0.5f,      0.5f,    L"Right 1/2", L"Droite 1/2" },
};
static HWND g_zone = NULL;
static int g_zoneHover = -1;
static bool g_zoneShown = false;
static struct { bool down = false, active = false; HWND win = NULL; RECT start = {}; } g_drag;

static void DrawZones(Graphics& g, float W, float H, int hover) {
    g.Clear(Color(0, 0, 0, 0));
    for (int i = 0; i < (int)_countof(ZONES); i++) {
        const Zone& z = ZONES[i];
        RectF r(z.x * W + 6, z.y * H + 6, z.w * W - 12, z.h * H - 12);
        FillRound(g, i == hover ? Color(235, 224, 20, 74) : Color(170, 30, 30, 36), r, 16);
        Txt(g, T(z.en, z.fr), r, 22, WHITE, FontStyleBold, StringAlignmentCenter);
    }
}
static void ShowZones(bool on) {
    if (!g_zone) return;
    if (!on) { ShowWindow(g_zone, SW_HIDE); g_zoneShown = false; g_zoneHover = -1; return; }
    RECT t = g_pad.work;
    int W = t.right - t.left, H = t.bottom - t.top;
    HDC sdc = GetDC(NULL), mdc = CreateCompatibleDC(sdc);
    BITMAPINFO bi = {}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP bm = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old = SelectObject(mdc, bm);
    { Bitmap b(W, H, W * 4, PixelFormat32bppPARGB, (BYTE*)bits); Graphics g(&b); g.SetSmoothingMode(SmoothingModeAntiAlias); DrawZones(g, (float)W, (float)H, g_zoneHover); }
    POINT pt = { t.left, t.top }, src = { 0, 0 }; SIZE sz = { W, H };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 200, AC_SRC_ALPHA };
    SetWindowPos(g_zone, HWND_TOPMOST, t.left, t.top, W, H, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateLayeredWindow(g_zone, sdc, &pt, &sz, mdc, &src, 0, &bf, ULW_ALPHA);
    SelectObject(mdc, old); DeleteObject(bm); DeleteDC(mdc); ReleaseDC(NULL, sdc);
    g_zoneShown = true;
}
static int ZoneAt(POINT p) {
    RECT t = g_pad.work;
    if (!PtInRect(&t, p)) return -1;
    float fx = (p.x - t.left) / float(t.right - t.left), fy = (p.y - t.top) / float(t.bottom - t.top);
    for (int i = 0; i < (int)_countof(ZONES); i++) {
        const Zone& z = ZONES[i];
        if (fx >= z.x && fx < z.x + z.w && fy >= z.y && fy < z.y + z.h) return i;
    }
    return -1;
}
// appelé toutes les 40 ms : détecte un glisser de fenêtre (bouton gauche + fenêtre qui bouge)
static void DragTick() {
    if (!g_havePad) return;
    bool lb = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    POINT p; GetCursorPos(&p);
    if (lb && !g_drag.down) {
        HWND h = GetAncestor(WindowFromPoint(p), GA_ROOT);
        if (h && IsAppWindow(h)) { g_drag.down = true; g_drag.win = h; GetWindowRect(h, &g_drag.start); }
        return;
    }
    if (!lb) {
        if (g_drag.down && g_drag.active) {
            int z = g_zoneHover;
            ShowZones(false);
            if (z >= 0 && IsWindow(g_drag.win)) {
                const Zone& zo = ZONES[z];
                if (IsZoomed(g_drag.win) || IsIconic(g_drag.win)) ShowWindow(g_drag.win, SW_RESTORE);
                RECT t = g_pad.work;
                int W = t.right - t.left, H = t.bottom - t.top;
                SetWindowPos(g_drag.win, NULL, t.left + (int)lroundf(zo.snapX * W), t.top, (int)lroundf(zo.snapW * W), H, SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        g_drag = {};
        return;
    }
    // bouton tenu : la fenêtre a-t-elle bougé ? (sinon c'est juste un clic)
    if (g_drag.down && !g_drag.active && IsWindow(g_drag.win)) {
        RECT now; GetWindowRect(g_drag.win, &now);
        if (abs(now.left - g_drag.start.left) > 6 || abs(now.top - g_drag.start.top) > 6) { g_drag.active = true; ShowZones(true); }
    }
    if (g_drag.active) {
        int z = ZoneAt(p);
        if (z != g_zoneHover) { g_zoneHover = z; ShowZones(true); }
    }
}
static LRESULT CALLBACK ZoneProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}

static void PageOrganizer(Ctx& c) {
    Note(c, T(L"Tap a layout to snap the active window on the ScreenPad.",
              L"Touche une disposition pour caler la fenêtre active sur le ScreenPad."), 40);
    Section(c, T(L"LAYOUTS", L"DISPOSITIONS"));
    float cw = c.W - 2 * c.pad;
    for (const Layout& L : LAYOUTS) {
        RectF card(c.pad, c.y, cw, SF(64));
        FillRound(c.g, c.t.card, card, SF(10));
        Txt(c.g, T(L.en, L.fr), RectF(c.pad + SF(12), c.y + SF(6), cw - SF(24), SF(20)), SF(13), c.t.text);
        RectF prev(c.pad + SF(12), c.y + SF(30), cw - SF(24), SF(24));
        FillRound(c.g, c.t.line, prev, SF(4));
        FillRound(c.g, ACC, RectF(prev.X + prev.Width * L.x, prev.Y, prev.Width * L.w, prev.Height), SF(4));
        float x = L.x, w = L.w;
        AddHit(c, card, [x, w] { SnapForeground(x, w); Redraw(); });
        c.y += SF(64) + SF(8);
    }
}

static void DrawPanel(Graphics& g, float W, float H) {
    Theme t = TH(); g.Clear(t.bg); g_hits.clear();
    float hh = SF(60);
    std::wstring title; Page back = PG_NONE;
    switch (g_page) {
    case PG_BRIGHT: title = T(L"Brightness", L"Luminosité"); break;
    case PG_LAUNCH: title = L"Launcher"; break;
    case PG_SETTINGS: title = L"Settings"; break;
    case PG_RES: title = T(L"Resolution", L"Résolution"); back = PG_SETTINGS; break;
    case PG_ITEMS: title = L"Control Center"; back = PG_SETTINGS; break;
    case PG_GROUPS: title = L"Task Groups"; back = PG_SETTINGS; break;
    case PG_ABOUT: title = T(L"About", L"À propos"); back = PG_SETTINGS; break;
    case PG_ORG: title = L"Organizer"; break;
    default: return;
    }
    Ctx c{ g, hh - g_scroll, W, SF(20), hh, H, t };
    g.SetClip(RectF(0, hh, W, H - hh));
    switch (g_page) {
    case PG_BRIGHT: PageBrightness(c); break;
    case PG_LAUNCH: PageLauncher(c); break;
    case PG_SETTINGS: PageSettings(c); break;
    case PG_RES: PageResolution(c); break;
    case PG_ITEMS: PageItems(c); break;
    case PG_GROUPS: PageGroups(c); break;
    case PG_ABOUT: PageAbout(c); break;
    case PG_ORG: PageOrganizer(c); break;
    default: break;
    }
    g_contentH = c.y + g_scroll - hh; g_viewH = H - hh;
    g.ResetClip();
    // le header est dessiné en dernier pour que le contenu passe dessous quand on scroll
    SolidBrush hb(t.bg); g.FillRectangle(&hb, 0.f, 0.f, W, hh);
    Ctx hc{ g, 0, W, SF(20), 0, hh, t };
    float tx = SF(20);
    if (back != PG_NONE) {
        RectF br(SF(8), SF(10), SF(40), SF(40));
        Txt(g, G(0xE72B), br, SF(15), t.text, FontStyleRegular, StringAlignmentCenter, true);
        AddHit(hc, br, [back] { OpenPage(back); });
        tx = SF(50);
    }
    Txt(g, title, RectF(tx, 0, W - tx - SF(56), hh), SF(22), g_page == PG_SETTINGS ? ACC : t.text, FontStyleBold);
    RectF cr(W - SF(50), SF(10), SF(40), SF(40));
    Txt(g, G(0xE711), cr, SF(13), t.sub, FontStyleRegular, StringAlignmentCenter, true);
    AddHit(hc, cr, ClosePanel);
    SolidBrush lb(t.line); g.FillRectangle(&lb, 0.f, hh - 1, W, 1.f);
    // petite barre de scroll
    if (g_contentH > g_viewH + 1) {
        float th = std::max(SF(30), g_viewH * g_viewH / g_contentH);
        float ty = hh + (g_viewH - th) * (g_scroll / std::max(1.f, g_contentH - g_viewH));
        FillRound(g, Color(110, t.sub.GetR(), t.sub.GetG(), t.sub.GetB()), RectF(W - SF(5), ty, SF(3), th), SF(1.5f));
    }
}
static void ClampScroll() { g_scroll = std::max(0.f, std::min(g_scroll, g_contentH - g_viewH + SF(10))); if (g_contentH <= g_viewH) g_scroll = 0; }
static void SliderSet(int x) {
    float f = (x - g_sliderTrack.X) / std::max(1.f, g_sliderTrack.Width);
    f = std::max(0.f, std::min(1.f, f));
    g_cfg.brightness = g_sliderMin + (int)lroundf(f * (100 - g_sliderMin));
    SetTimer(g_bar, T_APPLY, 40, NULL);
    Redraw();
}

// ---------------------------------------------------------------- les actions qui ont besoin de l'admin
// args = --install (juste le helper) ou --setup (helper + couper ScreenXpert)
static void RunSetup(const wchar_t* args) {
    g_modal = true;
    DWORD r = RunElevated(args, g_bar);
    g_modal = false; Activity();
    Log(L"%s -> exit code %lu", args, r);
    if (r != 0) { MessageBoxW(g_bar, T(L"Setup cancelled or failed.", L"Installation annulée ou impossible."), APP_NAME, MB_ICONWARNING | MB_TOPMOST); return; }
    g_asusEnabled = AsusServicesEnabled();
    std::wstring inst = InstalledExe();
    if (!SamePath(inst, ExePath())) {           // on repart sur la copie installée (elle refait le raccourci Startup)
        ShellExecuteW(NULL, L"open", inst.c_str(), L"--relaunch", NULL, SW_SHOWNORMAL);
        QuitApp(); return;
    }
    for (int i = 0; i < 10 && !g_hw; i++) { Sleep(300); ProbeHelper(); }
    ApplyBrightness(); Redraw();
}
static void ToggleAsus() {
    g_modal = true;
    DWORD r = RunElevated(g_asusEnabled ? L"--asus off" : L"--asus on", g_bar);
    g_modal = false; Activity();
    if (r != 0) MessageBoxW(g_bar, T(L"Cancelled.", L"Opération annulée."), APP_NAME, MB_ICONWARNING | MB_TOPMOST);
    g_asusEnabled = AsusServicesEnabled();
    Log(L"ASUS ScreenXpert services now %s", g_asusEnabled ? L"on" : L"off");
    Redraw();
}
static void FirstRunSetup() {
    const wchar_t* msg = T(
        L"Set up ScreenPad Controller?\n\n"
        L"•  install the small helper service: real backlight control, and it turns the ScreenPad on at every boot\n"
        L"•  turn off ASUS ScreenXpert so it stops fighting for the ScreenPad\n\n"
        L"One admin (UAC) prompt. You can also do it later in Settings › System.",
        L"Configurer ScreenPad Controller ?\n\n"
        L"•  installer le petit service : vrai réglage du rétroéclairage, et il rallume le ScreenPad à chaque démarrage\n"
        L"•  désactiver ASUS ScreenXpert pour qu'il arrête de bloquer le ScreenPad\n\n"
        L"Une seule demande admin (UAC). Tu peux aussi le faire plus tard dans Settings › Système.");
    g_modal = true;
    int r = MessageBoxW(NULL, msg, APP_NAME, MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND);
    g_modal = false;
    if (r == IDYES) RunSetup(g_asusEnabled ? L"--setup" : L"--install");
}
static void QuitApp() {
    SetKbdLock(false);
    if (g_mouseLocked) SetMouseLock(false);
    if (g_gammaDimmed) SetGamma(1.f);
    Log(L"quit");
    DestroyWindow(g_bar);
}

// ============================================================================ window procs
static LRESULT CALLBACK BarProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: PaintBuffered(h, DrawBar); return 0;
    case WM_MOUSEMOVE: {
        Activity();
        int hit = BarHit(GET_Y_LPARAM(l));
        if (hit != g_barHover) { g_barHover = hit; InvalidateRect(h, NULL, FALSE); }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, h, 0 }; TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE: g_barHover = -100; InvalidateRect(h, NULL, FALSE); return 0;
    case WM_LBUTTONUP: {
        Activity();
        int hit = BarHit(GET_Y_LPARAM(l));
        if (hit == -2) TogglePage(PG_LAUNCH);
        else if (hit == -3) { if (g_page >= PG_SETTINGS) ClosePanel(); else OpenPage(PG_SETTINGS); }
        else if (hit >= 0) { auto v = ItemList(); if (hit < (int)v.size()) RunItem(v[hit]); }
        return 0;
    }
    case WM_TIMER:
        switch (w) {
        case T_TICK:
            if (g_cfg.autoHide > 0 && g_barShown && !g_modal && !g_sliding && !g_kbdLocked &&
                GetTickCount64() - g_lastAct > (ULONGLONG)g_cfg.autoHide * 1000) HideBar();
            break;
        case T_SLOW: {
            static bool lastSaver = BatterySaverOn();
            bool saver = BatterySaverOn();
            if (saver != lastSaver) { lastSaver = saver; ApplyBrightness(); }
            bool mm = MicMuted(); if (mm != g_micMuted) { g_micMuted = mm; Redraw(); }
            if (!g_hw && GetTickCount64() - g_hwRetry > 10000) { ProbeHelper(); if (g_hw) ApplyBrightness(); }
            else if (!g_hw && g_gammaDimmed) SetGamma(EffectiveBrightness() / 100.f);   // windows reset la gamma des fois (UAC, veille...), donc on la remet
            break;
        }
        case T_APPLY: KillTimer(h, T_APPLY); ApplyBrightness(); break;
        case T_CLIP: ClipCursor(&g_main.rc); break;
        case T_DRAG: DragTick(); break;
        case T_LAUNCH: {
            HWND fg = GetForegroundWindow();
            if (fg && fg != g_launchBefore && IsAppWindow(fg)) { KillTimer(h, T_LAUNCH); PlaceOnPad(fg, g_cfg.launchSize); }
            else if (GetTickCount64() - g_launchStart > 10000) KillTimer(h, T_LAUNCH);
            break;
        }
        }
        return 0;
    case WM_HOTKEY:
        if (w == HK_BAR) { if (g_barShown) HideBar(); else ShowBar(); }
        else if (w == HK_MOUSE) { SetMouseLock(!g_mouseLocked); Redraw(); }
        return 0;
    case WM_APP_UNLOCKKB: SetKbdLock(false); Redraw(); return 0;
    case WM_APP_SHOW: ShowBar(); return 0;
    case WM_APP_SETUP: FirstRunSetup(); return 0;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        FindMonitors(); LayoutWindows();
        if (m == WM_DISPLAYCHANGE) SetTimer(h, T_APPLY, 800, NULL);
        return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND) { FindMonitors(); LayoutWindows(); SetTimer(h, T_APPLY, 1500, NULL); }
        return TRUE;
    case WM_CLOSE:                            // seul "Quitter" ferme l'app (il fait DestroyWindow direct). avant ça se fermait sans prévenir
        Log(L"close request ignored (use Settings > About > Quit)");
        return 0;
    case WM_QUERYENDSESSION: return TRUE;
    case WM_ENDSESSION:
        if (w) { SaveConfig(); Log(L"Windows is shutting down / signing out"); }
        return 0;
    case WM_DESTROY:
        SetKbdLock(false); ClipCursor(NULL);
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK PanelProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: PaintBuffered(h, DrawPanel); return 0;
    case WM_LBUTTONDOWN: {
        Activity();
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        g_down = { x, y }; g_dragScroll = false; g_scrollStart = g_scroll; g_pressHit = -1;
        for (int i = (int)g_hits.size() - 1; i >= 0; i--) if (g_hits[i].r.Contains((float)x, (float)y)) {
            if (g_hits[i].kind == 1) { g_sliding = true; PipeCmd("P 1"); SliderSet(x); } else g_pressHit = i;   // toucher le curseur = rallumer
            break;
        }
        SetCapture(h);
        return 0;
    }
    case WM_MOUSEMOVE: {
        Activity();
        if (!(w & MK_LBUTTON)) return 0;
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        if (g_sliding) { SliderSet(x); return 0; }
        if (!g_dragScroll && abs(y - g_down.y) > S(10)) g_dragScroll = true;
        if (g_dragScroll) { g_scroll = g_scrollStart - (y - g_down.y); ClampScroll(); InvalidateRect(h, NULL, FALSE); }
        return 0;
    }
    case WM_LBUTTONUP: {
        Activity(); ReleaseCapture();
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        if (g_sliding) { g_sliding = false; KillTimer(g_bar, T_APPLY); ApplyBrightness(); SaveConfig(); Redraw(); return 0; }
        if (!g_dragScroll && g_pressHit >= 0 && g_pressHit < (int)g_hits.size() && g_hits[g_pressHit].r.Contains((float)x, (float)y)) {
            auto fn = g_hits[g_pressHit].fn; if (fn) fn();
        }
        g_pressHit = -1; Redraw();
        return 0;
    }
    case WM_RBUTTONUP: {                      // un appui long au doigt envoie aussi un clic droit, pratique
        Activity();
        float x = (float)GET_X_LPARAM(l), y = (float)GET_Y_LPARAM(l);
        for (int i = (int)g_hits.size() - 1; i >= 0; i--) if (g_hits[i].r.Contains(x, y)) {
            auto alt = g_hits[i].alt; if (alt) alt(); break;
        }
        return 0;
    }
    case WM_MOUSEWHEEL:
        Activity(); g_scroll -= GET_WHEEL_DELTA_WPARAM(w) / 120.f * SF(60); ClampScroll(); InvalidateRect(h, NULL, FALSE);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK DotProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_LBUTTONUP: ShowBar(); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// ============================================================================ si ça crash
// on log dans log.txt, on remet le ScreenPad à 100% (mode gamma) et on relance l'app.
// max 3 relances en 2 min, sinon ça boucle à l'infini si le bug arrive direct au démarrage
static LONG WINAPI CrashHandler(EXCEPTION_POINTERS* ep) {
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_EXECUTE_HANDLER;
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;
    Log(L"CRASH: exception 0x%08lX at %p", code, addr);
    if (g_kbHook) UnhookWindowsHookEx(g_kbHook);
    ClipCursor(NULL);
    if (g_gammaDimmed) SetGamma(1.f);
    ULONGLONG now = GetTickCount64() / 1000;
    int last = IniInt(L"App", L"CrashTime", 0), count = IniInt(L"App", L"CrashCount", 0);
    count = (now - (ULONGLONG)last < 120) ? count + 1 : 1;
    IniSetInt(L"App", L"CrashTime", (int)now); IniSetInt(L"App", L"CrashCount", count);
    if (count <= 3) {
        std::wstring exe = ExePath();
        ShellExecuteW(NULL, L"open", exe.c_str(), L"--relaunch", NULL, SW_SHOWNORMAL);
        Log(L"restarting after crash (%d/3)", count);
    } else Log(L"too many crashes in a row, not restarting");
    TerminateProcess(GetCurrentProcess(), 1);
    return EXCEPTION_EXECUTE_HANDLER;
}
static void TerminateHandler() {
    Log(L"CRASH: unhandled C++ exception");
    RaiseException(0xE0000001, EXCEPTION_NONCONTINUABLE, 0, NULL);
}

// ============================================================================ main
static HWND MakeWindow(const wchar_t* cls, WNDPROC proc, DWORD ex) {
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = cls;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    return CreateWindowExW(ex | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, cls, APP_NAME, WS_POPUP,
                           0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmd, int) {
    std::wstring args = cmd ? cmd : L"";
    if (args.find(L"--service") != std::wstring::npos) {
        SERVICE_TABLE_ENTRYW t[] = { { (LPWSTR)SVC_NAME, SvcMain }, { NULL, NULL } };
        StartServiceCtrlDispatcherW(t);
        return 0;
    }
    if (args.find(L"--setup") != std::wstring::npos) {
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        int r = CmdInstall(); if (r) return r;
        return CmdAsus(false);
    }
    if (args.find(L"--install") != std::wstring::npos) { CoInitializeEx(NULL, COINIT_APARTMENTTHREADED); return CmdInstall(); }
    if (args.find(L"--uninstall") != std::wstring::npos) return CmdUninstall();
    if (args.find(L"--asus off") != std::wstring::npos) return CmdAsus(false);
    if (args.find(L"--asus on") != std::wstring::npos) return CmdAsus(true);

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE mutex = CreateMutexW(NULL, FALSE, L"Local\\ScreenPadControllerNative");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (args.find(L"--relaunch") != std::wstring::npos) {
            for (int i = 0; i < 50 && FindWindowW(L"SPC_Bar", NULL); i++) Sleep(100);   // l'ancienne instance est en train de se fermer, on l'attend
        } else {
            HWND other = FindWindowW(L"SPC_Bar", NULL);
            if (other) PostMessageW(other, WM_APP_SHOW, 0, 0);
            return 0;
        }
    }

    SetUnhandledExceptionFilter(CrashHandler);
    std::set_terminate(TerminateHandler);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    GdiplusStartupInput gsi; ULONG_PTR gtok; GdiplusStartup(&gtok, &gsi, NULL);
    { FontFamily ff(g_iconFont); if (!ff.IsAvailable()) g_iconFont = L"Segoe MDL2 Assets"; }

    LoadConfig();
    Log(L"start v%s from %s", APP_VER, ExePath().c_str());
    FindMonitors();
    ProbeHelper();
    g_micMuted = MicMuted();
    g_asusEnabled = AsusServicesEnabled();
    if (g_cfg.autostart) ApplyAutostart();

    g_bar = MakeWindow(L"SPC_Bar", BarProc, 0);
    g_panel = MakeWindow(L"SPC_Panel", PanelProc, 0);
    g_dot = MakeWindow(L"SPC_Dot", DotProc, WS_EX_LAYERED);
    g_zone = MakeWindow(L"SPC_Zone", ZoneProc, WS_EX_LAYERED);
    SetTimer(g_bar, T_DRAG, 40, NULL);       // détecte le glisser de fenêtre pour l'action menu
    DWORD corner = 2;  // DWMWCP_ROUND (coins arrondis win11)
    DwmSetWindowAttribute(g_panel, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));

    RegisterHotKey(g_bar, HK_BAR, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'S');
    RegisterHotKey(g_bar, HK_MOUSE, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'M');

    LayoutWindows();
    ShowBar();
    ApplyBrightness();
    SetTimer(g_bar, T_TICK, 250, NULL);
    SetTimer(g_bar, T_SLOW, 2000, NULL);

    // premier lancement : on propose une seule fois d'installer le helper + couper ScreenXpert
    if (!IniInt(L"App", L"SetupAsked", 0)) {
        IniSetInt(L"App", L"SetupAsked", 1);
        if (!g_hw || g_asusEnabled) PostMessageW(g_bar, WM_APP_SETUP, 0, 0);
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }

    for (auto& kv : g_iconCache) delete kv.second;
    GdiplusShutdown(gtok);
    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return 0;
}
