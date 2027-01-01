#include "platform/apps.hpp"

#include <knownfolders.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace winlite {

namespace {

std::wstring toLowerW(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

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

std::wstring getRecencyFilePath() {
    wchar_t profile[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH) == 0) {
        return L"";
    }
    return std::wstring(profile) + L"\\.config\\winlite-pp\\recency.json";
}

std::string escapeJson(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:   out.push_back(static_cast<char>(c)); break;
        }
    }
    return out;
}

std::unordered_map<std::wstring, int> loadRecency() {
    std::unordered_map<std::wstring, int> map;
    std::wstring path = getRecencyFilePath();
    if (path.empty()) return map;

    std::ifstream f(std::filesystem::path(path), std::ios::binary);
    if (!f.is_open()) return map;

    std::ostringstream ss;
    ss << f.rdbuf();
    std::string data = ss.str();

    // Parse simple flat JSON object { "key": 123, ... }
    size_t i = 0;
    auto skipWs = [&] {
        while (i < data.size() && std::isspace(static_cast<unsigned char>(data[i]))) ++i;
    };
    skipWs();
    if (i >= data.size() || data[i] != '{') return map;
    ++i;

    while (i < data.size()) {
        skipWs();
        if (i < data.size() && data[i] == '}') break;
        if (i >= data.size() || data[i] != '"') break;
        ++i;
        std::string key;
        while (i < data.size() && data[i] != '"') {
            if (data[i] == '\\' && i + 1 < data.size()) {
                ++i;
                switch (data[i]) {
                    case '"':  key.push_back('"'); break;
                    case '\\': key.push_back('\\'); break;
                    case 'n':  key.push_back('\n'); break;
                    case 'r':  key.push_back('\r'); break;
                    case 't':  key.push_back('\t'); break;
                    default:   key.push_back(data[i]); break;
                }
            } else {
                key.push_back(data[i]);
            }
            ++i;
        }
        if (i < data.size()) ++i; // closing quote
        skipWs();
        if (i >= data.size() || data[i] != ':') break;
        ++i;
        skipWs();
        int val = 0;
        bool neg = false;
        if (i < data.size() && data[i] == '-') { neg = true; ++i; }
        while (i < data.size() && std::isdigit(static_cast<unsigned char>(data[i]))) {
            val = val * 10 + (data[i] - '0');
            ++i;
        }
        if (neg) val = -val;
        if (!key.empty() && val > 0) {
            map[toLowerW(utf8ToWide(key))] = val;
        }
        skipWs();
        if (i < data.size() && data[i] == ',') ++i;
    }
    return map;
}

void saveRecency(const std::unordered_map<std::wstring, int>& map) {
    std::wstring path = getRecencyFilePath();
    if (path.empty()) return;

    std::error_code ec;
    std::filesystem::path p(path);
    std::filesystem::create_directories(p.parent_path(), ec);

    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return;

    f << "{\n";
    bool first = true;
    for (const auto& kv : map) {
        if (kv.second <= 0) continue;
        if (!first) f << ",\n";
        first = false;
        f << "  \"" << escapeJson(wideToUtf8(kv.first)) << "\": " << kv.second;
    }
    f << "\n}\n";
}

// Fuzzy subsequence scorer with highlight indices.
bool fuzzyMatch(const std::wstring& queryLower, const std::wstring& text, int& outScore, std::vector<int>& outIndices) {
    outIndices.clear();
    if (queryLower.empty()) {
        outScore = 1;
        return true;
    }
    std::wstring lower = toLowerW(text);
    size_t qi = 0;
    int score = 0;
    int prevIdx = -2;

    for (size_t ti = 0; ti < lower.size() && qi < queryLower.size(); ++ti) {
        if (lower[ti] == queryLower[qi]) {
            outIndices.push_back(static_cast<int>(ti));
            int bonus = 10;
            if (static_cast<int>(ti) == prevIdx + 1) bonus += 16; // consecutive run
            if (ti == 0) {
                bonus += 20; // start of name
            } else {
                wchar_t prev = text[ti - 1];
                if (prev == L' ' || prev == L'-' || prev == L'_' || prev == L'.' || prev == L'/') {
                    bonus += 14; // word boundary
                }
            }
            score += bonus;
            prevIdx = static_cast<int>(ti);
            ++qi;
        }
    }

    if (qi != queryLower.size()) {
        outIndices.clear();
        outScore = 0;
        return false;
    }

    // Prefer shorter names and prefix matches
    if (lower.rfind(queryLower, 0) == 0) score += 30;
    score -= std::min(static_cast<int>(text.size()), 40) / 2;
    outScore = std::max(1, score);
    return true;
}

// Recursive-descent math expression parser (zero eval!).
// Grammar:
//   expr    := term (('+' | '-') term)*
//   term    := unary (('*' | '/' | implicit-mul) unary)*
//   unary   := ('+' | '-') unary | power
//   power   := primary ('^' unary)?
//   primary := number | ident ('(' expr ')')? | '(' expr ')'
class MathParser {
public:
    explicit MathParser(const std::wstring& input) : s_(input) {}

    bool parse(double& out) {
        skipWs();
        if (pos_ >= s_.size()) return false;
        double val = parseExpr();
        skipWs();
        if (!ok_ || pos_ != s_.size() || !std::isfinite(val)) return false;
        out = val;
        return true;
    }

private:
    const std::wstring& s_;
    size_t pos_ = 0;
    bool ok_ = true;

    void skipWs() {
        while (pos_ < s_.size() && iswspace(s_[pos_])) ++pos_;
    }

    double parseExpr() {
        double left = parseTerm();
        while (ok_) {
            skipWs();
            if (pos_ < s_.size() && (s_[pos_] == L'+' || s_[pos_] == L'-')) {
                wchar_t op = s_[pos_++];
                double right = parseTerm();
                left = (op == L'+') ? (left + right) : (left - right);
            } else {
                break;
            }
        }
        return left;
    }

    double parseTerm() {
        double left = parseUnary();
        while (ok_) {
            skipWs();
            if (pos_ >= s_.size()) break;
            wchar_t c = s_[pos_];
            if (c == L'*' || c == L'/' || c == L'%') {
                ++pos_;
                double right = parseUnary();
                if (c == L'*') {
                    left *= right;
                } else if (c == L'/') {
                    if (std::abs(right) < 1e-15) { ok_ = false; return 0.0; }
                    left /= right;
                } else {
                    if (std::abs(right) < 1e-15) { ok_ = false; return 0.0; }
                    left = std::fmod(left, right);
                }
            } else if (c == L'(' || iswalpha(c)) {
                // Support implicit multiplication like 2pi or 2(3+4)
                left *= parseUnary();
            } else {
                break;
            }
        }
        return left;
    }

    double parseUnary() {
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == L'+') {
            ++pos_;
            return parseUnary();
        }
        if (pos_ < s_.size() && s_[pos_] == L'-') {
            ++pos_;
            return -parseUnary();
        }
        return parsePower();
    }

    double parsePower() {
        double base = parsePrimary();
        skipWs();
        if (ok_ && pos_ < s_.size() && s_[pos_] == L'^') {
            ++pos_;
            double exp = parseUnary();
            base = std::pow(base, exp);
        }
        return base;
    }

    double parsePrimary() {
        skipWs();
        if (pos_ >= s_.size()) {
            ok_ = false;
            return 0.0;
        }

        wchar_t c = s_[pos_];
        if (c == L'(') {
            ++pos_;
            double val = parseExpr();
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != L')') {
                ok_ = false;
                return 0.0;
            }
            ++pos_;
            return val;
        }

        if (iswdigit(c) || c == L'.') {
            size_t start = pos_;
            bool seenDot = false;
            while (pos_ < s_.size() && (iswdigit(s_[pos_]) || (s_[pos_] == L'.' && !seenDot))) {
                if (s_[pos_] == L'.') seenDot = true;
                ++pos_;
            }
            if (pos_ < s_.size() && (s_[pos_] == L'e' || s_[pos_] == L'E')) {
                size_t saved = pos_;
                ++pos_;
                if (pos_ < s_.size() && (s_[pos_] == L'+' || s_[pos_] == L'-')) ++pos_;
                size_t digitsStart = pos_;
                while (pos_ < s_.size() && iswdigit(s_[pos_])) ++pos_;
                if (pos_ == digitsStart) pos_ = saved; // rewind if not scientific notation
            }
            try {
                return std::stod(s_.substr(start, pos_ - start));
            } catch (...) {
                ok_ = false;
                return 0.0;
            }
        }

        if (iswalpha(c) || c == L'_') {
            size_t start = pos_;
            while (pos_ < s_.size() && (iswalnum(s_[pos_]) || s_[pos_] == L'_')) ++pos_;
            std::wstring ident = toLowerW(s_.substr(start, pos_ - start));

            skipWs();
            if (pos_ < s_.size() && s_[pos_] == L'(') {
                ++pos_;
                double arg = parseExpr();
                skipWs();
                if (pos_ >= s_.size() || s_[pos_] != L')') {
                    ok_ = false;
                    return 0.0;
                }
                ++pos_;

                if (ident == L"sqrt") return arg < 0.0 ? (ok_ = false, 0.0) : std::sqrt(arg);
                if (ident == L"sin")  return std::sin(arg);
                if (ident == L"cos")  return std::cos(arg);
                if (ident == L"tan")  return std::tan(arg);
                if (ident == L"abs")  return std::abs(arg);
                if (ident == L"ln")   return arg <= 0.0 ? (ok_ = false, 0.0) : std::log(arg);
                if (ident == L"log")  return arg <= 0.0 ? (ok_ = false, 0.0) : std::log10(arg);
                if (ident == L"exp")  return std::exp(arg);
                if (ident == L"floor") return std::floor(arg);
                if (ident == L"ceil")  return std::ceil(arg);
                if (ident == L"round") return std::round(arg);
                ok_ = false;
                return 0.0;
            }

            if (ident == L"pi")  return 3.14159265358979323846;
            if (ident == L"tau") return 6.28318530717958647692;
            if (ident == L"e")   return 2.71828182845904523536;
            ok_ = false;
            return 0.0;
        }

        ok_ = false;
        return 0.0;
    }
};

std::wstring formatNumber(double val) {
    if (std::abs(val) < 1e-12) return L"0";
    std::wostringstream ss;
    if (std::abs(val) >= 1e12 || (std::abs(val) < 1e-6 && std::abs(val) > 0.0)) {
        ss << std::setprecision(8) << std::scientific << val;
    } else {
        ss << std::fixed << std::setprecision(8) << val;
        std::wstring str = ss.str();
        size_t dot = str.find(L'.');
        if (dot != std::wstring::npos) {
            while (!str.empty() && str.back() == L'0') str.pop_back();
            if (!str.empty() && str.back() == L'.') str.pop_back();
        }
        return str;
    }
    return ss.str();
}

std::wstring expandEnvW(const std::wstring& s) {
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), buf, MAX_PATH * 2);
    return (n > 0 && n < MAX_PATH * 2) ? std::wstring(buf) : s;
}

std::wstring stripQuotesAndTrimW(const std::wstring& raw) {
    size_t start = 0;
    size_t end = raw.size();
    while (start < end && iswspace(raw[start])) ++start;
    while (end > start && iswspace(raw[end - 1])) --end;
    std::wstring s = raw.substr(start, end - start);
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
        s = s.substr(1, s.size() - 2);
    }
    for (auto& ch : s) {
        if (ch == L'/') ch = L'\\';
    }
    return s;
}

bool isUriPathW(const std::wstring& raw) {
    std::wstring lower = toLowerW(raw);
    return lower.rfind(L"ms-settings:", 0) == 0 ||
           lower.rfind(L"http://", 0) == 0 ||
           lower.rfind(L"https://", 0) == 0 ||
           lower.rfind(L"shell:", 0) == 0;
}

std::wstring getWindowsDirW() {
    wchar_t buf[MAX_PATH] = {};
    UINT len = GetWindowsDirectoryW(buf, MAX_PATH);
    return (len > 0 && len < MAX_PATH) ? std::wstring(buf, len) : std::wstring(L"C:\\Windows");
}

struct SystemSettingsEntry {
    const wchar_t* name;
    const wchar_t* uri;
    const wchar_t* category;
    const wchar_t* keywords; // lowercase space-separated search keywords
    int priorityBonus;
};

constexpr SystemSettingsEntry kSystemSettingsEntries[] = {
    { L"Settings",           L"ms-settings:",                L"Windows Settings",
      L"windows settings win system config configuration control panel preferences pc", 40 },
    { L"Display Settings",   L"ms-settings:display",         L"Windows Settings",
      L"display screen monitor resolution brightness scaling hdr night light", 0 },
    { L"Sound Settings",     L"ms-settings:sound",           L"Windows Settings",
      L"sound audio volume speaker microphone output input", 0 },
    { L"Network Settings",   L"ms-settings:network",         L"Windows Settings",
      L"network wifi ethernet internet vpn proxy", 0 },
    { L"Bluetooth Settings", L"ms-settings:bluetooth",       L"Windows Settings",
      L"bluetooth devices wireless headphones mouse keyboard", 0 },
    { L"Windows Update",     L"ms-settings:windowsupdate",   L"Windows Settings",
      L"windows update patch upgrade security check updates", 0 },
    { L"Apps Settings",      L"ms-settings:appsfeatures",    L"Windows Settings",
      L"apps features uninstall installed programs default apps", 0 },
    { L"Personalization",    L"ms-settings:personalization", L"Windows Settings",
      L"personalization wallpaper theme background colors dark light lock screen", 0 },
};

const SystemSettingsEntry* findSystemSettingsEntry(const std::wstring& path) {
    std::wstring lower = toLowerW(path);
    for (const auto& entry : kSystemSettingsEntries) {
        if (lower == entry.uri) return &entry;
    }
    return nullptr;
}

bool keywordMatch(const std::wstring& queryLower, const wchar_t* keywords, int& outScore) {
    if (queryLower.size() < 2 || !keywords || !keywords[0]) return false;
    std::wstring kw(keywords); // lowercase static literal
    size_t pos = kw.find(queryLower);
    if (pos == std::wstring::npos) return false;
    bool wordStart = (pos == 0 || kw[pos - 1] == L' ');
    bool wordEnd = (pos + queryLower.size() == kw.size() || kw[pos + queryLower.size()] == L' ');
    int score = 35;
    if (wordStart) score += 20;
    if (wordStart && wordEnd) score += 15;
    if (pos == 0 && wordStart) score += 15;
    outScore = score;
    return true;
}

std::wstring normalizeFilePathW(const std::wstring& raw) {
    std::wstring s = expandEnvW(stripQuotesAndTrimW(raw));
    if (s.empty()) return s;
    if (isUriPathW(s)) {
        return s;
    }
    if (s.find(L'\\') == std::wstring::npos) {
        wchar_t found[MAX_PATH * 2] = {};
        if (SearchPathW(nullptr, s.c_str(), nullptr, MAX_PATH * 2, found, nullptr) > 0) {
            return found;
        }
    }
    return s;
}

bool fileExistsW(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

int getGenericDocIconIndex() {
    static int s_idx = []() -> int {
        SHSTOCKICONINFO sii{};
        sii.cbSize = sizeof(sii);
        if (SUCCEEDED(SHGetStockIconInfo(SIID_DOCNOASSOC, SHGFI_SYSICONINDEX, &sii))) {
            return sii.iSysImageIndex;
        }
        return -1;
    }();
    return s_idx;
}

HICON hiconFromHbitmap(HBITMAP hBmp) {
    if (!hBmp) return nullptr;
    BITMAP bm{};
    if (!GetObjectW(hBmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        return nullptr;
    }
    const size_t maskRowBytes = static_cast<size_t>(((bm.bmWidth + 15) / 16) * 2);
    std::vector<BYTE> zeroMask(maskRowBytes * static_cast<size_t>(bm.bmHeight), 0);
    HBITMAP hMask = CreateBitmap(bm.bmWidth, bm.bmHeight, 1, 1, zeroMask.data());
    if (!hMask) return nullptr;
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = hMask;
    ii.hbmColor = hBmp;
    HICON hIcon = CreateIconIndirect(&ii);
    DeleteObject(hMask);
    return hIcon;
}

HICON extractFromPeOrShell(const std::wstring& rawPath, int iconIdx) {
    std::wstring path = normalizeFilePathW(rawPath);
    if (path.empty()) return nullptr;

    std::wstring lower = toLowerW(path);
    if (lower.rfind(L"ms-settings:", 0) == 0) {
        const std::wstring winDir = getWindowsDirW();
        const std::wstring sysSettingsExe = winDir + L"\\ImmersiveControlPanel\\SystemSettings.exe";
        HICON hPriv = nullptr;
        UINT iconId = 0;
        UINT got = PrivateExtractIconsW(sysSettingsExe.c_str(), 0, 64, 64, &hPriv, &iconId, 1, 0);
        if (got != 0xFFFFFFFFu && got > 0 && hPriv) {
            return hPriv;
        }
        if (hPriv) DestroyIcon(hPriv);

        const std::wstring imageresDll = winDir + L"\\System32\\imageres.dll";
        HICON hLarge = nullptr;
        if (ExtractIconExW(imageresDll.c_str(), 109, &hLarge, nullptr, 1) > 0 && hLarge) {
            return hLarge;
        }
        return nullptr;
    }

    const bool exists = fileExistsW(path);
    const bool isBinaryOrIco =
        (lower.size() > 4 && (lower.substr(lower.size() - 4) == L".exe" ||
                              lower.substr(lower.size() - 4) == L".dll" ||
                              lower.substr(lower.size() - 4) == L".ico" ||
                              lower.substr(lower.size() - 4) == L".cpl" ||
                              lower.substr(lower.size() - 4) == L".scr"));

    // 1. Direct PE / ICO extraction FIRST (bypasses Explorer's shell icon cache
    //    so portable apps in arbitrary folders always show their real icon).
    if (exists && isBinaryOrIco) {
        if (lower.size() > 4 && lower.substr(lower.size() - 4) == L".ico") {
            HICON hIco = static_cast<HICON>(LoadImageW(
                nullptr, path.c_str(), IMAGE_ICON, 64, 64, LR_LOADFROMFILE));
            if (!hIco) {
                hIco = static_cast<HICON>(LoadImageW(
                    nullptr, path.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE));
            }
            if (hIco) return hIco;
        }

        HICON hPriv = nullptr;
        UINT iconId = 0;
        UINT got = PrivateExtractIconsW(path.c_str(), iconIdx, 64, 64, &hPriv, &iconId, 1, 0);
        if (got != 0xFFFFFFFFu && got > 0 && hPriv) {
            return hPriv;
        }
        if (hPriv) DestroyIcon(hPriv);

        HICON hLarge = nullptr;
        HICON hSmall = nullptr;
        if (ExtractIconExW(path.c_str(), iconIdx, &hLarge, &hSmall, 1) > 0) {
            if (hLarge) {
                if (hSmall) DestroyIcon(hSmall);
                return hLarge;
            }
            if (hSmall) return hSmall;
        }
        if (hLarge) DestroyIcon(hLarge);
        if (hSmall) DestroyIcon(hSmall);
    }

    // 2. IShellItemImageFactory (works for modern shell items, EXEs with unusual
    //    resources, and non-indexed portable paths; do NOT reject based on SHGetFileInfoW
    //    cache index since Explorer's cache may be stale for portable apps).
    if (exists) {
        IShellItemImageFactory* factory = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory))) && factory) {
            HBITMAP hBmp = nullptr;
            SIZE sz{ 64, 64 };
            HRESULT hr = factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hBmp);
            if (FAILED(hr) || !hBmp) {
                hr = factory->GetImage(sz, SIIGBF_ICONONLY, &hBmp);
            }
            factory->Release();
            if (SUCCEEDED(hr) && hBmp) {
                HICON hFromBmp = hiconFromHbitmap(hBmp);
                DeleteObject(hBmp);
                if (hFromBmp) return hFromBmp;
            }
        }
    }

    // 3. SHGetFileInfoW fallback — reject generic blank paper/document icon!
    if (exists) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi),
                           SHGFI_ICON | SHGFI_LARGEICON | SHGFI_SYSICONINDEX) && sfi.hIcon) {
            int docIdx = getGenericDocIconIndex();
            if (docIdx >= 0 && sfi.iIcon == docIdx) {
                DestroyIcon(sfi.hIcon);
                return nullptr;
            }
            return sfi.hIcon;
        }
    }

    // 4. Last-resort direct SHGetFileInfoW (non-file URIs / shell paths)
    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
        return sfi.hIcon;
    }
    return nullptr;
}

// Resolves a clean HICON without Windows .lnk shortcut arrow overlays.
HICON extractCleanIcon(const std::wstring& pathOrLnk, IShellLinkW* pslReusable = nullptr, IPersistFile* ppfReusable = nullptr) {
    if (pathOrLnk.empty()) return nullptr;
    std::wstring cleanInput = normalizeFilePathW(pathOrLnk);
    std::wstring lower = toLowerW(cleanInput);

    if (lower.rfind(L"ms-settings:", 0) == 0) {
        return extractFromPeOrShell(cleanInput, 0);
    }

    if (lower.size() > 4 && lower.substr(lower.size() - 4) == L".lnk") {
        IShellLinkW* psl = pslReusable;
        IPersistFile* ppf = ppfReusable;
        bool ownCom = false;
        if (!psl || !ppf) {
            if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&psl))) && psl) {
                psl->QueryInterface(IID_PPV_ARGS(&ppf));
                ownCom = true;
            }
        }

        HICON icon = nullptr;
        if (psl && ppf && SUCCEEDED(ppf->Load(cleanInput.c_str(), STGM_READ))) {
            // 1. Explicit icon location stored inside shortcut (e.g. .ico/.exe/.dll + index)
            wchar_t iconLoc[MAX_PATH * 2] = {};
            int iconIdx = 0;
            if (SUCCEEDED(psl->GetIconLocation(iconLoc, MAX_PATH * 2, &iconIdx)) && iconLoc[0]) {
                icon = extractFromPeOrShell(iconLoc, iconIdx);
            }
            // 2. Target executable icon (no SHGFI_LINKOVERLAY arrow!)
            if (!icon) {
                wchar_t targetBuf[MAX_PATH * 2] = {};
                if (SUCCEEDED(psl->GetPath(targetBuf, MAX_PATH * 2, nullptr, SLGP_UNCPRIORITY)) && targetBuf[0]) {
                    icon = extractFromPeOrShell(targetBuf, 0);
                }
            }
            if (!icon) {
                wchar_t targetBuf[MAX_PATH * 2] = {};
                if (SUCCEEDED(psl->GetPath(targetBuf, MAX_PATH * 2, nullptr, SLGP_RAWPATH)) && targetBuf[0]) {
                    icon = extractFromPeOrShell(targetBuf, 0);
                }
            }
        }

        if (ownCom) {
            if (ppf) ppf->Release();
            if (psl) psl->Release();
        }
        if (icon) return icon;

        // 3. Last-resort fallback: lnk icon itself if target/iconLocation couldn't be read.
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(cleanInput.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            return sfi.hIcon;
        }
        return nullptr;
    }

    // Non-.lnk executable/file: PE-first clean icon
    return extractFromPeOrShell(cleanInput, 0);
}

std::wstring getKnownFolderPath(REFKNOWNFOLDERID fid) {
    PWSTR raw = nullptr;
    std::wstring res;
    if (SUCCEEDED(SHGetKnownFolderPath(fid, 0, nullptr, &raw)) && raw) {
        res = raw;
        CoTaskMemFree(raw);
    }
    return res;
}

std::vector<std::wstring> getStartMenuRoots() {
    std::vector<std::wstring> roots;
    std::wstring userProg = getKnownFolderPath(FOLDERID_Programs);
    std::wstring commonProg = getKnownFolderPath(FOLDERID_CommonPrograms);
    if (!userProg.empty()) roots.push_back(std::move(userProg));
    if (!commonProg.empty()) roots.push_back(std::move(commonProg));
    return roots;
}

uint64_t computeStartMenuSignature(const std::vector<std::wstring>& roots,
                                   const std::atomic<bool>& stopFlag) {
    struct EntrySig {
        std::wstring path;
        uint64_t size = 0;
        uint64_t mtime = 0;
    };
    std::vector<EntrySig> items;
    items.reserve(128);

    for (const auto& root : roots) {
        if (stopFlag.load(std::memory_order_acquire)) break;
        std::error_code ec;
        std::filesystem::recursive_directory_iterator it(
            std::filesystem::path(root),
            std::filesystem::directory_options::skip_permission_denied,
            ec);
        std::filesystem::recursive_directory_iterator end;
        for (; it != end && !ec; it.increment(ec)) {
            if (stopFlag.load(std::memory_order_acquire)) break;
            std::error_code itemEc;
            if (!it->is_regular_file(itemEc) || itemEc) continue;
            if (toLowerW(it->path().extension().wstring()) != L".lnk") continue;

            EntrySig sig;
            sig.path = toLowerW(it->path().wstring());
            auto fsize = it->file_size(itemEc);
            sig.size = itemEc ? 0ULL : static_cast<uint64_t>(fsize);
            itemEc.clear();
            auto ftime = it->last_write_time(itemEc);
            sig.mtime = itemEc ? 0ULL : static_cast<uint64_t>(ftime.time_since_epoch().count());
            items.push_back(std::move(sig));
        }
    }

    std::sort(items.begin(), items.end(), [](const EntrySig& a, const EntrySig& b) {
        return a.path < b.path;
    });

    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    mix(static_cast<uint64_t>(items.size()));
    for (const auto& item : items) {
        mix(static_cast<uint64_t>(item.path.size()));
        for (wchar_t ch : item.path) mix(static_cast<uint64_t>(ch));
        mix(item.size);
        mix(item.mtime);
    }
    return h;
}

} // namespace

struct AppIndexService::Impl {
    mutable std::mutex mutex;
    std::mutex workerMutex;
    std::vector<AppEntry> apps;
    std::unordered_map<std::wstring, int> recency;
    std::vector<HICON> ownedIcons;
    std::vector<AppEntry> pendingApps;
    std::unordered_map<std::wstring, int> pendingRecency;
    std::vector<HICON> pendingIcons;
    uint64_t pendingSig = 0;
    uint64_t lastScanSig = 0;
    bool hasLastScanSig = false;
    bool hasPending = false;
    std::atomic<bool> ready{ false };
    std::atomic<bool> stopFlag{ false };
    // Guarded by workerMutex:
    bool workerActive = false;
    bool rescanRequested = false;
    bool rescanForce = true;
    std::thread worker;
    ReadyCallback onReady;

    void workerLoop() {
        for (;;) {
            bool force = false;
            {
                std::lock_guard<std::mutex> wl(workerMutex);
                if (stopFlag.load(std::memory_order_acquire) || !rescanRequested) {
                    workerActive = false;
                    return;
                }
                force = rescanForce;
                rescanForce = false;
                rescanRequested = false;
            }
            runScan(!force);
        }
    }

    void runScan(bool onlyIfChanged) {
        const std::vector<std::wstring> roots = getStartMenuRoots();
        const uint64_t sig = computeStartMenuSignature(roots, stopFlag);
        if (stopFlag.load(std::memory_order_acquire)) return;

        if (onlyIfChanged) {
            std::lock_guard<std::mutex> lock(mutex);
            if (hasLastScanSig && !hasPending && sig == lastScanSig) {
                return;
            }
        }

        HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        bool comOwned = (hrCom == S_OK || hrCom == S_FALSE);

        std::unordered_map<std::wstring, int> recMap = loadRecency();
        std::vector<AppEntry> found;
        std::vector<HICON> newIcons;
        std::unordered_set<std::wstring> seenNames;

        IShellLinkW* psl = nullptr;
        IPersistFile* ppf = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&psl))) && psl) {
            psl->QueryInterface(IID_PPV_ARGS(&ppf));
        }

        for (const auto& root : roots) {
            if (stopFlag.load(std::memory_order_acquire)) break;
            std::error_code ec;
            std::filesystem::recursive_directory_iterator it(
                std::filesystem::path(root),
                std::filesystem::directory_options::skip_permission_denied,
                ec);
            std::filesystem::recursive_directory_iterator end;

            for (; it != end && !ec; it.increment(ec)) {
                if (stopFlag.load(std::memory_order_acquire)) break;
                if (!it->is_regular_file(ec)) continue;
                auto ext = toLowerW(it->path().extension().wstring());
                if (ext != L".lnk") continue;

                std::wstring stem = it->path().stem().wstring();
                std::wstring stemLower = toLowerW(stem);
                if (stemLower.empty()) continue;
                // Skip clutter uninstall entries
                if (stemLower.find(L"uninstall") != std::wstring::npos) continue;
                if (seenNames.count(stemLower)) continue;

                std::wstring lnkPath = it->path().wstring();
                std::wstring targetPath = lnkPath;
                std::wstring args;

                if (ppf && psl) {
                    if (SUCCEEDED(ppf->Load(lnkPath.c_str(), STGM_READ))) {
                        wchar_t tbuf[MAX_PATH * 2] = {};
                        wchar_t abuf[512] = {};
                        if (SUCCEEDED(psl->GetPath(tbuf, MAX_PATH * 2, nullptr, SLGP_RAWPATH)) && tbuf[0]) {
                            // Keep lnkPath for launching so working-dir / app icons / UWP shims stay exact,
                            // while also capturing args if helpful.
                            std::wstring resolved = tbuf;
                            std::wstring rLower = toLowerW(resolved);
                            if (rLower.find(L"uninstall") != std::wstring::npos) continue;
                        }
                        if (SUCCEEDED(psl->GetArguments(abuf, 511)) && abuf[0]) {
                            args = abuf;
                        }
                    }
                }

                // Category from parent folder name relative to Programs root
                std::wstring category = L"App";
                auto rel = std::filesystem::relative(it->path().parent_path(), std::filesystem::path(root), ec);
                if (!ec && !rel.empty() && rel != L".") {
                    category = rel.begin()->wstring();
                }

                HICON hIcon = extractCleanIcon(lnkPath, psl, ppf);
                if (hIcon) {
                    newIcons.push_back(hIcon);
                }

                AppEntry entry;
                entry.name = stem;
                entry.path = lnkPath;
                entry.args = args;
                entry.category = category;
                entry.iconHandle = hIcon;
                auto rit = recMap.find(toLowerW(lnkPath));
                if (rit != recMap.end()) entry.launchCount = rit->second;

                seenNames.insert(stemLower);
                found.push_back(std::move(entry));
            }
        }

        // Inject built-in Windows Settings entries (not present as Start Menu .lnk files)
        // using a dedicated path deduplication set so rescans never drop or duplicate them.
        if (!stopFlag.load(std::memory_order_acquire)) {
            std::unordered_set<std::wstring> seenPaths;
            for (const auto& existing : found) {
                seenPaths.insert(toLowerW(existing.path));
            }
            HICON settingsIcon = extractFromPeOrShell(L"ms-settings:", 0);
            if (settingsIcon) {
                newIcons.push_back(settingsIcon);
            }
            for (const auto& sysEntry : kSystemSettingsEntries) {
                std::wstring uriLower = toLowerW(sysEntry.uri);
                if (seenPaths.count(uriLower)) continue;
                AppEntry entry;
                entry.name = sysEntry.name;
                entry.path = sysEntry.uri;
                entry.category = sysEntry.category;
                entry.iconHandle = settingsIcon; // shared handle owned once in newIcons
                auto rit = recMap.find(uriLower);
                if (rit != recMap.end()) entry.launchCount = rit->second;
                seenPaths.insert(uriLower);
                found.push_back(std::move(entry));
            }
        }

        if (ppf) ppf->Release();
        if (psl) psl->Release();
        if (comOwned) CoUninitialize();

        if (stopFlag.load(std::memory_order_acquire)) {
            for (HICON h : newIcons) if (h) DestroyIcon(h);
            return;
        }

        std::sort(found.begin(), found.end(), [](const AppEntry& a, const AppEntry& b) {
            if (a.launchCount != b.launchCount) return a.launchCount > b.launchCount;
            return toLowerW(a.name) < toLowerW(b.name);
        });

        size_t count = found.size();
        std::vector<HICON> supersededPendingIcons;
        ReadyCallback cb;
        {
            std::lock_guard<std::mutex> lock(mutex);
            supersededPendingIcons.swap(pendingIcons);
            pendingApps = std::move(found);
            pendingIcons = std::move(newIcons);
            pendingRecency = std::move(recMap);
            pendingSig = sig;
            hasPending = true;
            cb = onReady;
        }
        for (HICON h : supersededPendingIcons) {
            if (h) DestroyIcon(h);
        }

        if (cb && !stopFlag.load(std::memory_order_acquire)) {
            cb(count);
        }
    }
};

AppIndexService::AppIndexService() : impl_(std::make_unique<Impl>()) {}

AppIndexService::~AppIndexService() {
    stop();
}

void AppIndexService::start(ReadyCallback onReady) {
    stop();
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->onReady = std::move(onReady);
    }
    impl_->stopFlag.store(false, std::memory_order_release);
    rescanAsync();
}

void AppIndexService::stop() {
    if (!impl_) return;
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> wl(impl_->workerMutex);
        impl_->stopFlag.store(true, std::memory_order_release);
        impl_->rescanRequested = false;
        impl_->rescanForce = false;
        impl_->workerActive = false;
        toJoin = std::move(impl_->worker);
    }
    if (toJoin.joinable()) {
        toJoin.join();
    }
    std::vector<HICON> toDestroy;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        toDestroy.swap(impl_->ownedIcons);
        toDestroy.insert(toDestroy.end(), impl_->pendingIcons.begin(), impl_->pendingIcons.end());
        impl_->pendingIcons.clear();
        impl_->pendingApps.clear();
        impl_->pendingRecency.clear();
        impl_->hasPending = false;
        impl_->hasLastScanSig = false;
        impl_->apps.clear();
        impl_->onReady = {};
        impl_->ready.store(false, std::memory_order_release);
    }
    for (HICON h : toDestroy) {
        if (h) DestroyIcon(h);
    }
}

void AppIndexService::rescanAsync() {
    if (!impl_) return;
    std::lock_guard<std::mutex> wl(impl_->workerMutex);
    if (impl_->stopFlag.load(std::memory_order_acquire)) return;
    impl_->rescanForce = true;
    impl_->rescanRequested = true;
    if (impl_->workerActive) {
        return;
    }
    if (impl_->worker.joinable()) {
        impl_->worker.join();
    }
    impl_->workerActive = true;
    impl_->worker = std::thread([this] { impl_->workerLoop(); });
}

void AppIndexService::rescanIfChangedAsync() {
    if (!impl_) return;
    std::lock_guard<std::mutex> wl(impl_->workerMutex);
    if (impl_->stopFlag.load(std::memory_order_acquire)) return;
    impl_->rescanRequested = true;
    if (impl_->workerActive) {
        return;
    }
    if (impl_->worker.joinable()) {
        impl_->worker.join();
    }
    impl_->workerActive = true;
    impl_->worker = std::thread([this] { impl_->workerLoop(); });
}

bool AppIndexService::applyPendingScan() {
    if (!impl_) return false;
    std::vector<HICON> oldIcons;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!impl_->hasPending) return false;

        // Preserve any launches recorded while the background scan was in flight.
        for (const auto& kv : impl_->recency) {
            int& dst = impl_->pendingRecency[kv.first];
            if (kv.second > dst) dst = kv.second;
        }
        for (auto& app : impl_->pendingApps) {
            auto rit = impl_->pendingRecency.find(toLowerW(app.path));
            if (rit != impl_->pendingRecency.end() && rit->second > app.launchCount) {
                app.launchCount = rit->second;
            }
        }
        std::sort(impl_->pendingApps.begin(), impl_->pendingApps.end(),
                  [](const AppEntry& a, const AppEntry& b) {
                      if (a.launchCount != b.launchCount) return a.launchCount > b.launchCount;
                      return toLowerW(a.name) < toLowerW(b.name);
                  });

        oldIcons.swap(impl_->ownedIcons);
        impl_->apps = std::move(impl_->pendingApps);
        impl_->ownedIcons = std::move(impl_->pendingIcons);
        impl_->recency = std::move(impl_->pendingRecency);
        impl_->pendingApps.clear();
        impl_->pendingIcons.clear();
        impl_->pendingRecency.clear();
        impl_->lastScanSig = impl_->pendingSig;
        impl_->hasLastScanSig = true;
        impl_->hasPending = false;
        impl_->ready.store(true, std::memory_order_release);
    }
    for (HICON h : oldIcons) {
        if (h) DestroyIcon(h);
    }
    return true;
}

bool AppIndexService::isReady() const {
    return impl_->ready.load(std::memory_order_acquire);
}

std::vector<AppEntry> AppIndexService::getBuiltinCommands() {
    auto makeCmd = [](const wchar_t* cmd, const wchar_t* desc) {
        AppEntry e;
        e.name = std::wstring(L">") + cmd;
        e.path = cmd;
        e.category = desc;
        e.isCommand = true;
        return e;
    };
    return {
        makeCmd(L"dark",     L"Switch to Dark theme"),
        makeCmd(L"light",    L"Switch to Light theme"),
        makeCmd(L"wall",     L"Reload wallpaper palette"),
        makeCmd(L"lock",     L"Lock workstation"),
        makeCmd(L"sleep",    L"Put PC to sleep"),
        makeCmd(L"signout",  L"Sign out of Windows"),
        makeCmd(L"restart",  L"Restart computer"),
        makeCmd(L"shutdown", L"Shut down computer"),
        makeCmd(L"taskbar",  L"Toggle Windows taskbar"),
        makeCmd(L"border",   L"Toggle screen frame border"),
        makeCmd(L"elevate",  L"Relaunch elevated (Admin)"),
        makeCmd(L"startup",  L"Install instant logon task"),
        makeCmd(L"settings", L"Open Windows Settings"),
        makeCmd(L"weather",  L"Refresh weather (requires showWeather: true)"),
        makeCmd(L"keys",     L"Show keyboard shortcuts"),
        makeCmd(L"exit",     L"Exit Shell"),
    };
}

bool AppIndexService::evaluateMath(const std::wstring& expr, double& outResult, std::wstring& outFormatted) {
    MathParser parser(expr);
    if (!parser.parse(outResult)) return false;
    outFormatted = formatNumber(outResult);
    return true;
}

std::vector<AppEntry> AppIndexService::search(const std::wstring& query, size_t maxResults) const {
    std::vector<AppEntry> results;

    // Trim leading whitespace
    size_t start = 0;
    while (start < query.size() && iswspace(query[start])) ++start;
    std::wstring trimmed = query.substr(start);

    // 1. '=' Math evaluator mode
    if (!trimmed.empty() && trimmed[0] == L'=') {
        std::wstring expr = trimmed.substr(1);
        double val = 0.0;
        std::wstring formatted;
        AppEntry e;
        e.isMath = true;
        e.category = L"Calculator";
        if (evaluateMath(expr, val, formatted)) {
            e.name = formatted;
            e.path = formatted; // copy to clipboard on activate
            e.matchScore = 1000;
        } else {
            e.name = L"...";
            e.path = L"";
            e.category = L"Enter math expression (e.g. =2^8 + sqrt(144))";
        }
        results.push_back(std::move(e));
        return results;
    }

    // 2. '>' Built-in command mode
    if (!trimmed.empty() && trimmed[0] == L'>') {
        std::wstring qLower = toLowerW(trimmed.substr(1));
        auto cmds = getBuiltinCommands();
        for (auto& cmd : cmds) {
            int score = 0;
            std::vector<int> idx;
            std::wstring label = cmd.path; // match without leading '>'
            if (fuzzyMatch(qLower, label, score, idx)) {
                // Shift highlight indices by +1 to skip '>'
                for (int& i : idx) ++i;
                cmd.matchScore = score + 50;
                cmd.matchIndices = std::move(idx);
                results.push_back(std::move(cmd));
            }
        }
        std::sort(results.begin(), results.end(), [](const AppEntry& a, const AppEntry& b) {
            if (a.matchScore != b.matchScore) return a.matchScore > b.matchScore;
            return a.name < b.name;
        });
        if (maxResults > 0 && results.size() > maxResults) results.resize(maxResults);
        return results;
    }

    // 3. Normal fuzzy app search (+ keyword aliases for Windows Settings entries)
    std::wstring qLower = toLowerW(trimmed);
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        results.reserve(maxResults > 0 ? std::min(impl_->apps.size(), maxResults * 2) : impl_->apps.size());
        for (const auto& app : impl_->apps) {
            const SystemSettingsEntry* sysEntry = findSystemSettingsEntry(app.path);
            const int bonus = sysEntry ? sysEntry->priorityBonus : 0;

            int score = 0;
            std::vector<int> idx;
            bool matched = fuzzyMatch(qLower, app.name, score, idx);
            if (!matched && sysEntry) {
                matched = keywordMatch(qLower, sysEntry->keywords, score);
                idx.clear();
            }
            if (matched) {
                AppEntry copy = app;
                copy.matchScore = score + bonus + app.launchCount * 8;
                copy.matchIndices = std::move(idx);
                results.push_back(std::move(copy));
            }
        }
    }

    std::sort(results.begin(), results.end(), [](const AppEntry& a, const AppEntry& b) {
        if (a.matchScore != b.matchScore) return a.matchScore > b.matchScore;
        if (a.launchCount != b.launchCount) return a.launchCount > b.launchCount;
        return toLowerW(a.name) < toLowerW(b.name);
    });

    if (maxResults > 0 && results.size() > maxResults) results.resize(maxResults);
    return results;
}

std::vector<AppEntry> AppIndexService::getAllApps() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->apps;
}

void AppIndexService::recordLaunch(const std::wstring& path) {
    if (path.empty()) return;
    std::wstring key = toLowerW(path);
    std::unordered_map<std::wstring, int> snapshot;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        int count = ++impl_->recency[key];
        for (auto& app : impl_->apps) {
            if (toLowerW(app.path) == key) {
                app.launchCount = count;
                break;
            }
        }
        snapshot = impl_->recency;
    }
    saveRecency(snapshot);
}

bool AppIndexService::launch(const std::wstring& path, const std::wstring& args) {
    if (path.empty()) return false;
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"open";
    sei.lpFile = path.c_str();
    sei.lpParameters = args.empty() ? nullptr : args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

namespace {

bool resolveLnkTargetAndArgs(const std::wstring& rawPath, std::wstring& outTarget, std::wstring& outArgs) {
    outTarget = rawPath;
    outArgs.clear();
    std::wstring lower = toLowerW(rawPath);
    if (lower.size() <= 4 || lower.substr(lower.size() - 4) != L".lnk") {
        return false;
    }

    IShellLinkW* psl = nullptr;
    IPersistFile* ppf = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&psl))) && psl) {
        if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARGS(&ppf))) && ppf) {
            if (SUCCEEDED(ppf->Load(rawPath.c_str(), STGM_READ))) {
                wchar_t tbuf[MAX_PATH * 2] = {};
                wchar_t abuf[512] = {};
                if (SUCCEEDED(psl->GetPath(tbuf, MAX_PATH * 2, nullptr, SLGP_RAWPATH)) && tbuf[0]) {
                    outTarget = expandEnvW(tbuf);
                    ok = true;
                }
                if (SUCCEEDED(psl->GetArguments(abuf, 511)) && abuf[0]) {
                    outArgs = abuf;
                }
            }
            ppf->Release();
        }
        psl->Release();
    }
    return ok;
}

} // namespace

bool AppIndexService::launchElevated(const std::wstring& path, const std::wstring& args) {
    if (path.empty()) return false;
    if (isUriPathW(path)) {
        return launch(path, args);
    }
    std::wstring target, lnkArgs;
    resolveLnkTargetAndArgs(path, target, lnkArgs);
    const std::wstring& finalArgs = args.empty() ? lnkArgs : args;

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = target.c_str();
    sei.lpParameters = finalArgs.empty() ? nullptr : finalArgs.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

bool AppIndexService::openFileLocation(const std::wstring& path) {
    if (path.empty() || isUriPathW(path)) return false;
    std::wstring target, lnkArgs;
    resolveLnkTargetAndArgs(path, target, lnkArgs);

    std::error_code ec;
    if (!std::filesystem::exists(std::filesystem::path(target), ec)) {
        target = path;
    }
    std::wstring param = L"/select,\"" + target + L"\"";
    HINSTANCE res = ShellExecuteW(nullptr, L"open", L"explorer.exe", param.c_str(), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<intptr_t>(res) > 32;
}

namespace {

std::wstring getDockFilePath() {
    wchar_t profile[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH) == 0) {
        return {};
    }
    return std::wstring(profile) + L"\\.config\\winlite-pp\\dock.json";
}

std::wstring baseNameLower(const std::wstring& p) {
    size_t slash = p.find_last_of(L"\\/");
    std::wstring b = (slash != std::wstring::npos) ? p.substr(slash + 1) : p;
    return toLowerW(b);
}

std::wstring resolveFullPathOrLnkTarget(const std::wstring& rawPath) {
    if (rawPath.empty()) return {};
    std::wstring lower = toLowerW(rawPath);
    if (lower.rfind(L"ms-settings:", 0) == 0) return rawPath;

    if (lower.size() > 4 && lower.substr(lower.size() - 4) == L".lnk") {
        IShellLinkW* psl = nullptr;
        IPersistFile* ppf = nullptr;
        std::wstring resolved;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&psl))) && psl) {
            if (SUCCEEDED(psl->QueryInterface(IID_PPV_ARGS(&ppf))) && ppf) {
                if (SUCCEEDED(ppf->Load(rawPath.c_str(), STGM_READ))) {
                    wchar_t tbuf[MAX_PATH * 2] = {};
                    if (SUCCEEDED(psl->GetPath(tbuf, MAX_PATH * 2, nullptr, SLGP_RAWPATH)) && tbuf[0]) {
                        resolved = tbuf;
                    }
                }
                ppf->Release();
            }
            psl->Release();
        }
        if (!resolved.empty()) return resolved;
    }

    if (rawPath.find_first_of(L"\\/") == std::wstring::npos) {
        wchar_t found[MAX_PATH] = {};
        if (SearchPathW(nullptr, rawPath.c_str(), nullptr, MAX_PATH, found, nullptr) > 0) {
            return found;
        }
    }
    return rawPath;
}

HICON getDockCachedIcon(const std::wstring& path) {
    static std::mutex s_iconMutex;
    static std::unordered_map<std::wstring, HICON> s_iconCache;

    if (path.empty()) return nullptr;
    std::wstring key = toLowerW(path);
    std::lock_guard<std::mutex> lock(s_iconMutex);
    auto it = s_iconCache.find(key);
    if (it != s_iconCache.end()) return it->second;

    HICON icon = extractCleanIcon(path);
    if (!icon) {
        std::wstring actual = resolveFullPathOrLnkTarget(path);
        if (!actual.empty() && actual != path) {
            icon = extractCleanIcon(actual);
        }
    }

    if (icon) {
        s_iconCache[key] = icon;
    }
    return icon;
}

std::string jsonReadString(const std::string& data, size_t& i) {
    if (i >= data.size() || data[i] != '"') return {};
    ++i;
    std::string out;
    while (i < data.size() && data[i] != '"') {
        if (data[i] == '\\' && i + 1 < data.size()) {
            ++i;
            switch (data[i]) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                default:   out.push_back(data[i]); break;
            }
        } else {
            out.push_back(data[i]);
        }
        ++i;
    }
    if (i < data.size()) ++i;
    return out;
}

std::vector<DockItem> seedDefaultDockItems() {
    std::vector<DockItem> items;
    auto tryAdd = [&](const std::wstring& name, const std::vector<std::wstring>& candidates, const std::wstring& args = L"") {
        for (const auto& c : candidates) {
            std::wstring p = expandEnvW(c);
            if (toLowerW(p).rfind(L"ms-settings:", 0) == 0) {
                DockItem d;
                d.name = name; d.path = p; d.args = args;
                items.push_back(std::move(d));
                return true;
            }
            std::error_code ec;
            if (std::filesystem::exists(std::filesystem::path(p), ec)) {
                DockItem d;
                d.name = name; d.path = p; d.args = args;
                items.push_back(std::move(d));
                return true;
            }
            if (p.find_first_of(L"\\/") == std::wstring::npos) {
                wchar_t found[MAX_PATH] = {};
                if (SearchPathW(nullptr, p.c_str(), nullptr, MAX_PATH, found, nullptr) > 0) {
                    DockItem d;
                    d.name = name; d.path = found; d.args = args;
                    items.push_back(std::move(d));
                    return true;
                }
            }
        }
        return false;
    };

    tryAdd(L"Explorer", { L"C:\\Windows\\explorer.exe" });
    tryAdd(L"Browser", {
        L"%PROGRAMFILES%\\BraveSoftware\\Brave-Browser\\Application\\brave.exe",
        L"%PROGRAMFILES%\\Google\\Chrome\\Application\\chrome.exe",
        L"%PROGRAMFILES(X86)%\\Microsoft\\Edge\\Application\\msedge.exe",
        L"%PROGRAMFILES%\\Mozilla Firefox\\firefox.exe",
    });
    tryAdd(L"Terminal", {
        L"%LOCALAPPDATA%\\Microsoft\\WindowsApps\\wt.exe",
        L"pwsh.exe",
        L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe",
    });
    tryAdd(L"Notepad", { L"C:\\Windows\\System32\\notepad.exe" });
    tryAdd(L"Settings", { L"ms-settings:" });

    return items;
}

} // namespace

std::vector<DockItem> AppIndexService::loadDockItems() {
    std::vector<DockItem> items;
    std::wstring path = getDockFilePath();
    bool loadedFile = false;

    if (!path.empty()) {
        std::ifstream f(std::filesystem::path(path), std::ios::binary);
        if (f.is_open()) {
            loadedFile = true;
            std::ostringstream ss;
            ss << f.rdbuf();
            std::string data = ss.str();

            size_t i = 0;
            auto skipWs = [&] {
                while (i < data.size() && std::isspace(static_cast<unsigned char>(data[i]))) ++i;
            };
            skipWs();
            if (i < data.size() && data[i] == '[') {
                ++i;
                while (i < data.size()) {
                    skipWs();
                    if (i < data.size() && data[i] == ']') break;
                    if (i >= data.size() || data[i] != '{') break;
                    ++i;
                    DockItem item;
                    while (i < data.size()) {
                        skipWs();
                        if (i < data.size() && data[i] == '}') { ++i; break; }
                        std::string key = jsonReadString(data, i);
                        skipWs();
                        if (i >= data.size() || data[i] != ':') break;
                        ++i;
                        skipWs();
                        std::string val = jsonReadString(data, i);
                        if (key == "name") item.name = utf8ToWide(val);
                        else if (key == "path") item.path = utf8ToWide(val);
                        else if (key == "args") item.args = utf8ToWide(val);
                        skipWs();
                        if (i < data.size() && data[i] == ',') ++i;
                    }
                    if (!item.path.empty()) {
                        if (item.name.empty()) {
                            item.name = std::filesystem::path(item.path).stem().wstring();
                        }
                        items.push_back(std::move(item));
                    }
                    skipWs();
                    if (i < data.size() && data[i] == ',') ++i;
                }
            }
        }
    }

    if (!loadedFile || items.empty()) {
        items = seedDefaultDockItems();
        if (!items.empty()) {
            saveDockItems(items);
        }
    }

    for (auto& it : items) {
        it.iconHandle = getDockCachedIcon(it.path);
    }
    return items;
}

bool AppIndexService::saveDockItems(const std::vector<DockItem>& items) {
    std::wstring path = getDockFilePath();
    if (path.empty()) return false;

    std::error_code ec;
    std::filesystem::path p(path);
    std::filesystem::create_directories(p.parent_path(), ec);

    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return false;

    f << "[\n";
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        f << "  {\n"
          << "    \"name\": \"" << escapeJson(wideToUtf8(it.name)) << "\",\n"
          << "    \"path\": \"" << escapeJson(wideToUtf8(it.path)) << "\",\n"
          << "    \"args\": \"" << escapeJson(wideToUtf8(it.args)) << "\"\n"
          << "  }" << (i + 1 < items.size() ? "," : "") << "\n";
    }
    f << "]\n";
    return true;
}

HICON AppIndexService::extractBestIcon(const std::wstring& path, int iconIdx) {
    if (path.empty()) return nullptr;
    std::wstring clean = normalizeFilePathW(path);
    std::wstring lower = toLowerW(clean);
    if (iconIdx == 0 && lower.size() > 4 && lower.substr(lower.size() - 4) == L".lnk") {
        return extractCleanIcon(clean);
    }
    return extractFromPeOrShell(clean, iconIdx);
}

void AppIndexService::refreshDockItemIconsAndStatus(std::vector<DockItem>& items,
                                                    const std::vector<WindowItem>& windows) {
    for (auto& item : items) {
        if (!item.iconHandle) {
            item.iconHandle = getDockCachedIcon(item.path);
        }

        std::wstring targetLower = toLowerW(normalizeFilePathW(resolveFullPathOrLnkTarget(item.path)));
        std::wstring targetBase = baseNameLower(targetLower);
        bool isSettings = (targetLower.rfind(L"ms-settings:", 0) == 0);
        bool isWt = (targetBase == L"wt.exe");

        item.running = false;
        item.active = false;
        item.lastHwnd = nullptr;
        item.hwnds.clear();

        for (const auto& w : windows) {
            if (!w.hwnd) continue;
            std::wstring wPath = toLowerW(normalizeFilePathW(w.exePath));
            std::wstring wBase = baseNameLower(wPath);
            bool hit = false;
            if (isSettings) {
                hit = (toLowerW(w.title) == L"settings" && wBase == L"applicationframehost.exe");
            } else {
                hit = (!targetLower.empty() && !wPath.empty() && wPath == targetLower) ||
                      (!targetBase.empty() && wBase == targetBase) ||
                      (isWt && wBase == L"windowsterminal.exe");
            }
            if (hit) {
                item.running = true;
                item.hwnds.push_back(w.hwnd);
                if (w.active) {
                    item.active = true;
                    item.lastHwnd = w.hwnd;
                } else if (!item.lastHwnd) {
                    item.lastHwnd = w.hwnd;
                }
                if (!item.iconHandle && w.iconHandle) {
                    item.iconHandle = w.iconHandle;
                }
            }
        }
    }
}

} // namespace winlite
