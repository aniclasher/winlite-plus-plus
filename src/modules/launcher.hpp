#pragma once

#include "../common.hpp"
#include "../core/anim.hpp"

#include <functional>
#include <string>
#include <vector>

namespace winlite {

class LauncherModule : public IUiModule {
public:
    using SearchFilterFn = std::function<std::vector<AppEntry>(const std::wstring& query)>;

    LauncherModule();
    ~LauncherModule() override = default;

    // Plug in AppService::search(query) from main.cpp.
    // If not set, falls back to built-in fuzzy filter over state.apps.
    void setSearchFilter(SearchFilterFn fn) { searchFilter_ = std::move(fn); }

    void layout(const AppState& state) override;
    bool update(float dt, const AppState& state) override;
    void render(RenderCtx& ctx, const AppState& state) override;

    void onOpen(const AppState& state) override;
    void onClose() override;
    void reopenFromClose(const AppState& state);
    void refreshIfOpen(const AppState& state);
    void resetReveal() noexcept {
        revealSpring_.snap(0.0f);
        opacityT_ = opacity_ = 0.0f;
    }

    bool isVisibleOrAnimating() const noexcept;
    float revealProgress() const noexcept {
        float v = revealSpring_.value();
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }
    bool hasContextMenuOpen() const noexcept { return ctxMenuOpen_; }

    bool onMouseMove(float x, float y, const AppState& state) override;
    void onMouseLeave() override;
    bool onMouseDown(float x, float y, int button, const AppState& state) override;
    bool onMouseWheel(float x, float y, float delta, const AppState& state) override;
    bool onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) override;
    bool onChar(wchar_t ch, const AppState& state) override;

    Rect getBounds(const AppState& state) const override;
    bool wantsFocus() const override { return true; }

    const std::wstring& query() const noexcept { return query_; }

private:
    static constexpr float kWidth = 560.0f;
    static constexpr float kHeight = 430.0f;
    static constexpr float kCornerR = 22.0f;
    static constexpr float kRowH = 46.0f;

    struct LocalTween {
        float current = 0.0f;
        float from = 0.0f;
        float target = 0.0f;
        float elapsed = 0.0f;
        float duration = 0.0f;
        AnimCurve curve = AnimCurve::ExpressiveDefaultSpatial;
        bool active = false;

        void snap(float v) noexcept {
            current = from = target = v;
            elapsed = duration = 0.0f;
            active = false;
        }
        void to(float t, AnimCurve c, float animScale) noexcept;
        bool step(float dt) noexcept;
    };

    struct LauncherLayout {
        Rect root{};
        Rect searchBox{};
        Rect clearBtn{};
        Rect listViewport{};
        Rect footer{};
    };

    void computeLayout(LauncherLayout& out) const;
    void refreshResults(const AppState& state, bool resetSelection);
    void ensureSelectionVisible(float animScale);
    void executeSelected(const AppState& state);
    void openContextMenu(int rowIdx, float px, float py, const AppState& state);
    void closeContextMenu(float animScale);
    void executeContextItem(int menuIdx, const AppState& state);
    int findDockIndex(const std::wstring& path, const AppState& state) const;
    void renderContextMenu(RenderCtx& ctx, const AppState& state);
    std::vector<AppEntry> fallbackFilter(const std::wstring& q, const AppState& state) const;
    void drawHighlightedText(RenderCtx& ctx, const std::wstring& text,
                             const std::vector<int>& matchIndices,
                             const Rect& r, float fontSize,
                             const Color& baseCol, const Color& hiCol) const;

    LauncherLayout lay_{};
    SearchFilterFn searchFilter_;

    std::wstring query_;
    std::vector<AppEntry> results_;
    size_t lastAppsCount_ = 0;

    int selectedIdx_ = 0;
    int hoverIdx_ = -1;
    bool searchFocused_ = true;
    bool isOpen_ = false;

    // Smooth scrolling & gliding selection pill
    float scrollTarget_ = 0.0f;
    LocalTween scrollT_{};
    LocalTween selYT_{};
    LocalTween selAlphaT_{};

    // Drawer entrance/exit (plush spring matching Dock & Dashboard)
    SpringValue revealSpring_{ 0.0f, 210.0f, 24.5f };
    float opacityT_ = 0.0f;
    float opacity_ = 0.0f;

    // Caret blink (active ONLY while open & focused)
    float caretTimer_ = 0.0f;
    bool caretVisible_ = true;

    // Right-click M3 context menu for app rows
    bool ctxMenuOpen_ = false;
    int ctxTargetIdx_ = -1;
    int ctxSelIdx_ = 0;
    Rect ctxMenuRect_{};
    LocalTween ctxMenuT_{};
};

} // namespace winlite
