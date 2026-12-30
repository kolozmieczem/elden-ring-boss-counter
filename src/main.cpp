// Copyright (c) 2026 kolozmieczem
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "ui.hpp"
#include "storage.hpp"
#include "game_reader.hpp"
#include "launcher.hpp"
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <memory>
#include <sstream>
using namespace Gdiplus;
using std::string;
using std::wstring;
static wstring dir;
static FILE *logFile = nullptr;
static FontFamily *font = nullptr;

static ms_t now() {
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    return (ms_t)(((uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime) / 10000 - 11644473600000ull);
}

static void writeLog(const string &s) {
    if (!logFile) return;
    if (ftell(logFile) > 1000000) {
        fclose(logFile);
        MoveFileExW((dir + L"\\log.txt").c_str(), (dir + L"\\log_old.txt").c_str(),
                    MOVEFILE_REPLACE_EXISTING);
        logFile = _wfopen((dir + L"\\log.txt").c_str(), L"ab");
        if (!logFile) return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(logFile, "%04d-%02d-%02d %02d:%02d:%02d  %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
            t.wSecond, s.c_str());
    fflush(logFile);
}

static bool readFailed;

static string readFile(const wstring &p) {
    readFailed = false;
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0,
                           OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        readFailed = e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND;
        return "";
    }
    LARGE_INTEGER n;
    string s;
    if (GetFileSizeEx(h, &n) && n.QuadPart < 64 << 20) {
        s.resize((size_t)n.QuadPart);
        DWORD d = 0;
        if (!ReadFile(h, s.data(), (DWORD)s.size(), &d, 0) || d != s.size()) {
            d = 0;
            readFailed = true;
        }
        s.resize(d);
    } else
        readFailed = true;
    CloseHandle(h);
    return s;
}

static bool writeFile(const wstring &p, const string &s, bool flush) {
    const wstring t = p + L".tmp";
    if (GetFileAttributesW(t.c_str()) != INVALID_FILE_ATTRIBUTES)
        SetFileAttributesW(t.c_str(), FILE_ATTRIBUTE_NORMAL);
    HANDLE h = CreateFileW(t.c_str(), GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD d = 0;
    bool ok = WriteFile(h, s.data(), (DWORD)s.size(), &d, 0) && d == s.size();
    if (ok && flush) FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) return false;
    if (MoveFileExW(t.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    // read-only target
    SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
    return MoveFileExW(t.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING);
}

struct ProcessMemory : Memory {
    HANDLE h = 0;

    bool read(uint64_t a, void *c, size_t n) override {
        SIZE_T d = 0;
        return ReadProcessMemory(h, (void *)a, c, n, &d) && d == n;
    }
};

// own thread, a quick tap would get lost between ticks
static const int HOTKEYS[] = {VK_F7, VK_F8, VK_PRIOR, VK_NEXT, VK_HOME, VK_END, VK_INSERT};
static volatile LONG pressCount[7], gameFocused;

static DWORD WINAPI hotkeyThread(void *) {
    bool b[7] = {};
    for (;;) {
        Sleep(gameFocused ? 8 : 60);
        for (int i = 0; i < 7; i++) {
            bool d = gameFocused && (GetAsyncKeyState(HOTKEYS[i]) & 0x8000);
            if (d && !b[i]) InterlockedIncrement(&pressCount[i]);
            b[i] = d;
        }
    }
}

struct App {
    HWND hwnd = 0;
    NOTIFYICONDATAW tray{};
    HDC dc = 0;
    HBITMAP bmp = 0;
    HGDIOBJ oldBitmap = 0;
    void *pixels = nullptr;
    int bw = 0, bh = 0;
    string signature;
    ProcessMemory mem;
    DWORD pid = 0, gameProcess = 0;
    std::unique_ptr<GameReader> reader;
    uint64_t base = 0;
    ULONGLONG locateSince = 0, nextScan = 0, nextProcessCheck = 0;
    HWND gameWnd = 0;
    bool eacRunning = false, accessDenied = false, located = false;
    save::Storage storage;
    std::unique_ptr<Tracker> tracker;
    ms_t savedAt = 0;
    bool book = false;
    string renamed; // character whose boss names are up to date
    string selected, lastJs, prefix, toast;
    ULONGLONG toastUntil = 0;
    ms_t igt = 0;
    bool hasCharacter = false;
    int drawFailures = 0;
    bool damaged = false;

    std::map<int, bool> shownBalloons;

    void balloon(int serial, const wchar_t *t) {
        if (shownBalloons[serial]) return;
        shownBalloons[serial] = true;
        lstrcpynW(tray.szInfoTitle, L"Elden Ring Boss Counter", 64);
        lstrcpynW(tray.szInfo, t, 256);
        tray.dwInfoFlags = NIIF_INFO;
        tray.uFlags = NIF_INFO;
        Shell_NotifyIconW(NIM_MODIFY, &tray);
    }

    // keeps the last 15 starts
    void makeBackups() {
        const wstring folder = dir + L"\\backup";
        CreateDirectoryW(folder.c_str(), 0);
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t b[64];
        wsprintfW(b, L"%04d%02d%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        for (const wchar_t *n : {L"results_a.txt", L"results_b.txt"}) {
            string s = readFile(dir + L"\\" + n);
            int64_t serial;
            Data d;
            if (s.empty()) continue;
            const bool good = save::parse(s, serial, d);
            if (!good) damaged = true, writeLog("damaged results file, copy kept in backup");
            CopyFileW((dir + L"\\" + n).c_str(),
                      (folder + L"\\" + b + (good ? L"_" : L"_damaged_") + n).c_str(), FALSE);
        }
        std::vector<wstring> v;
        WIN32_FIND_DATAW f;
        HANDLE h = FindFirstFileW((folder + L"\\*_results_*.txt").c_str(), &f);
        if (h != INVALID_HANDLE_VALUE) {
            do
                if (!wcsstr(f.cFileName, L"damaged")) v.push_back(f.cFileName);
            while (FindNextFileW(h, &f));
            FindClose(h);
        }
        std::sort(v.begin(), v.end());
        for (size_t i = 0; i + 30 < v.size(); i++) DeleteFileW((folder + L"\\" + v[i]).c_str());
    }

    // start window and launching
    wstring gamePath;
    string startMode = "ask"; // ask, play, counter
    bool asking = false;
    ULONGLONG waitForSteam = 0;

    void loadSettings() {
        std::istringstream in(readFile(dir + L"\\settings.txt"));
        for (string line; std::getline(in, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line.rfind("game=", 0) == 0) gamePath = launcher::wide(line.substr(5));
            if (line.rfind("start=", 0) == 0) startMode = line.substr(6);
        }
        if (startMode != "play" && startMode != "counter") startMode = "ask";
        if (!gamePath.empty() && !launcher::isFile(gamePath)) gamePath.clear(); // moved or uninstalled
        if (gamePath.empty()) gamePath = launcher::find();
        writeLog("game path: " + (gamePath.empty() ? "not found" : launcher::narrow(gamePath)));
    }

    void saveSettings() {
        writeFile(dir + L"\\settings.txt",
                  "game=" + launcher::narrow(gamePath) + "\r\nstart=" + startMode + "\r\n", true);
    }

    void message(const wstring &t) {
        MessageBoxW(hwnd, t.c_str(), L"Elden Ring Boss Counter", MB_ICONINFORMATION | MB_SETFOREGROUND);
    }

    // opened again from the tray or by starting the exe twice
    void openStart(bool ask) {
        if (asking) return;
        asking = true;
        findGame();
        if (gameProcess) {
            if (ask) message(L"Elden Ring is already running.");
            asking = false;
            return;
        }
        launcher::Choice choice = startMode == "play" && !ask      ? launcher::PLAY
                                  : startMode == "counter" && !ask ? launcher::COUNTER_ONLY
                                                                   : launcher::OTHER_FOLDER;
        bool chosen = !ask && startMode != "ask" && (choice != launcher::PLAY || !gamePath.empty());
        while (!chosen) {
            bool remember = startMode != "ask";
            choice = launcher::startWindow(hwnd, GetModuleHandleW(0), gamePath, remember);
            if (choice == launcher::OTHER_FOLDER) {
                const wstring exe = launcher::ask(hwnd);
                if (!exe.empty()) {
                    gamePath = exe;
                    saveSettings();
                }
                continue;
            }
            if (choice != launcher::NOTHING) {
                startMode = !remember ? "ask" : choice == launcher::PLAY ? "play" : "counter";
                saveSettings();
            }
            chosen = true;
        }
        if (choice == launcher::PLAY) {
            if (!launcher::steamReady()) {
                if (launcher::startSteam()) {
                    writeLog("waiting for Steam");
                    waitForSteam = GetTickCount64() + 120000;
                } else
                    message(L"Start Steam first, then try again.");
            } else
                launch();
        }
        asking = false;
    }

    void launch() {
        waitForSteam = 0;
        findGame();
        if (gameProcess) return;
        if (eacRunning) {
            message(L"Easy Anti-Cheat is still running. Close the game that uses it and try again.");
            return;
        }
        const DWORD error = launcher::run(gamePath);
        writeLog(error ? "could not start the game, error " + std::to_string(error) : "game started");
        if (error)
            message(L"Windows could not start the game (error " + std::to_wstring(error) + L").\n\n" +
                    gamePath);
    }

    void checkSteam(ULONGLONG t) {
        if (!waitForSteam) return;
        if (launcher::steamReady())
            launch();
        else if (t > waitForSteam) {
            waitForSteam = 0;
            writeLog("Steam did not start");
            balloon(6, L"Steam is not ready. Log in to Steam and use Play offline from this icon's menu.");
        }
    }

    bool start() {
        // antivirus may hold the file for a moment
        for (const wchar_t *n : {L"results_a.txt", L"results_b.txt"})
            for (int i = 0;; i++) {
                readFile(dir + L"\\" + n);
                if (!readFailed) break;
                if (i == 30) return false;
                Sleep(100);
            }
        makeBackups();
        storage.read = [](const string &n) { return readFile(dir + L"\\" + ui::W(n)); };
        storage.write = [](const string &n, const string &s) {
            return writeFile(dir + L"\\" + ui::W(n), s, true);
        };
        Data start = storage.open();
        if (start.books.empty() && damaged) { // both files broken, take the newest good backup
            std::vector<wstring> v;
            WIN32_FIND_DATAW f;
            HANDLE h = FindFirstFileW((dir + L"\\backup\\*_results_*.txt").c_str(), &f);
            if (h != INVALID_HANDLE_VALUE) {
                do
                    if (!wcsstr(f.cFileName, L"damaged")) v.push_back(f.cFileName);
                while (FindNextFileW(h, &f));
                FindClose(h);
            }
            std::sort(v.rbegin(), v.rend());
            int64_t best = -1;
            wstring stamp;
            for (auto &n : v) {
                if (!stamp.empty() && n.substr(0, 15) != stamp) break;
                int64_t serial;
                Data d;
                if (save::parse(readFile(dir + L"\\backup\\" + n), serial, d)) {
                    stamp = n.substr(0, 15);
                    if (serial > best) {
                        best = serial;
                        start = std::move(d);
                        storage.serial = serial;
                    }
                }
            }
            if (best >= 0) writeLog("results restored from backup");
        }
        tracker = std::make_unique<Tracker>(std::move(start));
        tracker->log = writeLog;
        return true;
    }

    void detach(const char *why) {
        if (mem.h) {
            writeLog(string("detached: ") + why);
            CloseHandle(mem.h);
        }
        mem.h = 0;
        pid = 0;
        reader.reset();
        gameWnd = 0;
        book = false;
        hasCharacter = false;
        renamed.clear();
        locateSince = 0;
        located = false;
        shownBalloons.clear();
        Snapshot o;
        o.loading = true;
        tracker->step(o, now());
        persist(true);
    }

    void setTip(const wstring &s) {
        if (s == tray.szTip) return;
        lstrcpynW(tray.szTip, s.c_str(), 128);
        tray.uFlags = NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &tray);
    }

    void findGame() {
        HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (s == INVALID_HANDLE_VALUE) return;
        PROCESSENTRY32W e{};
        e.dwSize = sizeof e;
        DWORD p = 0;
        bool guarded = false;
        for (BOOL b = Process32FirstW(s, &e); b; b = Process32NextW(s, &e)) {
            if (!lstrcmpiW(e.szExeFile, L"eldenring.exe")) p = e.th32ProcessID;
            if (!_wcsnicmp(e.szExeFile, L"EasyAntiCheat", 13) ||
                !lstrcmpiW(e.szExeFile, L"start_protected_game.exe"))
                guarded = true;
        }
        CloseHandle(s);
        gameProcess = p;
        if (guarded != eacRunning)
            writeLog(guarded ? "Easy Anti-Cheat is running, not attaching" : "Easy Anti-Cheat is gone");
        eacRunning = guarded;
        if (guarded) {
            if (mem.h) detach("Easy Anti-Cheat");
            setTip(L"Boss Counter: paused, Easy Anti-Cheat is running");
            if (p)
                balloon(1, L"Paused: the game was started with Easy Anti-Cheat. To use the counter, start it "
                           L"offline without anti-cheat.");
            return;
        }
        if (!p) {
            accessDenied = false;
            setTip(L"Boss Counter: waiting for Elden Ring");
            return;
        }
        if (mem.h) return;
        HANDLE h = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, p);
        if (!h) {
            if (!accessDenied)
                writeLog("cannot open the game process, error " + std::to_string(GetLastError()));
            accessDenied = true;
            setTip(L"Boss Counter: game runs as administrator, start the counter the same way");
            balloon(2,
                    L"The game runs as administrator. Close the counter and start it as administrator too.");
            return;
        }
        HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, p);
        if (ms == INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            return;
        }
        MODULEENTRY32W m{};
        m.dwSize = sizeof m;
        base = 0;
        prefix = "";
        string modules;
        wstring exePath;
        for (BOOL b = Module32FirstW(ms, &m); b; b = Module32NextW(ms, &m)) {
            if (!lstrcmpiW(m.szModule, L"eldenring.exe"))
                base = (uint64_t)m.modBaseAddr, exePath = m.szExePath;
            wstring q = m.szExePath;
            CharLowerBuffW(q.data(), (DWORD)q.size());
            if (q.find(L"battleworld") != wstring::npos) prefix = "Battleworld, ";
            if (q.find(L"\\windows\\") == wstring::npos && modules.size() < 1500) {
                for (wchar_t c : wstring(m.szModule)) modules += c < 128 ? (char)c : '?';
                modules += ' ';
            }
        }
        CloseHandle(ms);
        if (!base) {
            CloseHandle(h);
            return;
        }
        mem.h = h;
        pid = p;
        reader = std::make_unique<GameReader>(mem, base);
        reader->log = writeLog;
        locateSince = GetTickCount64();
        nextScan = locateSince + 500;
        string version = "?";
        DWORD z, n = GetFileVersionInfoSizeW(exePath.c_str(), &z);
        if (n) {
            string b(n, 0);
            VS_FIXEDFILEINFO *f;
            UINT l;
            if (GetFileVersionInfoW(exePath.c_str(), 0, n, b.data()) &&
                VerQueryValueW(b.data(), L"\\", (void **)&f, &l))
                version = std::to_string(f->dwFileVersionMS >> 16) + "." +
                          std::to_string(f->dwFileVersionMS & 65535) + "." +
                          std::to_string(f->dwFileVersionLS >> 16);
        }
        writeLog("game " + version + (version == "2.7.2" ? "" : " (untested, expected 2.7.2)") +
                 ", modules: " + modules);
        setTip(version == "2.7.2" ? L"Boss Counter: running"
                                  : L"Boss Counter: game is not 1.17.2, data may be wrong");
        if (version != "2.7.2")
            balloon(3,
                    L"This game version is not 1.17.2. The counter may show wrong data until it is updated.");
    }

    // mod dlls may load late
    void detectMod() {
        HANDLE ms = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
        if (ms == INVALID_HANDLE_VALUE) return;
        MODULEENTRY32W m{};
        m.dwSize = sizeof m;
        for (BOOL b = Module32FirstW(ms, &m); b; b = Module32NextW(ms, &m)) {
            wstring q = m.szExePath;
            CharLowerBuffW(q.data(), (DWORD)q.size());
            if (q.find(L"battleworld") != wstring::npos) prefix = "Battleworld, ";
        }
        CloseHandle(ms);
    }

    static BOOL CALLBACK findWindow(HWND h, LPARAM l) {
        auto a = (App *)l;
        DWORD p;
        GetWindowThreadProcessId(h, &p);
        RECT q;
        if (p == a->pid && IsWindowVisible(h) && !GetWindow(h, GW_OWNER) && GetClientRect(h, &q) &&
            q.right > 300) {
            a->gameWnd = h;
            return FALSE;
        }
        return TRUE;
    }

    static int presses(int k) {
        for (int i = 0; i < 7; i++)
            if (HOTKEYS[i] == k) return InterlockedExchange(&pressCount[i], 0);
        return 0;
    }

    void handleKeys() {
        if (int n = presses(VK_F8)) {
            tracker->data.view = (tracker->data.view + n) % 3;
            tracker->dirty = true;
            const char *op[] = {"Full counter", "Small counter", "Counter hidden"};
            toast = op[tracker->data.view];
            toastUntil = GetTickCount64() + 1500;
        }
        if (presses(VK_F7) & 1) book = !book;
        const int s[] = {VK_PRIOR, VK_NEXT, VK_HOME, VK_END, VK_INSERT};
        int w[5];
        for (int i = 0; i < 5; i++) w[i] = presses(s[i]); // drain them even when the book is closed
        if (!book) return;
        auto k = tracker->book();
        if (!k) return;
        auto v = ui::sorted(*k);
        if (v.empty()) return;
        int i = 0;
        for (size_t j = 0; j < v.size(); j++)
            if (v[j]->first == selected) i = (int)j;
        i += w[1] - w[0];
        i = std::clamp(i, 0, (int)v.size() - 1);
        selected = v[i]->first;
        if (w[3] != w[2]) tracker->adjust(selected, w[3] - w[2], false);
        if (w[4] & 1) tracker->adjust(selected, 0, true);
    }

    void persist(bool force = false) {
        ms_t t = now();
        if (!tracker->dirty && !(tracker->fighting() && std::llabs(t - savedAt) > 5000) && !force) return;
        if (storage.failures && std::llabs(t - savedAt) < 3000 && !force) return;
        savedAt = t;
        if (storage.store(tracker->data))
            tracker->dirty = false;
        else if (storage.failures == 1)
            writeLog("could not save results");
        else if (storage.failures == 10)
            balloon(4, L"Results cannot be saved. Check free disk space and folder permissions.");
    }

    static string js(const string &s) {
        string o = "\"";
        for (char c : s) {
            if (c == '"' || c == '\\') o += '\\';
            if (c == '<') {
                o += "\\x3c";
                continue;
            }
            o += c;
        }
        return o + "\"";
    }

    void writeObs(const std::optional<Card> &k, bool found) {
        string s = "update({game:" + string(found ? "1" : "0") + ",time:" + js(ui::timeText(igt, true)) +
                   ",deaths:" + js(ui::deathsText(tracker->totalDeaths()));
        if (k)
            s += ",boss:" + js(k->shortName) + ",state:" + js(k->state) +
                 ",btime:" + js(ui::timeText(k->time)) + ",bdeaths:" + js(ui::deathsText(k->deaths));
        s += "})\n";
        if (s != lastJs && writeFile(dir + L"\\obs\\state.js", s, false)) lastJs = s;
    }

    void tick() {
        const ULONGLONG t = GetTickCount64();
        if (mem.h && WaitForSingleObject(mem.h, 0) == WAIT_OBJECT_0) {
            detach("game closed");
        }
        checkSteam(t);
        if (t >= nextProcessCheck) {
            nextProcessCheck = t + 2000;
            findGame();
        }
        Snapshot o;
        bool found = mem.h && reader;
        if (found) {
            if (!(located = reader->ready()) || (t - locateSince < 180000 && t >= nextScan)) {
                if (t >= nextScan) {
                    nextScan = t + (located ? 30000 : 3000);
                    bool b = reader->locate();
                    if (b && !located) writeLog("located: " + reader->report());
                    located = b;
                }
            }
            if (located) o = reader->poll();
        }
        if (found && located) {
            if (o.ok && !hasCharacter) detectMod();
            if (!o.save.empty()) o.save = prefix + o.save;
            if (o.igt) igt = *o.igt;
            if (o.ok) hasCharacter = true;
            const bool wasFighting = tracker->fighting();
            tracker->step(o, now());
            if (o.ok && !o.loading && renamed != tracker->character) {
                renamed = tracker->character;
                tracker->rename([this](int32_t id) { return reader->nameOf(id); });
            }
            if (!wasFighting && tracker->fighting()) book = false;
        }
        if (found && (!gameWnd || !IsWindow(gameWnd))) {
            gameWnd = 0;
            EnumWindows(findWindow, (LPARAM)this);
        }
        HWND f = GetForegroundWindow();
        DWORD fp = 0;
        if (f) GetWindowThreadProcessId(f, &fp);
        const bool focused = found && gameWnd && fp == pid && !IsIconic(gameWnd);
        gameFocused = focused;
        if (focused) handleKeys();
        persist();
        auto k = tracker->card();
        writeObs(k, found && hasCharacter);
        if (!focused || !located) {
            if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
            signature = "";
            return;
        }
        RECT q;
        POINT p{0, 0};
        if (!GetClientRect(gameWnd, &q) || !ClientToScreen(gameWnd, &p) || q.right < 300 || q.bottom < 200)
            return;
        paint(p, q.right, q.bottom, o, k, t);
    }

    void paint(POINT p, int w, int h, const Snapshot &o, const std::optional<Card> &k, ULONGLONG t) {
        ui::Model m;
        m.card = k;
        m.view = tracker->data.view;
        m.deaths = tracker->totalDeaths();
        m.igt = igt;
        m.book = book;
        m.k = hasCharacter ? tracker->book() : nullptr;
        m.character = tracker->character;
        m.selected = selected;
        m.inGame = o.ok && !o.loading;
        if (t < toastUntil) m.message = toast;
        string s =
            std::to_string(p.x) + "," + std::to_string(p.y) + "," + std::to_string(w) + "x" +
            std::to_string(h) + "|" + std::to_string(m.view) + std::to_string(m.inGame) +
            std::to_string(m.book) + "|" + m.message + "|" + selected + "|" + std::to_string(m.deaths) + "|" +
            ((m.book || !k) ? std::to_string(igt / 1000) : "") +
            (k ? k->state + k->shortName + std::to_string(k->time / 1000) + "z" + std::to_string(k->deaths)
               : "");
        if (book && m.k)
            for (auto &b : m.k->bosses) s += std::to_string(b.second.deaths) + (b.second.beaten ? "p" : "n");
        if (s == signature) return;
        if (w != bw || h != bh) {
            if (!dc) {
                dc = CreateCompatibleDC(0);
                if (!dc) return;
                oldBitmap = GetCurrentObject(dc, OBJ_BITMAP);
            }
            if (bmp) {
                SelectObject(dc, oldBitmap);
                DeleteObject(bmp);
                bmp = 0;
                pixels = nullptr;
            }
            BITMAPINFO b{};
            b.bmiHeader = {sizeof b.bmiHeader, w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
            bmp = CreateDIBSection(0, &b, DIB_RGB_COLORS, &pixels, 0, 0);
            if (!bmp) {
                bw = 0;
                return;
            }
            SelectObject(dc, bmp);
            bw = w;
            bh = h;
        }
        memset(pixels, 0, (size_t)w * h * 4);
        {
            Bitmap b(w, h, w * 4, PixelFormat32bppPARGB, (BYTE *)pixels);
            Graphics g(&b);
            ui::draw(g, font, w, h, m);
        }
        GdiFlush();
        SIZE z{w, h};
        POINT zeroPt{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        if (!UpdateLayeredWindow(hwnd, 0, &p, &z, dc, &zeroPt, 0, &bf, ULW_ALPHA)) {
            if (++drawFailures == 50)
                writeLog("overlay update failed, error " + std::to_string(GetLastError()));
            return;
        }
        drawFailures = 0;
        signature = s;
        QUERY_USER_NOTIFICATION_STATE qs;
        if (SUCCEEDED(SHQueryUserNotificationState(&qs)) && qs == QUNS_RUNNING_D3D_FULL_SCREEN)
            balloon(5, L"The game is in exclusive fullscreen and hides the counter. Set Screen Mode to "
                       L"Borderless Windowed.");
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
};

static App A;
static UINT taskbarCreated;
static ULONGLONG startedAt;

static LONG WINAPI onCrash(EXCEPTION_POINTERS *e) {
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_EXECUTE_HANDLER;
    char b[120];
    snprintf(
        b, sizeof b, "crash: %08lx at +%llx", e->ExceptionRecord->ExceptionCode,
        (unsigned long long)((uint64_t)e->ExceptionRecord->ExceptionAddress - (uint64_t)GetModuleHandleW(0)));
    writeLog(b);
    if (GetTickCount64() - startedAt > 30000) {
        wchar_t p[1024], c[1100];
        GetModuleFileNameW(0, p, 1024);
        wsprintfW(c, L"\"%s\" -restart", p);
        STARTUPINFOW s{};
        s.cb = sizeof s;
        PROCESS_INFORMATION i;
        if (CreateProcessW(p, c, 0, 0, 0, 0, 0, 0, &s, &i)) {
            CloseHandle(i.hThread);
            CloseHandle(i.hProcess);
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER) {
        try {
            A.tick();
        } catch (const std::exception &e) {
            writeLog(string("exception: ") + e.what());
        } catch (...) {
            writeLog("exception");
        }
        return 0;
    }
    if (m == WM_APP && (l == WM_RBUTTONUP || l == WM_LBUTTONUP)) {
        HMENU q = CreatePopupMenu();
        AppendMenuW(q, MF_STRING, 4, L"Play offline...");
        AppendMenuW(q, MF_SEPARATOR, 0, 0);
        AppendMenuW(q, MF_STRING, 1, L"Open results folder");
        AppendMenuW(q, MF_STRING, 2, L"Open OBS overlay folder");
        AppendMenuW(q, MF_SEPARATOR, 0, 0);
        AppendMenuW(q, MF_STRING, 9, L"Exit");
        POINT p;
        GetCursorPos(&p);
        SetForegroundWindow(h);
        int c = TrackPopupMenu(q, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, h, 0);
        DestroyMenu(q);
        if (c == 1) ShellExecuteW(0, L"open", dir.c_str(), 0, 0, SW_SHOW);
        if (c == 2) ShellExecuteW(0, L"open", (dir + L"\\obs").c_str(), 0, 0, SW_SHOW);
        if (c == 4) A.openStart(true);
        if (c == 9) DestroyWindow(h);
        return 0;
    }
    if (m == WM_APP + 1) {
        A.openStart(w && A.startMode != "play"); // w: the exe was started a second time
        return 0;
    }
    if (m == taskbarCreated && taskbarCreated) {
        A.tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        Shell_NotifyIconW(NIM_ADD, &A.tray);
        return 0;
    }
    if (m == WM_ENDSESSION && w) {
        A.persist(true);
        return 0;
    }
    if (m == WM_CLOSE) {
        DestroyWindow(h);
        return 0;
    }
    if (m == WM_DESTROY) {
        A.persist(true);
        Shell_NotifyIconW(NIM_DELETE, &A.tray);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static string resource(int id) {
    HRSRC r = FindResourceW(0, MAKEINTRESOURCEW(id), RT_RCDATA);
    return r ? string((char *)LockResource(LoadResource(0, r)), SizeofResource(0, r)) : "";
}

static void loadFont(PrivateFontCollection &c, const string &t) {
    static FontFamily f[1];
    int n = 0;
    if (c.AddMemoryFont(t.data(), (int)t.size()) == Ok && c.GetFamilies(1, f, &n) == Ok && n == 1)
        font = &f[0];
    else
        font = new FontFamily(L"Georgia");
}

int WINAPI wWinMain(HINSTANCE in, HINSTANCE, wchar_t *arg, int) {
    CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ULONG_PTR tk;
    GdiplusStartupInput gi;
    GdiplusStartup(&tk, &gi, 0);
    static PrivateFontCollection fonts;
    static string ttf = resource(10);
    loadFont(fonts, ttf);
    startedAt = GetTickCount64();
    const bool restarted = arg && wcsstr(arg, L"-restart");
    HANDLE mutex = CreateMutexW(0, FALSE, L"EldenRingBossCounter");
    if (DWORD x = mutex ? WaitForSingleObject(mutex, restarted ? 8000 : 0) : WAIT_FAILED;
        x != WAIT_OBJECT_0 && x != WAIT_ABANDONED) {
        if (restarted) return 0;
        if (HWND other = FindWindowW(L"EldenRingBossCounter", 0)) {
            DWORD id;
            GetWindowThreadProcessId(other, &id);
            AllowSetForegroundWindow(id);
            PostMessageW(other, WM_APP + 1, 1, 0);
        }
        return 0;
    }
    wchar_t *appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, 0, &appData))) return 1;
    dir = wstring(appData) + L"\\EldenRingBossCounter";
    CreateDirectoryW(dir.c_str(), 0);
    CreateDirectoryW((dir + L"\\obs").c_str(), 0);
    logFile = _wfopen((dir + L"\\log.txt").c_str(), L"ab");
    if (logFile) fseek(logFile, 0, SEEK_END);
    writeLog(restarted ? "started 1.7.2 after a crash" : "started 1.7.2");
    SetUnhandledExceptionFilter(onCrash);
    writeFile(dir + L"\\obs\\overlay.html", resource(11), false);
    writeFile(dir + L"\\obs\\font.ttf", ttf, false);
    WNDCLASSW wc{};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = in;
    wc.lpszClassName = L"EldenRingBossCounter";
    RegisterClassW(&wc);
    A.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
                                 WS_EX_NOACTIVATE,
                             wc.lpszClassName, L"Boss Counter", WS_POPUP, 0, 0, 10, 10, 0, 0, in, 0);
    if (!A.hwnd) return 1;
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    A.tray.cbSize = sizeof A.tray;
    A.tray.hWnd = A.hwnd;
    A.tray.uID = 1;
    A.tray.uCallbackMessage = WM_APP;
    A.tray.hIcon = LoadIconW(in, MAKEINTRESOURCEW(1));
    lstrcpyW(A.tray.szTip, L"Boss Counter: waiting for Elden Ring");
    A.tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    Shell_NotifyIconW(NIM_ADD, &A.tray);
    if (!A.start()) {
        MessageBoxW(0,
                    L"Your results file is locked by another program. Nothing was changed. Close that "
                    L"program or restart Windows, then start the counter again.",
                    L"Boss Counter", MB_ICONWARNING);
        Shell_NotifyIconW(NIM_DELETE, &A.tray);
        return 1;
    }
    CreateThread(0, 0, hotkeyThread, 0, 0, 0);
    SetTimer(A.hwnd, 1, 100, 0);
    A.loadSettings();
    if (!restarted && !(arg && wcsstr(arg, L"-tray"))) PostMessageW(A.hwnd, WM_APP + 1, 0, 0);
    MSG m;
    while (GetMessageW(&m, 0, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    writeLog("exit");
    return 0;
}
