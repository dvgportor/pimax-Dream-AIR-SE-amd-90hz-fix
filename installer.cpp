// PimaxAMD90HzFix-Setup (v0.1) — Native Win32 GUI Installer & Uninstaller
// License: MIT (see LICENSE)
//
// Embeds amdlvr64.dll as an RCDATA resource (ID 101).
// Features:
//   - Auto-elevates via UAC manifest (requireAdministrator)
//   - Auto-detects Pimax Play / Pimax EVO Runtime and SteamVR (including custom Steam library folders)
//   - Cleanly stops/restarts PiServiceLauncher + SteamVR processes via Win32 SCM & Toolhelp APIs
//   - Registers standard Windows "Installed Apps / Programs and Features" uninstaller entry
//   - Supports interactive GUI (Install / Uninstall / Open Log) and "--uninstall" command-line mode

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <shlobj.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "comctl32.lib")

namespace {

constexpr int IDR_AMDLVR64_DLL = 101;
constexpr const wchar_t* kAppTitle      = L"Pimax Dream Air SE \u2014 AMD 90 Hz Fix (v0.1)";
constexpr const wchar_t* kAppVersion    = L"0.1";
constexpr const wchar_t* kUninstRegKey  = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PimaxAMD90HzFix";
constexpr const wchar_t* kInstallDir    = L"C:\\ProgramData\\PimaxAMD90HzFix";
constexpr const wchar_t* kUninstExePath = L"C:\\ProgramData\\PimaxAMD90HzFix\\PimaxAMD90HzFix-Setup.exe";

constexpr INT_PTR IDC_STATUS_EDIT = 1001;
constexpr INT_PTR IDC_CHK_PIMAX   = 1002;
constexpr INT_PTR IDC_CHK_STEAMVR = 1003;
constexpr INT_PTR IDC_BTN_INSTALL = 1004;
constexpr INT_PTR IDC_BTN_UNINST  = 1005;
constexpr INT_PTR IDC_BTN_LOG     = 1006;
constexpr INT_PTR IDC_BTN_CLOSE   = 1007;

struct Paths {
    std::wstring pimaxDir;
    std::wstring steamVrDir;
    bool hasPimax   = false;
    bool hasSteamVr = false;
    bool pimaxInstalled   = false;
    bool steamVrInstalled = false;
};

Paths g_paths;
HWND  g_hwndMain   = nullptr;
HWND  g_hwndStatus = nullptr;
HWND  g_chkPimax   = nullptr;
HWND  g_chkSteamVr = nullptr;
HWND  g_btnInstall = nullptr;
HWND  g_btnUninst  = nullptr;
HFONT g_fontNormal = nullptr;
HFONT g_fontBold   = nullptr;

bool FileExistsW(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExistsW(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring ReadRegString(HKEY root, const wchar_t* subKey, const wchar_t* valueName, REGSAM extraFlags = 0) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(root, subKey, 0, KEY_READ | extraFlags, &hKey) != ERROR_SUCCESS) {
        return L"";
    }
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD type = 0;
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    std::wstring result;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &size) == ERROR_SUCCESS) {
        if (type == REG_SZ || type == REG_EXPAND_SZ) {
            result = buf;
        }
    }
    RegCloseKey(hKey);
    while (!result.empty() && (result.back() == L'\\' || result.back() == L'/')) {
        result.pop_back();
    }
    return result;
}

std::wstring FindSteamVRBinDir() {
    std::vector<std::wstring> roots;
    std::wstring regSteam = ReadRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath");
    if (!regSteam.empty()) roots.push_back(regSteam);
    std::wstring regSteamCu = ReadRegString(HKEY_CURRENT_USER, L"SOFTWARE\\Valve\\Steam", L"SteamPath");
    if (!regSteamCu.empty()) {
        for (auto& ch : regSteamCu) if (ch == L'/') ch = L'\\';
        roots.push_back(regSteamCu);
    }
    roots.push_back(L"C:\\Program Files (x86)\\Steam");
    roots.push_back(L"C:\\Program Files\\Steam");

    // Check default Steam roots first
    for (const auto& r : roots) {
        std::wstring cand = r + L"\\steamapps\\common\\SteamVR\\bin\\win64";
        if (FileExistsW(cand + L"\\vrcompositor.exe")) {
            return cand;
        }
    }

    // Parse libraryfolders.vdf in each Steam root for secondary drives (D:, E:, etc.)
    for (const auto& r : roots) {
        std::wstring vdf = r + L"\\steamapps\\libraryfolders.vdf";
        HANDLE hFile = CreateFileW(vdf.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) continue;
        std::string content;
        content.resize(65536);
        DWORD rb = 0;
        if (ReadFile(hFile, &content[0], static_cast<DWORD>(content.size() - 1), &rb, nullptr)) {
            content.resize(rb);
        } else {
            content.clear();
        }
        CloseHandle(hFile);

        size_t pos = 0;
        while ((pos = content.find("\"path\"", pos)) != std::string::npos) {
            pos += 6;
            size_t q1 = content.find('"', pos);
            if (q1 == std::string::npos) break;
            size_t q2 = content.find('"', q1 + 1);
            if (q2 == std::string::npos) break;
            std::string raw = content.substr(q1 + 1, q2 - q1 - 1);
            pos = q2 + 1;

            // Unescape \\ -> \ and convert UTF-8 to UTF-16
            std::string unesc;
            for (size_t i = 0; i < raw.size(); ++i) {
                if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == '\\') {
                    unesc.push_back('\\');
                    ++i;
                } else {
                    unesc.push_back(raw[i]);
                }
            }
            int wlen = MultiByteToWideChar(CP_UTF8, 0, unesc.c_str(), -1, nullptr, 0);
            if (wlen > 1) {
                std::wstring lib(wlen - 1, L'\0');
                MultiByteToWideChar(CP_UTF8, 0, unesc.c_str(), -1, &lib[0], wlen);
                while (!lib.empty() && lib.back() == L'\\') lib.pop_back();
                std::wstring cand = lib + L"\\steamapps\\common\\SteamVR\\bin\\win64";
                if (FileExistsW(cand + L"\\vrcompositor.exe")) {
                    return cand;
                }
            }
        }
    }
    return L"";
}

void DetectPaths() {
    g_paths = Paths{};

    std::wstring pimaxReg = ReadRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Pimax", L"RuntimePath", KEY_WOW64_64KEY);
    if (!pimaxReg.empty() && FileExistsW(pimaxReg + L"\\pi_server.exe")) {
        g_paths.pimaxDir = pimaxReg;
        g_paths.hasPimax = true;
    } else if (FileExistsW(L"C:\\Program Files\\Pimax\\Runtime\\pi_server.exe")) {
        g_paths.pimaxDir = L"C:\\Program Files\\Pimax\\Runtime";
        g_paths.hasPimax = true;
    }

    g_paths.steamVrDir = FindSteamVRBinDir();
    g_paths.hasSteamVr = !g_paths.steamVrDir.empty();

    if (g_paths.hasPimax) {
        g_paths.pimaxInstalled = FileExistsW(g_paths.pimaxDir + L"\\amdlvr64.dll");
    }
    if (g_paths.hasSteamVr) {
        g_paths.steamVrInstalled = FileExistsW(g_paths.steamVrDir + L"\\amdlvr64.dll");
    }
}

void KillProcessByName(const wchar_t* exeName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exeName) == 0) {
                HANDLE hProc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
                if (hProc) {
                    TerminateProcess(hProc, 0);
                    WaitForSingleObject(hProc, 2500);
                    CloseHandle(hProc);
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

bool StopServiceCleanly(const wchar_t* svcName, bool& wasRunning) {
    wasRunning = false;
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, svcName, SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!svc) {
        CloseServiceHandle(scm);
        return false;
    }

    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed)) {
        if (ssp.dwCurrentState != SERVICE_STOPPED) {
            wasRunning = true;
            SERVICE_STATUS ss{};
            ControlService(svc, SERVICE_CONTROL_STOP, &ss);
            for (int i = 0; i < 30; ++i) {
                Sleep(200);
                if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed)) {
                    if (ssp.dwCurrentState == SERVICE_STOPPED) break;
                }
            }
        }
    }
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return true;
}

void StartServiceCleanly(const wchar_t* svcName) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return;
    SC_HANDLE svc = OpenServiceW(scm, svcName, SERVICE_START | SERVICE_QUERY_STATUS);
    if (svc) {
        StartServiceW(svc, 0, nullptr);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

bool ExtractEmbeddedDll(const std::wstring& destPath, std::wstring& errOut) {
    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_AMDLVR64_DLL), RT_RCDATA);
    if (!hRes) {
        errOut = L"Embedded amdlvr64.dll resource not found.";
        return false;
    }
    DWORD size = SizeofResource(nullptr, hRes);
    HGLOBAL hMem = LoadResource(nullptr, hRes);
    const void* data = hMem ? LockResource(hMem) : nullptr;
    if (!data || size == 0) {
        errOut = L"Failed to load embedded amdlvr64.dll resource.";
        return false;
    }

    for (int attempt = 0; attempt < 10; ++attempt) {
        HANDLE hFile = CreateFileW(destPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            BOOL ok = WriteFile(hFile, data, size, &written, nullptr);
            CloseHandle(hFile);
            if (ok && written == size) return true;
            errOut = L"WriteFile failed for " + destPath;
            return false;
        }
        Sleep(300);
    }

    wchar_t msg[256];
    swprintf_s(msg, L"Could not write %s (error %lu). Make sure Pimax & SteamVR are closed.",
               destPath.c_str(), GetLastError());
    errOut = msg;
    return false;
}

bool DeleteFileWithRetry(const std::wstring& path) {
    if (!FileExistsW(path)) return true;
    for (int i = 0; i < 10; ++i) {
        if (DeleteFileW(path.c_str())) return true;
        Sleep(300);
    }
    return !FileExistsW(path);
}

void RegisterAddRemovePrograms() {
    CreateDirectoryW(kInstallDir, nullptr);

    wchar_t selfPath[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, selfPath, MAX_PATH) > 0) {
        if (_wcsicmp(selfPath, kUninstExePath) != 0) {
            CopyFileW(selfPath, kUninstExePath, FALSE);
        }
    }

    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kUninstRegKey, 0, nullptr, 0,
                        KEY_WRITE | KEY_WOW64_64KEY, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        auto setStr = [&](const wchar_t* name, const std::wstring& val) {
            RegSetValueExW(hKey, name, 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(val.c_str()),
                           static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
        };
        DWORD one = 1;
        DWORD estSizeKb = 400;
        setStr(L"DisplayName", L"Pimax Dream Air SE - AMD 90 Hz Fix");
        setStr(L"DisplayVersion", kAppVersion);
        setStr(L"Publisher", L"dvgportor (Open-Source Community Fix)");
        setStr(L"InstallLocation", kInstallDir);
        setStr(L"UninstallString", std::wstring(L"\"") + kUninstExePath + L"\" --uninstall");
        setStr(L"QuietUninstallString", std::wstring(L"\"") + kUninstExePath + L"\" --uninstall --quiet");
        setStr(L"DisplayIcon", kUninstExePath);
        RegSetValueExW(hKey, L"NoModify", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
        RegSetValueExW(hKey, L"NoRepair", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
        RegSetValueExW(hKey, L"EstimatedSize", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&estSizeKb), sizeof(estSizeKb));
        RegCloseKey(hKey);
    }
}

void UnregisterAddRemovePrograms() {
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kUninstRegKey, KEY_WOW64_64KEY, 0);

    wchar_t selfPath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
    if (_wcsicmp(selfPath, kUninstExePath) == 0) {
        // Running from our own installed uninstaller copy: schedule cleanup on reboot or delete via cmd
        MoveFileExW(kUninstExePath, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        MoveFileExW(kInstallDir, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    } else {
        DeleteFileW(kUninstExePath);
        RemoveDirectoryW(kInstallDir);
    }
}

std::wstring BuildStatusText() {
    DetectPaths();
    std::wstring s;
    s += L"Fixes Pimax Dream Air SE 90 Hz mode on AMD Radeon GPUs.\r\n";
    s += L"100% reversible — no stock Pimax, SteamVR, or Windows files are modified.\r\n\r\n";

    s += L"Pimax Play / Pimax EVO Runtime:\r\n  ";
    if (g_paths.hasPimax) {
        s += g_paths.pimaxDir + L"\r\n  Status: ";
        s += g_paths.pimaxInstalled ? L"INSTALLED" : L"Not installed";
    } else {
        s += L"Not detected";
    }

    s += L"\r\n\r\nSteamVR (for Pimax EVO OpenPort / SBoys3):\r\n  ";
    if (g_paths.hasSteamVr) {
        s += g_paths.steamVrDir + L"\r\n  Status: ";
        s += g_paths.steamVrInstalled ? L"INSTALLED" : L"Not installed";
    } else {
        s += L"Not detected";
    }
    return s;
}

void RefreshUI() {
    std::wstring txt = BuildStatusText();
    SetWindowTextW(g_hwndStatus, txt.c_str());

    EnableWindow(g_chkPimax, g_paths.hasPimax ? TRUE : FALSE);
    SendMessageW(g_chkPimax, BM_SETCHECK, g_paths.hasPimax ? BST_CHECKED : BST_UNCHECKED, 0);

    EnableWindow(g_chkSteamVr, g_paths.hasSteamVr ? TRUE : FALSE);
    SendMessageW(g_chkSteamVr, BM_SETCHECK, g_paths.hasSteamVr ? BST_CHECKED : BST_UNCHECKED, 0);

    EnableWindow(g_btnInstall, (g_paths.hasPimax || g_paths.hasSteamVr) ? TRUE : FALSE);
    EnableWindow(g_btnUninst, (g_paths.pimaxInstalled || g_paths.steamVrInstalled) ? TRUE : FALSE);
}

void DoInstall(HWND hwnd) {
    bool wantPimax   = g_paths.hasPimax && (SendMessageW(g_chkPimax, BM_GETCHECK, 0, 0) == BST_CHECKED);
    bool wantSteamVr = g_paths.hasSteamVr && (SendMessageW(g_chkSteamVr, BM_GETCHECK, 0, 0) == BST_CHECKED);

    if (!wantPimax && !wantSteamVr) {
        MessageBoxW(hwnd, L"Select at least one target (Pimax Runtime or SteamVR).", kAppTitle, MB_ICONWARNING);
        return;
    }

    HCURSOR oldCur = SetCursor(LoadCursorW(nullptr, IDC_WAIT));

    bool piSvcWasRunning = false;
    KillProcessByName(L"vrcompositor.exe");
    KillProcessByName(L"vrserver.exe");
    KillProcessByName(L"vrmonitor.exe");
    StopServiceCleanly(L"PiServiceLauncher", piSvcWasRunning);
    KillProcessByName(L"pi_server.exe");
    Sleep(500);

    std::wstring err;
    std::wstring summary;
    bool okAll = true;

    if (wantPimax) {
        std::wstring dst = g_paths.pimaxDir + L"\\amdlvr64.dll";
        if (ExtractEmbeddedDll(dst, err)) {
            summary += L"\u2022 Installed for Pimax Play / Pimax EVO:\r\n  " + dst + L"\r\n";
        } else {
            okAll = false;
        }
    }

    if (okAll && wantSteamVr) {
        std::wstring dst = g_paths.steamVrDir + L"\\amdlvr64.dll";
        if (ExtractEmbeddedDll(dst, err)) {
            summary += L"\u2022 Installed for SteamVR / SBoys3:\r\n  " + dst + L"\r\n";
        } else {
            okAll = false;
        }
    }

    if (okAll) {
        RegisterAddRemovePrograms();
    }

    if (piSvcWasRunning || g_paths.hasPimax) {
        StartServiceCleanly(L"PiServiceLauncher");
    }

    SetCursor(oldCur);
    RefreshUI();

    if (okAll) {
        summary += L"\r\nDone! You can now select 90 Hz in Pimax Play / Pimax EVO (and launch SteamVR if using OpenPort / SBoys3).\r\n\r\n";
        summary += L"To revert anytime, run this installer again and click Uninstall, or uninstall from Windows Settings \u2192 Installed Apps.";
        MessageBoxW(hwnd, summary.c_str(), kAppTitle, MB_ICONINFORMATION);
    } else {
        MessageBoxW(hwnd, (L"Installation failed:\r\n" + err).c_str(), kAppTitle, MB_ICONERROR);
    }
}

bool DoUninstall(HWND hwnd, bool quiet) {
    DetectPaths();
    if (!quiet) {
        int ans = MessageBoxW(
            hwnd,
            L"Remove amdlvr64.dll proxy from Pimax Runtime and SteamVR and restore stock behavior?",
            kAppTitle,
            MB_YESNO | MB_ICONQUESTION
        );
        if (ans != IDYES) return false;
    }

    HCURSOR oldCur = hwnd ? SetCursor(LoadCursorW(nullptr, IDC_WAIT)) : nullptr;

    bool piSvcWasRunning = false;
    KillProcessByName(L"vrcompositor.exe");
    KillProcessByName(L"vrserver.exe");
    KillProcessByName(L"vrmonitor.exe");
    StopServiceCleanly(L"PiServiceLauncher", piSvcWasRunning);
    KillProcessByName(L"pi_server.exe");
    Sleep(500);

    bool ok1 = true, ok2 = true;
    if (g_paths.hasPimax) {
        ok1 = DeleteFileWithRetry(g_paths.pimaxDir + L"\\amdlvr64.dll");
    }
    if (g_paths.hasSteamVr) {
        ok2 = DeleteFileWithRetry(g_paths.steamVrDir + L"\\amdlvr64.dll");
    }

    UnregisterAddRemovePrograms();

    if (piSvcWasRunning || g_paths.hasPimax) {
        StartServiceCleanly(L"PiServiceLauncher");
    }

    if (oldCur) SetCursor(oldCur);
    if (hwnd) RefreshUI();

    if (!quiet) {
        if (ok1 && ok2) {
            MessageBoxW(hwnd, L"Uninstalled successfully. Pimax and SteamVR are restored to stock state.",
                        kAppTitle, MB_ICONINFORMATION);
        } else {
            MessageBoxW(hwnd, L"Could not remove one or more DLL files (still in use). Close Pimax/SteamVR and try again.",
                        kAppTitle, MB_ICONERROR);
        }
    }
    return ok1 && ok2;
}

void OpenDiagnosticLog(HWND hwnd) {
    wchar_t localApp[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH) > 0) {
        std::wstring logPath = std::wstring(localApp) + L"\\Pimax\\runtime\\amdlvr64_90hz_fix.log";
        if (FileExistsW(logPath)) {
            ShellExecuteW(hwnd, L"open", L"notepad.exe", (L"\"" + logPath + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
            return;
        }
    }
    MessageBoxW(hwnd,
                L"No diagnostic log exists yet.\r\nIt is created automatically the first time Pimax or SteamVR loads amdlvr64.dll.",
                kAppTitle, MB_ICONINFORMATION);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_fontNormal = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        g_fontBold   = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

        HWND hHeader = CreateWindowW(L"STATIC", L"Pimax Dream Air SE \u2014 AMD 90 Hz Fix (v0.1)",
                                     WS_CHILD | WS_VISIBLE, 18, 14, 480, 24, hwnd, nullptr, nullptr, nullptr);
        SendMessageW(hHeader, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontBold), TRUE);

        g_hwndStatus = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                       WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                       18, 46, 484, 150, hwnd, reinterpret_cast<HMENU>(IDC_STATUS_EDIT), nullptr, nullptr);
        SendMessageW(g_hwndStatus, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontNormal), TRUE);

        g_chkPimax = CreateWindowW(L"BUTTON", L"Install for Pimax Play / Pimax EVO (pi_server.exe)",
                                   WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                   18, 208, 480, 22, hwnd, reinterpret_cast<HMENU>(IDC_CHK_PIMAX), nullptr, nullptr);
        SendMessageW(g_chkPimax, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontNormal), TRUE);

        g_chkSteamVr = CreateWindowW(L"BUTTON", L"Install for SteamVR / SBoys3 (vrcompositor.exe)",
                                     WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                     18, 234, 480, 22, hwnd, reinterpret_cast<HMENU>(IDC_CHK_STEAMVR), nullptr, nullptr);
        SendMessageW(g_chkSteamVr, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontNormal), TRUE);

        g_btnInstall = CreateWindowW(L"BUTTON", L"Install / Update Fix",
                                     WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                     18, 272, 150, 34, hwnd, reinterpret_cast<HMENU>(IDC_BTN_INSTALL), nullptr, nullptr);
        SendMessageW(g_btnInstall, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontBold), TRUE);

        g_btnUninst = CreateWindowW(L"BUTTON", L"Uninstall Fix",
                                    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                    178, 272, 120, 34, hwnd, reinterpret_cast<HMENU>(IDC_BTN_UNINST), nullptr, nullptr);
        SendMessageW(g_btnUninst, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontNormal), TRUE);

        HWND hBtnLog = CreateWindowW(L"BUTTON", L"View Log",
                                     WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                     308, 272, 95, 34, hwnd, reinterpret_cast<HMENU>(IDC_BTN_LOG), nullptr, nullptr);
        SendMessageW(hBtnLog, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontNormal), TRUE);

        HWND hBtnClose = CreateWindowW(L"BUTTON", L"Close",
                                       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                       413, 272, 89, 34, hwnd, reinterpret_cast<HMENU>(IDC_BTN_CLOSE), nullptr, nullptr);
        SendMessageW(hBtnClose, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontNormal), TRUE);

        RefreshUI();
        return 0;
    }
    case WM_COMMAND: {
        switch (LOWORD(wParam)) {
        case IDC_BTN_INSTALL:
            DoInstall(hwnd);
            return 0;
        case IDC_BTN_UNINST:
            DoUninstall(hwnd, false);
            return 0;
        case IDC_BTN_LOG:
            OpenDiagnosticLog(hwnd);
            return 0;
        case IDC_BTN_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_DESTROY:
        if (g_fontNormal) DeleteObject(g_fontNormal);
        if (g_fontBold)   DeleteObject(g_fontBold);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR lpCmdLine, int nCmdShow) {
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    std::wstring cmd = lpCmdLine ? lpCmdLine : L"";
    if (cmd.find(L"--uninstall") != std::wstring::npos) {
        bool quiet = (cmd.find(L"--quiet") != std::wstring::npos);
        return DoUninstall(nullptr, quiet) ? 0 : 1;
    }

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PimaxAMD90HzFixSetupWnd";
    RegisterClassExW(&wc);

    RECT rc{ 0, 0, 520, 324 };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&rc, style, FALSE);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    g_hwndMain = CreateWindowExW(0, wc.lpszClassName, kAppTitle, style,
                                 x, y, w, h, nullptr, nullptr, hInst, nullptr);
    ShowWindow(g_hwndMain, nCmdShow);
    UpdateWindow(g_hwndMain);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
