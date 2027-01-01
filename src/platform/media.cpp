#include "platform/media.hpp"

#include <asyncinfo.h>
#include <inspectable.h>
#include <objbase.h>
#include <roapi.h>
#include <winhttp.h>
#include <winstring.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

namespace winlite {

// Kept outside an anonymous namespace so GCC -O2 does not devirtualize
// external WinRT COM interface pointers into __cxa_pure_virtual calls.
namespace smtc_abi {

struct ISmtcManagerStatics : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RequestAsync(IInspectable** operation) = 0;
};

struct ISmtcSessionPlaybackInfo : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Controls(IInspectable** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PlaybackStatus(int* value) = 0;
};

struct ISmtcSessionTimeline : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_StartTime(INT64* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_EndTime(INT64* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_MinSeekTime(INT64* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_MaxSeekTime(INT64* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Position(INT64* value) = 0;
};

struct ISmtcMediaProperties : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Title(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Subtitle(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AlbumArtist(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Artist(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AlbumTitle(HSTRING* value) = 0;
};

struct ISmtcSession : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_SourceAppUserModelId(HSTRING* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryGetMediaPropertiesAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTimelineProperties(ISmtcSessionTimeline** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPlaybackInfo(ISmtcSessionPlaybackInfo** result) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryPlayAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryPauseAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryStopAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryRecordAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryFastForwardAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryRewindAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TrySkipNextAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TrySkipPreviousAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangeChannelUpAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangeChannelDownAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryTogglePlayPauseAsync(IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangeAutoRepeatModeAsync(int mode, IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangePlaybackRateAsync(double rate, IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangeShuffleActiveAsync(boolean active, IInspectable** operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryChangePlaybackPositionAsync(INT64 posTicks, IInspectable** operation) = 0;
};

struct ISmtcManager : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSession(ISmtcSession** result) = 0;
};

// IAsyncOperation<T> shares slot 8 = GetResults(out T*) right after put_Completed/get_Completed
struct IAsyncOpRaw : public IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown** handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(void** result) = 0;
};

} // namespace smtc_abi

using smtc_abi::ISmtcManagerStatics;
using smtc_abi::ISmtcSessionPlaybackInfo;
using smtc_abi::ISmtcSessionTimeline;
using smtc_abi::ISmtcMediaProperties;
using smtc_abi::ISmtcSession;
using smtc_abi::ISmtcManager;
using smtc_abi::IAsyncOpRaw;

namespace {

// Exact Win10 19044 SMTC WinRT interface GUIDs (verified against Windows.Media.winmd)
const IID kIidSmtcManagerStatics = {
    0x2050c4ee, 0x11a0, 0x57de, { 0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45 }
};
const IID kIidAsyncInfo = {
    0x00000036, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 }
};

std::wstring hstringToWstring(HSTRING hs) {
    if (!hs) return {};
    UINT32 len = 0;
    const wchar_t* buf = WindowsGetStringRawBuffer(hs, &len);
    if (!buf || len == 0) return {};
    return std::wstring(buf, len);
}

bool waitAsyncOp(IInspectable* op, DWORD timeoutMs = 1500) {
    if (!op) return false;
    IAsyncInfo* info = nullptr;
    if (FAILED(op->QueryInterface(kIidAsyncInfo, reinterpret_cast<void**>(&info))) || !info) {
        return false;
    }
    DWORD elapsed = 0;
    AsyncStatus st = Started;
    while (elapsed < timeoutMs) {
        if (FAILED(info->get_Status(&st))) {
            info->Release();
            return false;
        }
        if (st != Started) break;
        Sleep(10);
        elapsed += 10;
    }
    info->Release();
    return st == Completed;
}

template <typename T>
T* getAsyncOpObjectResult(IInspectable* op, DWORD timeoutMs = 1500) {
    if (!waitAsyncOp(op, timeoutMs)) return nullptr;
    void* res = nullptr;
    auto* raw = reinterpret_cast<IAsyncOpRaw*>(op);
    if (SUCCEEDED(raw->GetResults(&res)) && res) {
        return reinterpret_cast<T*>(res);
    }
    return nullptr;
}

void sendMediaKey(WORD vk) {
    INPUT inputs[2] = {};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = vk;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = vk;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

bool fallbackFindPlayerWindow(MediaInfo& out) {
    struct SearchCtx {
        bool found = false;
        MediaInfo info;
    } ctx;

    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<SearchCtx*>(lParam);
        if (!IsWindowVisible(hwnd)) return TRUE;
        wchar_t buf[256] = {};
        int len = GetWindowTextW(hwnd, buf, 255);
        if (len <= 0) return TRUE;
        std::wstring title(buf, len);
        std::wstring lower = title;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);

        if (lower.find(L"vlc media player") != std::wstring::npos) {
            c->found = true;
            c->info.available = true;
            c->info.sourceApp = L"VLC";
            size_t dash = title.rfind(L" - VLC");
            c->info.title = (dash != std::wstring::npos) ? title.substr(0, dash) : title;
            return FALSE;
        }
        if (lower.find(L" - mpv") != std::wstring::npos) {
            c->found = true;
            c->info.available = true;
            c->info.sourceApp = L"mpv";
            size_t dash = title.rfind(L" - mpv");
            c->info.title = (dash != std::wstring::npos) ? title.substr(0, dash) : title;
            return FALSE;
        }
        if (lower.find(L"spotify") != std::wstring::npos && title.find(L" - ") != std::wstring::npos) {
            c->found = true;
            c->info.available = true;
            c->info.sourceApp = L"Spotify";
            size_t dash = title.find(L" - ");
            c->info.artist = title.substr(0, dash);
            c->info.title = title.substr(dash + 3);
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (ctx.found) {
        out = std::move(ctx.info);
        return true;
    }
    return false;
}

bool mediaInfoEqual(const MediaInfo& a, const MediaInfo& b) {
    return a.available == b.available &&
           a.playing == b.playing &&
           a.title == b.title &&
           a.artist == b.artist &&
           a.album == b.album &&
           a.sourceApp == b.sourceApp &&
           std::abs(a.positionSec - b.positionSec) < 0.8 &&
           std::abs(a.durationSec - b.durationSec) < 0.8;
}

// ---------- Weather helpers ----------

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::wstring urlEncode(const std::wstring& input) {
    std::string utf8 = wideToUtf8(input);
    std::wstring out;
    const wchar_t* hex = L"0123456789ABCDEF";
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<wchar_t>(c));
        } else if (c == ' ') {
            out += L"%20";
        } else {
            out.push_back(L'%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

std::wstring getWeatherCachePath() {
    wchar_t profile[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH) == 0) return {};
    return std::wstring(profile) + L"\\.config\\winlite-pp\\weather.json";
}

std::string extractJsonStringAfter(const std::string& json, const std::string& key, size_t startPos = 0) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle, startPos);
    if (pos == std::string::npos) return {};
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return {};
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
    if (pos >= json.size()) return {};
    if (json[pos] == '"') {
        ++pos;
        std::string val;
        while (pos < json.size() && json[pos] != '"') {
            if (json[pos] == '\\' && pos + 1 < json.size()) {
                ++pos;
                val.push_back(json[pos]);
            } else {
                val.push_back(json[pos]);
            }
            ++pos;
        }
        return val;
    }
    // Numeric fallback
    size_t end = pos;
    while (end < json.size() && (std::isdigit(static_cast<unsigned char>(json[end])) || json[end] == '-' || json[end] == '.')) ++end;
    return json.substr(pos, end - pos);
}

float parseFloatOr(const std::string& s, float fallback = 0.0f) {
    if (s.empty()) return fallback;
    try { return std::stof(s); } catch (...) { return fallback; }
}

int parseIntOr(const std::string& s, int fallback = 0) {
    if (s.empty()) return fallback;
    try { return std::stoi(s); } catch (...) { return fallback; }
}

WeatherIconKind mapWwoCode(int code) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    bool isNight = (st.wHour < 6 || st.wHour >= 19);

    switch (code) {
        case 113: return isNight ? WeatherIconKind::ClearNight : WeatherIconKind::ClearDay;
        case 116: return WeatherIconKind::PartlyCloudy;
        case 119:
        case 122: return WeatherIconKind::Cloudy;
        case 143:
        case 248:
        case 260: return WeatherIconKind::Fog;
        case 200:
        case 386:
        case 389:
        case 392:
        case 395: return WeatherIconKind::Storm;
        case 179:
        case 182:
        case 185:
        case 227:
        case 230:
        case 323:
        case 326:
        case 329:
        case 332:
        case 335:
        case 338:
        case 368:
        case 371:
        case 374:
        case 377: return WeatherIconKind::Snow;
        default:
            if (code >= 176 && code <= 365) return WeatherIconKind::Rain;
            return WeatherIconKind::Unknown;
    }
}

bool parseWttrJson(const std::string& json, WeatherInfo& out, int* outCode = nullptr) {
    size_t curPos = json.find("\"current_condition\"");
    if (curPos == std::string::npos) return false;

    std::string tempS = extractJsonStringAfter(json, "temp_C", curPos);
    if (tempS.empty()) return false;

    out.tempC = parseFloatOr(tempS);
    out.feelsLikeC = parseFloatOr(extractJsonStringAfter(json, "FeelsLikeC", curPos), out.tempC);
    out.humidity = parseIntOr(extractJsonStringAfter(json, "humidity", curPos));
    out.windKmh = parseFloatOr(extractJsonStringAfter(json, "windspeedKmph", curPos));

    int code = parseIntOr(extractJsonStringAfter(json, "weatherCode", curPos), 113);
    if (outCode) *outCode = code;
    out.iconKind = mapWwoCode(code);

    size_t descPos = json.find("\"weatherDesc\"", curPos);
    if (descPos != std::string::npos) {
        out.condition = utf8ToWide(extractJsonStringAfter(json, "value", descPos));
    }

    size_t areaPos = json.find("\"nearest_area\"", 0);
    if (areaPos != std::string::npos) {
        size_t namePos = json.find("\"areaName\"", areaPos);
        if (namePos != std::string::npos) {
            out.city = utf8ToWide(extractJsonStringAfter(json, "value", namePos));
        }
    }

    size_t wPos = json.find("\"weather\"", 0);
    if (wPos != std::string::npos) {
        out.highC = parseFloatOr(extractJsonStringAfter(json, "maxtempC", wPos), out.tempC);
        out.lowC = parseFloatOr(extractJsonStringAfter(json, "mintempC", wPos), out.tempC);
    }

    out.available = true;
    out.loading = false;
    out.updatedAtMs = GetTickCount64();
    return true;
}

std::string httpGetHttps(const std::wstring& host, const std::wstring& path) {
    HINTERNET hSession = WinHttpOpen(L"WinLitePP/1.0",
                                     WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return {};

    WinHttpSetTimeouts(hSession, 4000, 4000, 5000, 6000);

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return {};
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return {};
    }

    std::string body;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                           WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
        if (status >= 200 && status < 300) {
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0 && body.size() < 262144) {
                std::vector<char> chunk(avail);
                DWORD read = 0;
                if (WinHttpReadData(hRequest, chunk.data(), avail, &read) && read > 0) {
                    body.append(chunk.data(), read);
                } else {
                    break;
                }
            }
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return body;
}

std::string escapeJsonStr(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out.push_back(' ');
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

void saveWeatherCache(const WeatherInfo& info, int weatherCode) {
    std::wstring path = getWeatherCachePath();
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::path p(path);
    std::filesystem::create_directories(p.parent_path(), ec);

    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return;
    // Persist only the minimal fields needed by parseWttrJson (omit raw IP/request/lat/lon metadata).
    // File mtime tracks the 30-min TTL.
    f << "{\n"
      << "  \"current_condition\": [{\n"
      << "    \"temp_C\": \"" << info.tempC << "\",\n"
      << "    \"FeelsLikeC\": \"" << info.feelsLikeC << "\",\n"
      << "    \"humidity\": \"" << info.humidity << "\",\n"
      << "    \"windspeedKmph\": \"" << info.windKmh << "\",\n"
      << "    \"weatherCode\": \"" << weatherCode << "\",\n"
      << "    \"weatherDesc\": [{ \"value\": \"" << escapeJsonStr(wideToUtf8(info.condition)) << "\" }]\n"
      << "  }],\n"
      << "  \"nearest_area\": [{ \"areaName\": [{ \"value\": \"" << escapeJsonStr(wideToUtf8(info.city)) << "\" }] }],\n"
      << "  \"weather\": [{ \"maxtempC\": \"" << info.highC << "\", \"mintempC\": \"" << info.lowC << "\" }]\n"
      << "}\n";
}

bool loadWeatherCache(WeatherInfo& out, bool& isFresh) {
    isFresh = false;
    std::wstring path = getWeatherCachePath();
    if (path.empty()) return false;

    std::error_code ec;
    std::filesystem::path p(path);
    if (!std::filesystem::exists(p, ec)) return false;

    auto mtime = std::filesystem::last_write_time(p, ec);
    if (!ec) {
        auto now = std::filesystem::file_time_type::clock::now();
        auto ageMin = std::chrono::duration_cast<std::chrono::minutes>(now - mtime).count();
        isFresh = (ageMin >= 0 && ageMin < 30);
    }

    std::ifstream f(p, std::ios::binary);
    if (!f.is_open()) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    return parseWttrJson(ss.str(), out);
}

} // namespace

// ============================================================================
// MediaService
// ============================================================================

struct MediaService::Impl {
    mutable std::mutex mutex;
    MediaInfo info;
    ChangeCallback onChange;

    std::atomic<bool> running{ false };
    std::atomic<int> pendingCmd{ 0 }; // 1=playPause, 2=next, 3=prev, 4=seek
    std::atomic<double> pendingSeekSec{ 0.0 };
    std::thread worker;
    std::mutex cvMutex;
    std::condition_variable cv;

    ISmtcManager* manager = nullptr;
    bool roInited = false;

    bool ensureSmtcManager() {
        if (manager) return true;
        if (!roInited) {
            HRESULT hr = RoInitialize(RO_INIT_MULTITHREADED);
            if (hr == S_OK || hr == S_FALSE || hr == RPC_E_CHANGED_MODE) {
                roInited = true;
            } else {
                return false;
            }
        }

        const wchar_t* className = L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
        HSTRING hsClass = nullptr;
        if (FAILED(WindowsCreateString(className, static_cast<UINT32>(wcslen(className)), &hsClass))) {
            return false;
        }

        ISmtcManagerStatics* statics = nullptr;
        HRESULT hr = RoGetActivationFactory(hsClass, kIidSmtcManagerStatics, reinterpret_cast<void**>(&statics));
        WindowsDeleteString(hsClass);
        if (FAILED(hr) || !statics) return false;

        IInspectable* op = nullptr;
        hr = statics->RequestAsync(&op);
        statics->Release();
        if (FAILED(hr) || !op) return false;

        manager = getAsyncOpObjectResult<ISmtcManager>(op, 2000);
        op->Release();
        return manager != nullptr;
    }

    bool pollSmtc(MediaInfo& out) {
        if (!ensureSmtcManager()) return false;

        ISmtcSession* session = nullptr;
        if (FAILED(manager->GetCurrentSession(&session)) || !session) {
            return false;
        }

        out.available = true;

        HSTRING hsApp = nullptr;
        if (SUCCEEDED(session->get_SourceAppUserModelId(&hsApp)) && hsApp) {
            out.sourceApp = hstringToWstring(hsApp);
            WindowsDeleteString(hsApp);
            // Strip .exe suffix if present for cleaner display
            if (out.sourceApp.size() > 4) {
                std::wstring tail = out.sourceApp.substr(out.sourceApp.size() - 4);
                std::transform(tail.begin(), tail.end(), tail.begin(), ::towlower);
                if (tail == L".exe") out.sourceApp.resize(out.sourceApp.size() - 4);
            }
        }

        ISmtcSessionPlaybackInfo* pb = nullptr;
        if (SUCCEEDED(session->GetPlaybackInfo(&pb)) && pb) {
            int status = 0;
            if (SUCCEEDED(pb->get_PlaybackStatus(&status))) {
                out.playing = (status == 4); // Playing == 4, Paused == 5
            }
            pb->Release();
        }

        ISmtcSessionTimeline* tl = nullptr;
        if (SUCCEEDED(session->GetTimelineProperties(&tl)) && tl) {
            INT64 startT = 0, endT = 0, posT = 0;
            tl->get_StartTime(&startT);
            tl->get_EndTime(&endT);
            tl->get_Position(&posT);
            out.durationSec = static_cast<double>(std::max<INT64>(0, endT - startT)) / 10000000.0;
            out.positionSec = static_cast<double>(std::max<INT64>(0, posT - startT)) / 10000000.0;
            tl->Release();
        }

        IInspectable* propOp = nullptr;
        if (SUCCEEDED(session->TryGetMediaPropertiesAsync(&propOp)) && propOp) {
            ISmtcMediaProperties* props = getAsyncOpObjectResult<ISmtcMediaProperties>(propOp, 1000);
            propOp->Release();
            if (props) {
                HSTRING hsTitle = nullptr, hsArtist = nullptr, hsAlbum = nullptr;
                if (SUCCEEDED(props->get_Title(&hsTitle)) && hsTitle) {
                    out.title = hstringToWstring(hsTitle);
                    WindowsDeleteString(hsTitle);
                }
                if (SUCCEEDED(props->get_Artist(&hsArtist)) && hsArtist) {
                    out.artist = hstringToWstring(hsArtist);
                    WindowsDeleteString(hsArtist);
                }
                if (SUCCEEDED(props->get_AlbumTitle(&hsAlbum)) && hsAlbum) {
                    out.album = hstringToWstring(hsAlbum);
                    WindowsDeleteString(hsAlbum);
                }
                props->Release();
            }
        }

        session->Release();
        return !out.title.empty() || !out.artist.empty() || out.playing;
    }

    bool execCommandOnSmtc(int cmd, double seekSec) {
        if (!ensureSmtcManager()) return false;
        ISmtcSession* session = nullptr;
        if (FAILED(manager->GetCurrentSession(&session)) || !session) return false;

        IInspectable* op = nullptr;
        HRESULT hr = E_FAIL;
        switch (cmd) {
            case 1: hr = session->TryTogglePlayPauseAsync(&op); break;
            case 2: hr = session->TrySkipNextAsync(&op); break;
            case 3: hr = session->TrySkipPreviousAsync(&op); break;
            case 4: hr = session->TryChangePlaybackPositionAsync(static_cast<INT64>(seekSec * 10000000.0), &op); break;
            default: break;
        }
        session->Release();
        if (op) op->Release();
        return SUCCEEDED(hr);
    }

    void pollOnce() {
        MediaInfo fresh;
        bool ok = pollSmtc(fresh);
        if (!ok) {
            fallbackFindPlayerWindow(fresh);
        }

        MediaInfo snap;
        ChangeCallback cbCopy;
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            changed = !mediaInfoEqual(info, fresh);
            info = fresh;
            snap = info;
            cbCopy = onChange;
        }
        if (changed && cbCopy) {
            cbCopy(snap);
        }
    }

    void workerLoop() {
        while (running.load(std::memory_order_acquire)) {
            int cmd = pendingCmd.exchange(0, std::memory_order_acq_rel);
            if (cmd != 0) {
                double seekS = pendingSeekSec.load(std::memory_order_acquire);
                if (!execCommandOnSmtc(cmd, seekS)) {
                    if (cmd == 1) sendMediaKey(VK_MEDIA_PLAY_PAUSE);
                    else if (cmd == 2) sendMediaKey(VK_MEDIA_NEXT_TRACK);
                    else if (cmd == 3) sendMediaKey(VK_MEDIA_PREV_TRACK);
                }
                Sleep(120);
            }

            pollOnce();

            std::unique_lock<std::mutex> lock(cvMutex);
            cv.wait_for(lock, std::chrono::milliseconds(1500), [this] {
                return !running.load(std::memory_order_acquire) ||
                       pendingCmd.load(std::memory_order_acquire) != 0;
            });
        }

        if (manager) {
            manager->Release();
            manager = nullptr;
        }
        if (roInited) {
            RoUninitialize();
            roInited = false;
        }
    }
};

MediaService::MediaService() : impl_(std::make_unique<Impl>()) {}

MediaService::~MediaService() {
    shutdown();
}

bool MediaService::init() {
    shutdown();
    impl_->running.store(true, std::memory_order_release);
    impl_->worker = std::thread([this] { impl_->workerLoop(); });
    return true;
}

void MediaService::setChangeCallback(ChangeCallback cb) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->onChange = std::move(cb);
}

void MediaService::shutdown() {
    if (!impl_) return;
    if (impl_->running.exchange(false, std::memory_order_acq_rel)) {
        impl_->cv.notify_all();
        if (impl_->worker.joinable()) {
            impl_->worker.join();
        }
    }
}

void MediaService::refresh() {
    impl_->cv.notify_all();
}

MediaInfo MediaService::getInfo() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->info;
}

bool MediaService::playPause() {
    impl_->pendingCmd.store(1, std::memory_order_release);
    impl_->cv.notify_all();
    return true;
}

bool MediaService::next() {
    impl_->pendingCmd.store(2, std::memory_order_release);
    impl_->cv.notify_all();
    return true;
}

bool MediaService::prev() {
    impl_->pendingCmd.store(3, std::memory_order_release);
    impl_->cv.notify_all();
    return true;
}

bool MediaService::seek(double seconds) {
    impl_->pendingSeekSec.store(std::max(0.0, seconds), std::memory_order_release);
    impl_->pendingCmd.store(4, std::memory_order_release);
    impl_->cv.notify_all();
    return true;
}

// ============================================================================
// WeatherService
// ============================================================================

struct WeatherService::Impl {
    std::mutex lifeMutex;
    mutable std::mutex mutex;
    WeatherInfo info;
    std::wstring city;
    ChangeCallback onChange;

    std::atomic<bool> running{ false };
    std::atomic<bool> forceFetch{ false };
    std::thread worker;
    std::mutex cvMutex;
    std::condition_variable cv;

    void fetchOnce() {
        if (!running.load(std::memory_order_acquire)) return;

        std::wstring cityCopy;
        {
            std::lock_guard<std::mutex> lock(mutex);
            cityCopy = city;
            info.loading = true;
        }

        std::wstring path = L"/";
        if (!cityCopy.empty()) {
            path += urlEncode(cityCopy);
        }
        path += L"?format=j1";

        std::string json = httpGetHttps(L"wttr.in", path);
        WeatherInfo fresh;
        int weatherCode = 113;
        bool ok = false;
        if (!json.empty()) {
            ok = parseWttrJson(json, fresh, &weatherCode);
            if (ok) {
                if (!cityCopy.empty() && fresh.city.empty()) fresh.city = cityCopy;
                if (running.load(std::memory_order_acquire)) {
                    saveWeatherCache(fresh, weatherCode);
                }
            }
        }

        if (!running.load(std::memory_order_acquire)) return;

        WeatherInfo snap;
        ChangeCallback cbCopy;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (ok) {
                info = fresh;
            } else {
                info.loading = false;
            }
            snap = info;
            cbCopy = onChange;
        }
        if (cbCopy) {
            cbCopy(snap);
        }
    }

    void workerLoop() {
        if (!running.load(std::memory_order_acquire)) return;

        WeatherInfo cached;
        bool isFresh = false;
        if (loadWeatherCache(cached, isFresh)) {
            if (!running.load(std::memory_order_acquire)) return;
            ChangeCallback cbCopy;
            {
                std::lock_guard<std::mutex> lock(mutex);
                info = cached;
                cbCopy = onChange;
            }
            if (cbCopy) cbCopy(cached);
        }

        bool doInitialFetch = false;
        {
            std::lock_guard<std::mutex> lock(cvMutex);
            const bool forced = forceFetch.exchange(false, std::memory_order_acq_rel);
            doInitialFetch = running.load(std::memory_order_acquire) && (!isFresh || forced);
        }
        if (doInitialFetch) {
            fetchOnce();
        }

        while (running.load(std::memory_order_acquire)) {
            bool shouldFetch = false;
            {
                std::unique_lock<std::mutex> lock(cvMutex);
                cv.wait_for(lock, std::chrono::minutes(30), [this] {
                    return !running.load(std::memory_order_acquire) ||
                           forceFetch.load(std::memory_order_acquire);
                });
                if (!running.load(std::memory_order_acquire)) break;
                forceFetch.store(false, std::memory_order_release);
                shouldFetch = true;
            }
            if (shouldFetch) {
                fetchOnce();
            }
        }
    }
};

WeatherService::WeatherService() : impl_(std::make_unique<Impl>()) {}

WeatherService::~WeatherService() {
    stop();
}

void WeatherService::start(const std::wstring& city, ChangeCallback onChange) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lifeLock(impl_->lifeMutex);
    if (impl_->running.load(std::memory_order_acquire)) {
        bool cityChanged = false;
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            cityChanged = (impl_->city != city);
            impl_->city = city;
            impl_->onChange = std::move(onChange);
        }
        if (cityChanged) {
            {
                std::lock_guard<std::mutex> lock(impl_->cvMutex);
                impl_->forceFetch.store(true, std::memory_order_release);
            }
            impl_->cv.notify_all();
        }
        return;
    }

    if (impl_->worker.joinable()) {
        impl_->worker.join();
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->city = city;
        impl_->onChange = std::move(onChange);
    }
    {
        std::lock_guard<std::mutex> lock(impl_->cvMutex);
        impl_->forceFetch.store(false, std::memory_order_release);
        impl_->running.store(true, std::memory_order_release);
    }
    impl_->worker = std::thread([this] { impl_->workerLoop(); });
}

void WeatherService::stop() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lifeLock(impl_->lifeMutex);
    {
        std::lock_guard<std::mutex> lock(impl_->cvMutex);
        impl_->running.store(false, std::memory_order_release);
        impl_->forceFetch.store(false, std::memory_order_release);
    }
    impl_->cv.notify_all();
    if (impl_->worker.joinable()) {
        impl_->worker.join();
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->info = WeatherInfo{};
}

void WeatherService::setCity(const std::wstring& city) {
    if (!impl_) return;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->city != city) {
            impl_->city = city;
            changed = true;
        }
    }
    if (changed) refreshNow();
}

void WeatherService::refreshNow() {
    if (!impl_) return;
    bool shouldNotify = false;
    {
        std::lock_guard<std::mutex> lock(impl_->cvMutex);
        if (impl_->running.load(std::memory_order_acquire)) {
            impl_->forceFetch.store(true, std::memory_order_release);
            shouldNotify = true;
        }
    }
    if (shouldNotify) {
        impl_->cv.notify_all();
    }
}

WeatherInfo WeatherService::getInfo() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->info;
}

} // namespace winlite
