#pragma once

#include "common.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace winlite {

// Asynchronous Start Menu (.lnk) app indexer, fuzzy subsequence matcher with
// recency persistence (%USERPROFILE%\.config\winlite-pp\recency.json),
// built-in '>' commands, and safe recursive-descent '=' math evaluator.
class AppIndexService {
public:
    using ReadyCallback = std::function<void(size_t count)>;

    AppIndexService();
    ~AppIndexService();

    AppIndexService(const AppIndexService&) = delete;
    AppIndexService& operator=(const AppIndexService&) = delete;

    // Starts background scan immediately without blocking UI startup.
    void start(ReadyCallback onReady = {});
    void stop();

    // Trigger an async full rescan (non-blocking; coalesces with any in-flight scan).
    void rescanAsync();

    // Trigger an async rescan only if the Start Menu .lnk signature changed (non-blocking).
    void rescanIfChangedAsync();

    // Apply completed background scan results on the UI thread before refreshing state.apps.
    // Returns true if new scan results were swapped in (caller should clear icon cache).
    bool applyPendingScan();

    // True once the first scan has been applied.
    bool isReady() const;

    // Returns fuzzy-matched apps, '>' commands, or '=' math result (up to maxResults).
    std::vector<AppEntry> search(const std::wstring& query, size_t maxResults = 32) const;

    // Full snapshot of indexed apps (thread-safe copy).
    std::vector<AppEntry> getAllApps() const;

    // Increment launch count for an app path and persist recency.json asynchronously/safely.
    void recordLaunch(const std::wstring& path);

    // Standalone safe math evaluator for '=...' queries.
    // Supports + - * / ^ ( ) unary +/-, sqrt, sin, cos, tan, abs, log, ln, exp, floor, ceil, pi, e.
    static bool evaluateMath(const std::wstring& expr, double& outResult, std::wstring& outFormatted);

    // Launches a file/shortcut/URL safely via ShellExecuteExW.
    static bool launch(const std::wstring& path, const std::wstring& args = L"");
    // Launches target elevated (UAC "runas" verb), resolving .lnk targets & args.
    static bool launchElevated(const std::wstring& path, const std::wstring& args = L"");
    // Opens Explorer selecting the resolved target file (or .lnk itself).
    static bool openFileLocation(const std::wstring& path);

    // Helper: list built-in '>' commands.
    static std::vector<AppEntry> getBuiltinCommands();

    // Extracts a crisp HICON for an executable, icon file, DLL, or shortcut target,
    // preferring embedded PE resources over Explorer's shell icon cache so portable
    // apps in arbitrary folders never show a blank paper icon.
    static HICON extractBestIcon(const std::wstring& path, int iconIdx = 0);

    // Dock persistence (%USERPROFILE%\.config\winlite-pp\dock.json) & live icon/status sync.
    static std::vector<DockItem> loadDockItems();
    static bool saveDockItems(const std::vector<DockItem>& items);
    static void refreshDockItemIconsAndStatus(std::vector<DockItem>& items,
                                              const std::vector<WindowItem>& windows);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace winlite
