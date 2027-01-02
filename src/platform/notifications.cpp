#include "platform/notifications.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace winlite {
namespace {

constexpr int SQLITE_OK = 0;
constexpr int SQLITE_ROW = 100;
constexpr int SQLITE_OPEN_READONLY = 0x00000001;

using sqlite3 = void;
using sqlite3_stmt = void;

using FnSqliteOpenV2 = int (*)(const char* filename, sqlite3** ppDb, int flags, const char* zVfs);
using FnSqliteClose = int (*)(sqlite3* db);
using FnSqlitePrepareV2 = int (*)(sqlite3* db, const char* zSql, int nByte,
                                  sqlite3_stmt** ppStmt, const char** pzTail);
using FnSqliteStep = int (*)(sqlite3_stmt* stmt);
using FnSqliteFinalize = int (*)(sqlite3_stmt* stmt);
using FnSqliteColumnInt64 = int64_t (*)(sqlite3_stmt* stmt, int iCol);
using FnSqliteColumnText = const unsigned char* (*)(sqlite3_stmt* stmt, int iCol);
using FnSqliteColumnBlob = const void* (*)(sqlite3_stmt* stmt, int iCol);
using FnSqliteColumnBytes = int (*)(sqlite3_stmt* stmt, int iCol);
using FnSqliteBusyTimeout = int (*)(sqlite3* db, int ms);

struct SqliteApi {
    HMODULE mod = nullptr;
    FnSqliteOpenV2 openV2 = nullptr;
    FnSqliteClose close = nullptr;
    FnSqlitePrepareV2 prepareV2 = nullptr;
    FnSqliteStep step = nullptr;
    FnSqliteFinalize finalize = nullptr;
    FnSqliteColumnInt64 columnInt64 = nullptr;
    FnSqliteColumnText columnText = nullptr;
    FnSqliteColumnBlob columnBlob = nullptr;
    FnSqliteColumnBytes columnBytes = nullptr;
    FnSqliteBusyTimeout busyTimeout = nullptr;

    bool load() {
        if (mod) return true;
        wchar_t sysDir[MAX_PATH]{};
        UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
        std::wstring dllPath = (len > 0 && len < MAX_PATH)
            ? (std::wstring(sysDir, len) + L"\\winsqlite3.dll")
            : L"winsqlite3.dll";
        mod = LoadLibraryW(dllPath.c_str());
        if (!mod) return false;

        auto loadProc = [this](auto& outFn, const char* name) {
            FARPROC p = GetProcAddress(mod, name);
            if (!p) {
                outFn = nullptr;
                return;
            }
            std::memcpy(&outFn, &p, sizeof(outFn));
        };
        loadProc(openV2, "sqlite3_open_v2");
        loadProc(close, "sqlite3_close");
        loadProc(prepareV2, "sqlite3_prepare_v2");
        loadProc(step, "sqlite3_step");
        loadProc(finalize, "sqlite3_finalize");
        loadProc(columnInt64, "sqlite3_column_int64");
        loadProc(columnText, "sqlite3_column_text");
        loadProc(columnBlob, "sqlite3_column_blob");
        loadProc(columnBytes, "sqlite3_column_bytes");
        loadProc(busyTimeout, "sqlite3_busy_timeout");

        if (!openV2 || !close || !prepareV2 || !step || !finalize ||
            !columnInt64 || !columnText || !columnBlob || !columnBytes) {
            FreeLibrary(mod);
            mod = nullptr;
            return false;
        }
        return true;
    }

    ~SqliteApi() {
        if (mod) {
            FreeLibrary(mod);
            mod = nullptr;
        }
    }
};

std::wstring utf8ToWide(const char* data, int len) {
    if (!data || len <= 0) return {};
    int wlen = MultiByteToWideChar(CP_UTF8, 0, data, len, nullptr, 0);
    if (wlen <= 0) return {};
    std::wstring out(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, data, len, out.data(), wlen);
    return out;
}

std::string wideToUtf8(const std::wstring& s) {
    if (s.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                  nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                        out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring lowerStr(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

std::wstring trimStr(std::wstring s) {
    size_t a = 0;
    while (a < s.size() && std::iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && std::iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

void appendCodePoint(std::wstring& out, uint32_t cp) {
    if (cp == 0) return;
    if (cp <= 0xFFFF) {
        out.push_back(static_cast<wchar_t>(cp));
    } else if (cp <= 0x10FFFF) {
        cp -= 0x10000;
        out.push_back(static_cast<wchar_t>(0xD800 | (cp >> 10)));
        out.push_back(static_cast<wchar_t>(0xDC00 | (cp & 0x3FF)));
    }
}

std::wstring decodeXmlEntities(const std::wstring& in) {
    std::wstring out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] != L'&') {
            out.push_back(in[i]);
            continue;
        }
        size_t semi = in.find(L';', i + 1);
        if (semi == std::wstring::npos || (semi - i) > 12) {
            out.push_back(in[i]);
            continue;
        }
        std::wstring ent = in.substr(i + 1, semi - i - 1);
        if (ent == L"amp") out.push_back(L'&');
        else if (ent == L"lt") out.push_back(L'<');
        else if (ent == L"gt") out.push_back(L'>');
        else if (ent == L"quot") out.push_back(L'"');
        else if (ent == L"apos") out.push_back(L'\'');
        else if (ent.size() >= 2 && ent[0] == L'#') {
            uint32_t cp = 0;
            bool ok = true;
            if (ent[1] == L'x' || ent[1] == L'X') {
                for (size_t j = 2; j < ent.size(); ++j) {
                    wchar_t c = ent[j];
                    cp <<= 4;
                    if (c >= L'0' && c <= L'9') cp |= static_cast<uint32_t>(c - L'0');
                    else if (c >= L'a' && c <= L'f') cp |= static_cast<uint32_t>(10 + c - L'a');
                    else if (c >= L'A' && c <= L'F') cp |= static_cast<uint32_t>(10 + c - L'A');
                    else { ok = false; break; }
                }
            } else {
                for (size_t j = 1; j < ent.size(); ++j) {
                    wchar_t c = ent[j];
                    if (c >= L'0' && c <= L'9') cp = cp * 10 + static_cast<uint32_t>(c - L'0');
                    else { ok = false; break; }
                }
            }
            if (ok && cp > 0) appendCodePoint(out, cp);
            else out.append(in, i, semi - i + 1);
        } else {
            out.append(in, i, semi - i + 1);
        }
        i = semi;
    }
    return out;
}

bool parseToastPayloadXml(const std::wstring& xml, std::wstring& outTitle, std::wstring& outBody) {
    outTitle.clear();
    outBody.clear();
    if (xml.empty()) return false;

    std::vector<std::wstring> texts;
    const std::wstring xmlLow = lowerStr(xml);
    size_t pos = 0;
    while (pos < xml.size()) {
        size_t tagStart = xmlLow.find(L"<text", pos);
        if (tagStart == std::wstring::npos) break;
        size_t afterName = tagStart + 5;
        if (afterName >= xmlLow.size()) break;
        wchar_t nextCh = xmlLow[afterName];
        if (nextCh != L'>' && nextCh != L'/' && !std::iswspace(nextCh)) {
            pos = afterName;
            continue;
        }
        size_t openEnd = xml.find(L'>', afterName);
        if (openEnd == std::wstring::npos) break;
        if (openEnd > tagStart && xml[openEnd - 1] == L'/') {
            pos = openEnd + 1;
            continue;
        }
        size_t closeStart = xmlLow.find(L"</text>", openEnd + 1);
        if (closeStart == std::wstring::npos) break;

        std::wstring raw = xml.substr(openEnd + 1, closeStart - (openEnd + 1));
        std::wstring clean = trimStr(decodeXmlEntities(raw));
        if (!clean.empty()) {
            texts.push_back(std::move(clean));
        }
        pos = closeStart + 7;
    }

    if (texts.empty()) return false;
    outTitle = texts[0];
    for (size_t i = 1; i < texts.size(); ++i) {
        if (!outBody.empty()) outBody.append(L"  •  ");
        outBody.append(texts[i]);
    }
    return true;
}

bool looksLikeHashOrId(const std::wstring& seg) {
    if (seg.empty()) return true;
    if (seg.size() >= 16) {
        bool allAlnum = true;
        int digits = 0;
        for (wchar_t c : seg) {
            if (!std::iswalnum(c) && c != L'-' && c != L'_') { allAlnum = false; break; }
            if (std::iswdigit(c)) ++digits;
        }
        if (allAlnum && digits >= 3) return true;
    }
    bool allHexDash = true;
    for (wchar_t c : seg) {
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') ||
              (c >= L'A' && c <= L'F') || c == L'-')) {
            allHexDash = false;
            break;
        }
    }
    return allHexDash && seg.size() >= 8;
}

std::wstring friendlyAppNameFromPrimaryId(const std::wstring& primaryId) {
    if (primaryId.empty()) return L"System";
    std::wstring s = primaryId;
    const std::wstring low = lowerStr(s);

    // Explicit well-known mappings for clean labels
    if (low.find(L"discord") != std::wstring::npos) return L"Discord";
    if (low.find(L"firefox") != std::wstring::npos) return L"Firefox";
    if (low.find(L"helium") != std::wstring::npos) return L"Helium";
    if (low.find(L"chrome") != std::wstring::npos) return L"Chrome";
    if (low.find(L"msedge") != std::wstring::npos || low.find(L"microsoft.edge") != std::wstring::npos) return L"Edge";
    if (low.find(L"slack") != std::wstring::npos) return L"Slack";
    if (low.find(L"telegram") != std::wstring::npos) return L"Telegram";
    if (low.find(L"whatsapp") != std::wstring::npos) return L"WhatsApp";
    if (low.find(L"spotify") != std::wstring::npos) return L"Spotify";
    if (low.find(L"steam") != std::wstring::npos) return L"Steam";
    if (low.find(L"vscode") != std::wstring::npos || low.find(L"visualstudiocode") != std::wstring::npos) return L"VS Code";
    if (low.find(L"securityhealth") != std::wstring::npos || low.find(L"windowsdefender") != std::wstring::npos) return L"Windows Security";
    if (low.find(L"windows.systemtoast.bth") != std::wstring::npos) return L"Bluetooth";
    if (low.find(L"windows.systemtoast.lowdisk") != std::wstring::npos) return L"Storage";
    if (low.find(L"windows.systemtoast.wifi") != std::wstring::npos) return L"Network";
    if (low.find(L"windows.systemtoast.winlogon") != std::wstring::npos ||
        low.find(L"windows.systemtoast.security") != std::wstring::npos) return L"Windows";
    if (low.find(L"windows.systemtoast") != std::wstring::npos) return L"System";

    // Handle UWP "PackageFamily_hash!AppId"
    size_t bang = s.find(L'!');
    if (bang != std::wstring::npos) {
        std::wstring right = s.substr(bang + 1);
        std::wstring left = s.substr(0, bang);
        if (!right.empty() && lowerStr(right) != L"app") {
            s = right;
        } else {
            size_t us = left.rfind(L'_');
            s = (us != std::wstring::npos) ? left.substr(0, us) : left;
        }
    }

    // Strip file paths
    size_t slash = s.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        s = s.substr(slash + 1);
    }
    if (s.size() > 4 && lowerStr(s.substr(s.size() - 4)) == L".exe") {
        s.resize(s.size() - 4);
    }

    // Strip trailing "-HEXHASH" (e.g. FirefoxToast-308046B0AF4A39CB)
    size_t dash = s.rfind(L'-');
    if (dash != std::wstring::npos && dash >= 3 && looksLikeHashOrId(s.substr(dash + 1))) {
        s = s.substr(0, dash);
    }

    // Split by '.' and pick the most descriptive non-generic segment
    std::vector<std::wstring> parts;
    size_t start = 0;
    while (start <= s.size()) {
        size_t dot = s.find(L'.', start);
        std::wstring part = (dot == std::wstring::npos) ? s.substr(start) : s.substr(start, dot - start);
        if (!part.empty()) parts.push_back(part);
        if (dot == std::wstring::npos) break;
        start = dot + 1;
    }

    std::wstring picked = s;
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        std::wstring pl = lowerStr(*it);
        if (pl == L"com" || pl == L"org" || pl == L"net" || pl == L"app" ||
            pl == L"desktop" || pl == L"windows" || pl == L"microsoft" ||
            looksLikeHashOrId(*it)) {
            continue;
        }
        picked = *it;
        break;
    }

    picked = trimStr(picked);
    if (picked.empty()) return L"System";
    picked[0] = static_cast<wchar_t>(std::towupper(picked[0]));
    return picked;
}

uint64_t filetimeToShellNowMs(int64_t arrivalFt) {
    uint64_t shellNow = GetTickCount64();
    if (arrivalFt <= 0) return shellNow;
    FILETIME ftNow{};
    GetSystemTimeAsFileTime(&ftNow);
    ULARGE_INTEGER uNow{};
    uNow.LowPart = ftNow.dwLowDateTime;
    uNow.HighPart = ftNow.dwHighDateTime;
    const uint64_t arr = static_cast<uint64_t>(arrivalFt);
    if (uNow.QuadPart <= arr) return shellNow;
    uint64_t ageMs = (uNow.QuadPart - arr) / 10000ULL;
    return (ageMs < shellNow) ? (shellNow - ageMs) : 0;
}

std::wstring getProcessExeBaseName(HWND hwnd) {
    if (!hwnd) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return {};
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};
    wchar_t path[MAX_PATH * 2]{};
    DWORD sz = static_cast<DWORD>(std::size(path));
    std::wstring out;
    if (QueryFullProcessImageNameW(proc, 0, path, &sz) && sz > 0) {
        std::wstring full(path, sz);
        size_t slash = full.find_last_of(L"\\/");
        out = (slash != std::wstring::npos) ? full.substr(slash + 1) : full;
        out = lowerStr(std::move(out));
    }
    CloseHandle(proc);
    return out;
}

bool isNativeNotificationPopupWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    wchar_t cls[96]{};
    int clen = GetClassNameW(hwnd, cls, 95);
    if (clen <= 0) return false;
    if (wcscmp(cls, L"Windows.UI.Core.CoreWindow") != 0) return false;

    wchar_t title[128]{};
    int tlen = GetWindowTextW(hwnd, title, 127);
    if (tlen <= 0) return false;

    const std::wstring titleLow = lowerStr(std::wstring(title, static_cast<size_t>(tlen)));
    const bool isToastTitle =
        titleLow == L"new notification" ||
        titleLow == L"toast notification" ||
        titleLow == L"action center" ||
        titleLow == L"notification center";
    if (!isToastTitle) return false;

    const std::wstring exe = getProcessExeBaseName(hwnd);
    return exe == L"shellexperiencehost.exe" ||
           exe == L"startmenuexperiencehost.exe" ||
           exe == L"shellhost.exe";
}

#ifndef EVENT_OBJECT_UNCLOAKED
#define EVENT_OBJECT_UNCLOAKED 0x8018
#endif

void applyEmptyRgn(HWND hwnd) {
    RECT rc{};
    if (GetWindowRgnBox(hwnd, &rc) == NULLREGION) return;
    HRGN empty = CreateRectRgn(0, 0, 0, 0);
    if (!empty) return;
    if (SetWindowRgn(hwnd, empty, TRUE) == 0) {
        DeleteObject(empty);
    }
}

void clearRgn(HWND hwnd) {
    RECT rc{};
    if (GetWindowRgnBox(hwnd, &rc) != ERROR) {
        SetWindowRgn(hwnd, nullptr, TRUE);
    }
}

void hideNativePopup(HWND hwnd) {
    applyEmptyRgn(hwnd);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW);
}

std::wstring getWpnDirectory() {
    wchar_t localApp[MAX_PATH]{};
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return {};
    return std::wstring(localApp, len) + L"\\Microsoft\\Windows\\Notifications";
}

std::wstring getTempWorkDir() {
    wchar_t tmp[MAX_PATH]{};
    DWORD len = GetTempPathW(MAX_PATH, tmp);
    if (len == 0 || len >= MAX_PATH) return {};
    return std::wstring(tmp, len) + L"winlite-pp-wpn-" + std::to_wstring(GetCurrentProcessId());
}

std::atomic<bool> g_suppressNativeHookEnabled{ false };

void CALLBACK NativeNotifWinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                      LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!g_suppressNativeHookEnabled.load(std::memory_order_relaxed)) return;
    if ((event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_UNCLOAKED ||
         event == EVENT_OBJECT_LOCATIONCHANGE) &&
        (idObject != OBJID_WINDOW || idChild != CHILDID_SELF)) {
        return;
    }
    if (isNativeNotificationPopupWindow(hwnd)) {
        hideNativePopup(hwnd);
    }
}

} // namespace

struct WindowsNotificationService::Impl {
    HWND notifyHwnd = nullptr;
    UINT notifyMsg = 0;

    std::atomic<bool> running{ false };
    std::atomic<bool> captureEnabled{ true };
    std::atomic<bool> suppressEnabled{ true };
    HANDLE stopEvent = nullptr;
    std::thread worker;

    HWINEVENTHOOK hookShow = nullptr;
    HWINEVENTHOOK hookUncloak = nullptr;
    HWINEVENTHOOK hookLoc = nullptr;
    HWINEVENTHOOK hookFg = nullptr;

    std::mutex queueMutex;
    std::vector<WindowsNotification> queue;

    // Keyed by Windows Notification Id -> last seen Order
    std::unordered_map<int64_t, int64_t> seenOrders;
    bool initialScanDone = false;

    std::wstring wpnDir;
    std::wstring tempDir;
    SqliteApi sqlite;

    uint64_t lastDbWriteStamp = 0;

    uint64_t computeSourceStamp() const {
        auto stampFile = [](const std::wstring& path) -> uint64_t {
            WIN32_FILE_ATTRIBUTE_DATA fad{};
            if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return 0;
            uint64_t wt = (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
                          static_cast<uint64_t>(fad.ftLastWriteTime.dwLowDateTime);
            uint64_t sz = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) |
                          static_cast<uint64_t>(fad.nFileSizeLow);
            return wt ^ (sz * 0x9E3779B97F4A7C15ULL);
        };
        uint64_t s1 = stampFile(wpnDir + L"\\wpndatabase.db");
        uint64_t s2 = stampFile(wpnDir + L"\\wpndatabase.db-wal");
        return s1 ^ (s2 * 0xBF58476D1CE4E5B9ULL + 0x9E3779B97F4A7C15ULL);
    }

    bool copyDbSnapshot(std::wstring& outDbPath) const {
        std::error_code ec;
        std::filesystem::create_directories(tempDir, ec);
        const std::wstring srcDb = wpnDir + L"\\wpndatabase.db";
        if (GetFileAttributesW(srcDb.c_str()) == INVALID_FILE_ATTRIBUTES) {
            return false;
        }
        outDbPath = tempDir + L"\\wpndatabase.db";
        const std::wstring dstWal = outDbPath + L"-wal";
        const std::wstring dstShm = outDbPath + L"-shm";
        DeleteFileW(outDbPath.c_str());
        DeleteFileW(dstWal.c_str());
        DeleteFileW(dstShm.c_str());

        if (!CopyFileW(srcDb.c_str(), outDbPath.c_str(), FALSE)) {
            return false;
        }
        const std::wstring srcWal = srcDb + L"-wal";
        if (GetFileAttributesW(srcWal.c_str()) != INVALID_FILE_ATTRIBUTES) {
            CopyFileW(srcWal.c_str(), dstWal.c_str(), FALSE);
        }
        const std::wstring srcShm = srcDb + L"-shm";
        if (GetFileAttributesW(srcShm.c_str()) != INVALID_FILE_ATTRIBUTES) {
            CopyFileW(srcShm.c_str(), dstShm.c_str(), FALSE);
        }
        return true;
    }

    void cleanupTempFiles() const {
        if (tempDir.empty()) return;
        const std::wstring dstDb = tempDir + L"\\wpndatabase.db";
        DeleteFileW(dstDb.c_str());
        DeleteFileW((dstDb + L"-wal").c_str());
        DeleteFileW((dstDb + L"-shm").c_str());
    }

    void scanOnce(bool isInitial) {
        if (!captureEnabled.load(std::memory_order_relaxed)) return;
        if (!sqlite.mod && !sqlite.load()) return;

        const uint64_t stamp = computeSourceStamp();
        if (!isInitial && stamp == lastDbWriteStamp) return;

        std::wstring snapPath;
        if (!copyDbSnapshot(snapPath)) return;

        std::string snapUtf8 = wideToUtf8(snapPath);
        sqlite3* db = nullptr;
        int rc = sqlite.openV2(snapUtf8.c_str(), &db, SQLITE_OPEN_READONLY, nullptr);
        if (rc != SQLITE_OK || !db) {
            if (db) sqlite.close(db);
            cleanupTempFiles();
            return;
        }
        if (sqlite.busyTimeout) {
            sqlite.busyTimeout(db, 200);
        }

        static constexpr const char* kQuery =
            "SELECT n.[Id], n.[Order], h.[PrimaryId], n.[Payload], n.[ArrivalTime], n.[ExpiryTime] "
            "FROM [Notification] n "
            "LEFT JOIN [NotificationHandler] h ON h.[RecordId] = n.[HandlerId] "
            "WHERE n.[Type] = 'toast' "
            "ORDER BY n.[Order] ASC;";

        sqlite3_stmt* stmt = nullptr;
        std::vector<WindowsNotification> discovered;
        bool queryOk = false;

        if (sqlite.prepareV2(db, kQuery, -1, &stmt, nullptr) == SQLITE_OK && stmt) {
            queryOk = true;
            FILETIME ftNow{};
            GetSystemTimeAsFileTime(&ftNow);
            ULARGE_INTEGER uNow{};
            uNow.LowPart = ftNow.dwLowDateTime;
            uNow.HighPart = ftNow.dwHighDateTime;

            while (sqlite.step(stmt) == SQLITE_ROW) {
                const int64_t id = sqlite.columnInt64(stmt, 0);
                const int64_t order = sqlite.columnInt64(stmt, 1);

                auto it = seenOrders.find(id);
                if (it != seenOrders.end() && it->second >= order) {
                    continue;
                }
                seenOrders[id] = order;

                const int64_t expiryFt = sqlite.columnInt64(stmt, 5);
                if (expiryFt > 0 && static_cast<uint64_t>(expiryFt) < uNow.QuadPart) {
                    continue;
                }

                const unsigned char* appUtf8 = sqlite.columnText(stmt, 2);
                const int appBytes = sqlite.columnBytes(stmt, 2);
                const std::wstring appId = appUtf8
                    ? utf8ToWide(reinterpret_cast<const char*>(appUtf8), appBytes)
                    : std::wstring{};

                const void* blob = sqlite.columnBlob(stmt, 3);
                const int blobBytes = sqlite.columnBytes(stmt, 3);
                const std::wstring payloadXml = (blob && blobBytes > 0)
                    ? utf8ToWide(reinterpret_cast<const char*>(blob), blobBytes)
                    : std::wstring{};

                std::wstring title;
                std::wstring body;
                if (!parseToastPayloadXml(payloadXml, title, body)) {
                    continue;
                }

                const int64_t arrivalFt = sqlite.columnInt64(stmt, 4);

                WindowsNotification wn;
                wn.id = id;
                wn.order = order;
                wn.appId = appId;
                wn.appName = friendlyAppNameFromPrimaryId(appId);
                wn.title = std::move(title);
                wn.body = std::move(body);
                wn.timestampMs = filetimeToShellNowMs(arrivalFt);
                wn.isInitialBacklog = isInitial;
                discovered.push_back(std::move(wn));
            }
            sqlite.finalize(stmt);
        }

        sqlite.close(db);
        cleanupTempFiles();
        if (queryOk) {
            lastDbWriteStamp = stamp;
        }

        // Keep seenOrders bounded
        if (seenOrders.size() > 512) {
            seenOrders.clear();
        }

        if (!discovered.empty()) {
            {
                std::lock_guard<std::mutex> lock(queueMutex);
                for (auto& wn : discovered) {
                    queue.push_back(std::move(wn));
                }
            }
            if (notifyHwnd && notifyMsg != 0) {
                PostMessageW(notifyHwnd, notifyMsg, 0, 0);
            }
        }
    }

    void threadMain() {
        scanOnce(true);
        initialScanDone = true;

        HANDLE dirChange = INVALID_HANDLE_VALUE;
        if (!wpnDir.empty()) {
            dirChange = FindFirstChangeNotificationW(
                wpnDir.c_str(), FALSE,
                FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_FILE_NAME);
        }

        while (running.load(std::memory_order_acquire)) {
            if (dirChange != INVALID_HANDLE_VALUE) {
                HANDLE waitHandles[2] = { stopEvent, dirChange };
                DWORD res = WaitForMultipleObjects(2, waitHandles, FALSE, 500);
                if (res == WAIT_OBJECT_0) break;
                if (res == WAIT_OBJECT_0 + 1) {
                    // Brief coalesce so SQLite finishes flushing the WAL frame
                    if (WaitForSingleObject(stopEvent, 80) == WAIT_OBJECT_0) break;
                    scanOnce(false);
                    FindNextChangeNotification(dirChange);
                } else if (res == WAIT_TIMEOUT) {
                    scanOnce(false);
                }
            } else {
                if (WaitForSingleObject(stopEvent, 500) == WAIT_OBJECT_0) break;
                scanOnce(false);
            }
        }

        if (dirChange != INVALID_HANDLE_VALUE) {
            FindCloseChangeNotification(dirChange);
        }
        std::error_code ec;
        if (!tempDir.empty()) {
            cleanupTempFiles();
            std::filesystem::remove_all(tempDir, ec);
        }
    }

    void installSuppressionHooks() {
        if (hookShow) return;
        hookShow = SetWinEventHook(
            EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW,
            nullptr, NativeNotifWinEventProc, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        hookUncloak = SetWinEventHook(
            EVENT_OBJECT_UNCLOAKED, EVENT_OBJECT_UNCLOAKED,
            nullptr, NativeNotifWinEventProc, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        hookLoc = SetWinEventHook(
            EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE,
            nullptr, NativeNotifWinEventProc, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        hookFg = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
            nullptr, NativeNotifWinEventProc, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }

    void restoreNativeNotificationWindows() {
        EnumWindows([](HWND hwnd, LPARAM) -> BOOL {
            if (isNativeNotificationPopupWindow(hwnd)) {
                clearRgn(hwnd);
            }
            return TRUE;
        }, 0);
    }

    void removeSuppressionHooks() {
        if (hookShow)    { UnhookWinEvent(hookShow);    hookShow = nullptr; }
        if (hookUncloak) { UnhookWinEvent(hookUncloak); hookUncloak = nullptr; }
        if (hookLoc)     { UnhookWinEvent(hookLoc);     hookLoc = nullptr; }
        if (hookFg)      { UnhookWinEvent(hookFg);      hookFg = nullptr; }
        restoreNativeNotificationWindows();
    }
};

WindowsNotificationService::WindowsNotificationService()
    : impl_(std::make_unique<Impl>()) {}

WindowsNotificationService::~WindowsNotificationService() {
    stop();
}

bool WindowsNotificationService::start(HWND notifyHwnd, UINT notifyMsg,
                                       bool captureEnabled, bool suppressNativeEnabled) {
    stop();
    impl_->notifyHwnd = notifyHwnd;
    impl_->notifyMsg = notifyMsg;
    impl_->captureEnabled.store(captureEnabled, std::memory_order_relaxed);
    impl_->suppressEnabled.store(suppressNativeEnabled, std::memory_order_relaxed);
    g_suppressNativeHookEnabled.store(suppressNativeEnabled, std::memory_order_relaxed);

    impl_->wpnDir = getWpnDirectory();
    impl_->tempDir = getTempWorkDir();
    impl_->stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!impl_->stopEvent) return false;

    if (suppressNativeEnabled) {
        impl_->installSuppressionHooks();
        hideNativeNotificationWindowsNow();
    }

    impl_->running.store(true, std::memory_order_release);
    impl_->worker = std::thread([this]() { impl_->threadMain(); });
    return true;
}

void WindowsNotificationService::stop() {
    g_suppressNativeHookEnabled.store(false, std::memory_order_relaxed);
    impl_->removeSuppressionHooks();

    if (impl_->running.exchange(false, std::memory_order_acq_rel)) {
        if (impl_->stopEvent) SetEvent(impl_->stopEvent);
        if (impl_->worker.joinable()) impl_->worker.join();
    }
    if (impl_->stopEvent) {
        CloseHandle(impl_->stopEvent);
        impl_->stopEvent = nullptr;
    }
}

void WindowsNotificationService::setCaptureEnabled(bool enabled) {
    impl_->captureEnabled.store(enabled, std::memory_order_relaxed);
}

void WindowsNotificationService::setSuppressNativeEnabled(bool enabled) {
    impl_->suppressEnabled.store(enabled, std::memory_order_relaxed);
    g_suppressNativeHookEnabled.store(enabled, std::memory_order_relaxed);
    if (enabled) {
        impl_->installSuppressionHooks();
        hideNativeNotificationWindowsNow();
    } else {
        impl_->removeSuppressionHooks();
    }
}

std::vector<WindowsNotification> WindowsNotificationService::drainPending() {
    std::vector<WindowsNotification> out;
    std::lock_guard<std::mutex> lock(impl_->queueMutex);
    out.swap(impl_->queue);
    return out;
}

void WindowsNotificationService::hideNativeNotificationWindowsNow() {
    EnumWindows([](HWND hwnd, LPARAM) -> BOOL {
        if (isNativeNotificationPopupWindow(hwnd)) {
            hideNativePopup(hwnd);
        }
        return TRUE;
    }, 0);
}

} // namespace winlite
