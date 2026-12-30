// Copyright (c) 2026 kolozmieczem
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Finds Elden Ring and starts it without Easy Anti-Cheat.
#pragma once
#include "steam_library.hpp"
#include <windows.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <commctrl.h>
#include <string>
#include <vector>

namespace launcher {
using std::wstring;

inline const wchar_t *APP_ID = L"1245620";

inline wstring wide(const std::string &s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), 0, 0);
    wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

inline std::string narrow(const wstring &w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), 0, 0, 0, 0);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, 0, 0);
    return s;
}

inline bool isFile(const wstring &p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

inline std::string readText(const wstring &p) {
    std::string s;
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0,
                           OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return s;
    DWORD n = GetFileSize(h, 0);
    if (n != INVALID_FILE_SIZE && n < 4 << 20) {
        s.resize(n);
        if (!ReadFile(h, s.data(), n, &n, 0)) n = 0;
        s.resize(n);
    }
    CloseHandle(h);
    return s;
}

inline wstring regString(HKEY root, const wchar_t *key, const wchar_t *name) {
    wchar_t b[1024];
    DWORD n = sizeof b;
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ, 0, b, &n)) return L"";
    for (wchar_t *c = b; *c; c++)
        if (*c == '/') *c = '\\';
    return b;
}

inline DWORD regNumber(HKEY root, const wchar_t *key, const wchar_t *name) {
    DWORD v = 0, n = sizeof v;
    return RegGetValueW(root, key, name, RRF_RT_REG_DWORD, 0, &v, &n) ? 0 : v;
}

inline wstring gameIn(const wstring &library) {
    const wstring apps = library + L"\\steamapps\\";
    const auto dirs = steam::values(readText(apps + L"appmanifest_" + APP_ID + L".acf"), "installdir");
    for (const wstring &name : {dirs.empty() ? wstring() : wide(dirs[0]), wstring(L"ELDEN RING")}) {
        const wstring exe = apps + L"common\\" + name + L"\\Game\\eldenring.exe";
        if (!name.empty() && isFile(exe)) return exe;
    }
    return L"";
}

inline wstring find() {
    std::vector<wstring> steamDirs = {
        regString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"),
        regString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath"),
        regString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath")};
    for (const auto &dir : steamDirs) {
        if (dir.empty()) continue;
        if (auto exe = gameIn(dir); !exe.empty()) return exe;
        for (const wchar_t *vdf : {L"\\steamapps\\libraryfolders.vdf", L"\\config\\libraryfolders.vdf"})
            for (const auto &path : steam::values(readText(dir + vdf), "path"))
                if (auto exe = gameIn(wide(path)); !exe.empty()) return exe;
    }

    const wstring uninstall =
        wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Steam App ") + APP_ID;
    const wstring installed = regString(HKEY_LOCAL_MACHINE, uninstall.c_str(), L"InstallLocation");
    if (!installed.empty() && isFile(installed + L"\\Game\\eldenring.exe"))
        return installed + L"\\Game\\eldenring.exe";

    // Steam doesn't know, look one folder deep on every fixed drive
    const DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        const wstring root = {wchar_t(L'A' + i), L':'};
        if (!(drives >> i & 1) || GetDriveTypeW((root + L"\\").c_str()) != DRIVE_FIXED) continue;
        if (auto exe = gameIn(root); !exe.empty()) return exe;
        WIN32_FIND_DATAW f;
        HANDLE h = FindFirstFileW((root + L"\\*").c_str(), &f);
        if (h == INVALID_HANDLE_VALUE) continue;
        wstring exe;
        do {
            if (!(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || f.cFileName[0] == '.') continue;
            const wstring dir = root + L"\\" + f.cFileName;
            exe = gameIn(dir);
            for (const wchar_t *sub : {L"\\Game\\eldenring.exe", L"\\ELDEN RING\\Game\\eldenring.exe"})
                if (exe.empty() && isFile(dir + sub)) exe = dir + sub;
        } while (exe.empty() && FindNextFileW(h, &f));
        FindClose(h);
        if (!exe.empty()) return exe;
    }
    return L"";
}

// Empty when cancelled or when it isn't the game.
inline wstring ask(HWND owner) {
    wstring picked;
    IFileOpenDialog *d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, 0, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return L"";
    const COMDLG_FILTERSPEC filter[] = {{L"Elden Ring", L"eldenring.exe;start_protected_game.exe"}};
    d->SetFileTypes(1, filter);
    d->SetTitle(L"Select eldenring.exe (ELDEN RING\\Game)");
    IShellItem *item = nullptr;
    if (SUCCEEDED(d->Show(owner)) && SUCCEEDED(d->GetResult(&item))) {
        PWSTR p = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
            picked = p;
            CoTaskMemFree(p);
        }
        item->Release();
    }
    d->Release();
    if (picked.empty()) return L"";
    picked = picked.substr(0, picked.find_last_of(L'\\') + 1) + L"eldenring.exe";
    return isFile(picked) ? picked : L"";
}

enum Choice { NOTHING = 0, PLAY = 100, COUNTER_ONLY, OTHER_FOLDER };

inline Choice startWindow(HWND owner, HINSTANCE instance, const wstring &exe, bool &remember) {
    const bool found = !exe.empty();
    const TASKDIALOG_BUTTON play = {PLAY, L"Play offline\nStarts Elden Ring without Easy Anti-Cheat"},
                            counter = {COUNTER_ONLY,
                                       L"Counter only\nFor mod launchers, or if you start the game yourself"},
                            other = {OTHER_FOLDER, found ? L"Choose another copy of the game"
                                                         : L"Find the game\nSelect eldenring.exe"};
    const TASKDIALOG_BUTTON buttons[] = {found ? play : other, counter, other};
    const wstring footer = found ? exe : L"Elden Ring was not found on this computer.";
    TASKDIALOGCONFIG c{};
    c.cbSize = sizeof c;
    c.hwndParent = owner;
    c.hInstance = instance;
    c.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT |
                (remember ? TDF_VERIFICATION_FLAG_CHECKED : 0);
    c.pszWindowTitle = L"Elden Ring Boss Counter";
    c.pszMainIcon = MAKEINTRESOURCEW(1);
    c.pszMainInstruction = found ? L"Start Elden Ring?" : L"Where is Elden Ring?";
    c.pszContent = L"The counter works only offline, with Easy Anti-Cheat off. For online play close the "
                   L"counter and start the game from Steam.";
    c.pButtons = buttons;
    c.cButtons = found ? 3 : 2;
    c.nDefaultButton = found ? PLAY : OTHER_FOLDER;
    c.pszVerificationText = found ? L"Do this every time" : nullptr;
    c.pszFooter = footer.c_str();
    int button = 0;
    BOOL checked = FALSE;
    if (FAILED(TaskDialogIndirect(&c, &button, 0, &checked))) return NOTHING;
    remember = checked;
    return button >= PLAY ? (Choice)button : NOTHING;
}

inline bool steamReady() {
    const wchar_t *key = L"Software\\Valve\\Steam\\ActiveProcess";
    const DWORD pid = regNumber(HKEY_CURRENT_USER, key, L"pid");
    if (!pid || !regNumber(HKEY_CURRENT_USER, key, L"ActiveUser")) return false;
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    const bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return alive;
}

inline bool startSteam() {
    const wstring exe = regString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamExe");
    return !exe.empty() && (INT_PTR)ShellExecuteW(0, L"open", exe.c_str(), 0, 0, SW_SHOWNORMAL) > 32;
}

// Runs the exe directly, so EAC never loads and the game stays offline. Steam reads the app id from the
// environment, nothing has to be written to the game folder. Returns 0 or a Windows error code.
inline DWORD run(const wstring &exe) {
    SetEnvironmentVariableW(L"SteamAppId", APP_ID);
    SetEnvironmentVariableW(L"SteamGameId", APP_ID);
    const wstring dir = exe.substr(0, exe.find_last_of(L'\\'));
    wstring cmd = L"\"" + exe + L"\"";
    STARTUPINFOW s{};
    s.cb = sizeof s;
    PROCESS_INFORMATION p;
    const BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), 0, 0, FALSE, 0, 0, dir.c_str(), &s, &p);
    const DWORD error = ok ? 0 : GetLastError();
    SetEnvironmentVariableW(L"SteamAppId", 0);
    SetEnvironmentVariableW(L"SteamGameId", 0);
    if (ok) {
        CloseHandle(p.hThread);
        CloseHandle(p.hProcess);
    }
    return error;
}

} // namespace launcher
