#include "notifications.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace winlite {
namespace {

inline float clampf(float v, float lo, float hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline float clamp01(float v) noexcept {
    return clampf(v, 0.0f, 1.0f);
}

inline bool stepToward(float& cur, float target, float dt, float speed, float eps = 0.002f) noexcept {
    float diff = target - cur;
    if (std::fabs(diff) <= eps) {
        cur = target;
        return false;
    }
    float k = 1.0f - std::exp(-speed * dt);
    cur += diff * k;
    if (std::fabs(target - cur) <= eps) {
        cur = target;
        return false;
    }
    return true;
}

inline float cubicBezierOvershoot(float t) noexcept {
    t = clamp01(t);
    const float c1 = 1.32f;
    const float c3 = c1 + 1.0f;
    float u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

inline float effectiveBorder(const AppState& state) noexcept {
    return (state.config.borderEnabled && !state.fullscreenHidden) ? state.config.borderThickness : 0.0f;
}

std::wstring formatRelativeTime(uint64_t nowMs, uint64_t tsMs) {
    if (tsMs == 0 || nowMs <= tsMs) return L"now";
    uint64_t sec = (nowMs - tsMs) / 1000;
    if (sec < 45) return L"now";
    uint64_t mins = sec / 60;
    if (mins < 60) {
        wchar_t buf[24]{};
        std::swprintf(buf, 24, L"%llum", static_cast<unsigned long long>(mins));
        return buf;
    }
    uint64_t hrs = mins / 60;
    if (hrs < 24) {
        wchar_t buf[24]{};
        std::swprintf(buf, 24, L"%lluh", static_cast<unsigned long long>(hrs));
        return buf;
    }
    uint64_t days = hrs / 24;
    wchar_t buf[24]{};
    std::swprintf(buf, 24, L"%llud", static_cast<unsigned long long>(days));
    return buf;
}

} // namespace

Color NotificationsModule::accentColor(ToastKind kind, const Palette& p, bool isDark) const noexcept {
    switch (kind) {
        case ToastKind::Success:
            return isDark ? Color::fromHex(0x7ED6A7) : Color::fromHex(0x1E7E4D);
        case ToastKind::Warning:
            return isDark ? Color::fromHex(0xF5C77E) : Color::fromHex(0x9A6300);
        case ToastKind::Error:
            return p.error;
        case ToastKind::Info:
        default:
            return p.primary;
    }
}

wchar_t NotificationsModule::kindGlyph(ToastKind kind) const noexcept {
    switch (kind) {
        case ToastKind::Success: return icons::CheckMark;
        case ToastKind::Warning: return icons::Warning;
        case ToastKind::Error:   return icons::Error;
        case ToastKind::Info:
        default:                 return icons::Info;
    }
}

NotificationsModule::LayoutInfo NotificationsModule::computeLayout(const AppState& state) const {
    LayoutInfo L{};

    // Header buttons (right-aligned)
    const float headerCenterY = 14.0f + (kHeaderH - 14.0f) * 0.5f;
    const float clearW = 66.0f;
    const float pillH = 28.0f;
    L.clearBtn = { kWidth - kPadX - clearW, headerCenterY - pillH * 0.5f, clearW, pillH };
    const float dndW = 58.0f;
    L.dndBtn = { L.clearBtn.x - 8.0f - dndW, headerCenterY - pillH * 0.5f, dndW, pillH };

    // Scrollable list region
    const float listTop = kHeaderH + 8.0f;
    L.listRect = { kPadX, listTop, kWidth - kPadX * 2.0f, kHeight - listTop - 16.0f };

    // Order newest first (timestamp desc, id desc)
    std::vector<const NotificationItem*> ordered;
    ordered.reserve(state.notifications.size());
    for (const auto& n : state.notifications) ordered.push_back(&n);
    std::sort(ordered.begin(), ordered.end(),
              [](const NotificationItem* a, const NotificationItem* b) {
                  if (a->timestampMs != b->timestampMs) return a->timestampMs > b->timestampMs;
                  return a->id > b->id;
              });

    float y = 0.0f;
    L.cards.reserve(ordered.size());
    for (const NotificationItem* n : ordered) {
        bool hasBody = !n->body.empty();
        float ch = hasBody ? 84.0f : 58.0f;
        CardLayout cl{};
        cl.id = n->id;
        cl.item = n;
        cl.hasBody = hasBody;
        cl.rect = { 0.0f, y, L.listRect.w, ch };
        cl.closeBtn = { L.listRect.w - 30.0f, y + 8.0f, 22.0f, 22.0f };
        L.cards.push_back(cl);
        y += ch + kCardGap;
    }

    if (!ordered.empty()) y -= kCardGap;
    L.contentH = y;
    L.maxScroll = std::max(0.0f, L.contentH - L.listRect.h);
    return L;
}

Rect NotificationsModule::getBounds(const AppState& state) const {
    float b = effectiveBorder(state);
    return {
        state.monitorW - b - kWidth,
        b,
        kWidth,
        kHeight
    };
}

void NotificationsModule::layout(const AppState& state) {
    LayoutInfo L = computeLayout(state);
    scrollTarget_ = clampf(scrollTarget_, 0.0f, L.maxScroll);
    scrollY_ = clampf(scrollY_, 0.0f, L.maxScroll);
}

void NotificationsModule::onOpen(const AppState& state) {
    open_ = true;
    openAnim_ = 0.0f;
    scrollY_ = 0.0f;
    scrollTarget_ = 0.0f;
    hoverDnd_ = false;
    hoverClear_ = false;
    hoverCardId_ = -1;
    hoverCloseId_ = -1;
    dndActiveAnim_ = state.dnd ? 1.0f : 0.0f;

    if (state.unreadNotifications > 0) {
        state.emit(Action::simple(ActionKind::MarkNotificationsRead));
    }
}

void NotificationsModule::onClose() {
    open_ = false;
    hoverDnd_ = false;
    hoverClear_ = false;
    hoverCardId_ = -1;
    hoverCloseId_ = -1;
}

bool NotificationsModule::update(float dt, const AppState& state) {
    dt = clampf(dt, 0.0005f, 0.05f);
    const float scale = (state.config.animScale > 0.05f) ? state.config.animScale : 1.0f;
    const float spFast = 18.0f / scale;

    bool animating = false;
    if (open_) {
        animating |= stepToward(openAnim_, 1.0f, dt, 14.0f / scale, 0.002f);
    }

    LayoutInfo L = computeLayout(state);
    scrollTarget_ = clampf(scrollTarget_, 0.0f, L.maxScroll);
    animating |= stepToward(scrollY_, scrollTarget_, dt, 18.0f / scale, 0.25f);

    animating |= stepToward(dndHoverAnim_, hoverDnd_ ? 1.0f : 0.0f, dt, spFast);
    animating |= stepToward(dndActiveAnim_, state.dnd ? 1.0f : 0.0f, dt, 14.0f / scale);
    animating |= stepToward(clearHoverAnim_, hoverClear_ ? 1.0f : 0.0f, dt, spFast);
    return animating;
}

void NotificationsModule::render(RenderCtx& ctx, const AppState& state) {
    const LayoutInfo L = computeLayout(state);
    const Palette& p = state.palette;
    const float R = clampf(state.config.drawerCornerRadius, 0.0f, 36.0f);

    const float openEased = cubicBezierOvershoot(openAnim_);
    const float slideX = (1.0f - openEased) * 16.0f;
    const float slideY = (1.0f - openEased) * -14.0f;
    const bool useOpenAnim = openAnim_ < 0.998f;

    ctx.pushClipRect({ 0.0f, 0.0f, kWidth, kHeight });
    if (useOpenAnim) {
        ctx.pushOpacity(clamp01(openAnim_));
        ctx.pushTranslate(slideX, slideY);
    }

    // Drawer base melting seamlessly into top and right frame border (only bottom-left rounded R=22!)
    Color baseSurface = p.surface.withAlpha(clampf(state.config.surfaceAlpha, 0.88f, 1.0f));
    ctx.fillRoundedRect({ 0.0f, -R, kWidth + R, kHeight + R }, R, baseSurface);
    ctx.strokeRoundedRect({ 0.5f, -R, kWidth + R, kHeight + R - 0.5f }, R, 1.0f,
                          p.outlineVariant.mulAlpha(0.45f));

    // ========================================================================
    // Header: Title + Unread Badge + DND Toggle + Clear All
    // ========================================================================
    {
        std::wstring title = L"Notifications";
        Vec2 tSz = ctx.measureText(title, 15.5f, FontWeight::SemiBold, FontFamily::Sans);
        Rect titleR = { kPadX, 14.0f, tSz.x + 2.0f, kHeaderH - 14.0f };
        ctx.drawText(title, titleR, 15.5f, FontWeight::SemiBold, p.onSurface,
                     HAlign::Left, VAlign::Center, FontFamily::Sans, false, false);

        if (state.unreadNotifications > 0) {
            std::wstring countStr = std::to_wstring(state.unreadNotifications);
            float bw = (state.unreadNotifications >= 10) ? 24.0f : 20.0f;
            Rect badge = { titleR.right() + 7.0f, titleR.centerY() - 9.5f, bw, 19.0f };
            ctx.fillRoundedRect(badge, 9.5f, p.primary);
            ctx.drawText(countStr, badge, 10.0f, FontWeight::Bold, p.onPrimary,
                         HAlign::Center, VAlign::Center, FontFamily::Sans, false, true);
        }

        // DND toggle pill
        Color dndOffBg = Color::lerp(p.surfaceContainerHigh, p.surfaceContainerHighest, dndHoverAnim_);
        Color dndOnBg = Color::lerp(p.primaryContainer, Color::lerp(p.primaryContainer, p.primary, 0.16f),
                                    dndHoverAnim_);
        Color dndBg = Color::lerp(dndOffBg, dndOnBg, dndActiveAnim_);
        Color dndFg = Color::lerp(p.onSurfaceVariant, p.onPrimaryContainer, dndActiveAnim_);
        ctx.fillRoundedRect(L.dndBtn, 14.0f, dndBg);
        ctx.drawIconGlyph(state.dnd ? icons::BellOff : icons::Bell,
                          { L.dndBtn.x + 6.0f, L.dndBtn.y, 18.0f, L.dndBtn.h },
                          12.0f, dndFg);
        ctx.drawText(L"DND", { L.dndBtn.x + 22.0f, L.dndBtn.y, L.dndBtn.w - 26.0f, L.dndBtn.h },
                     10.5f, FontWeight::SemiBold, dndFg,
                     HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);

        // Clear All button
        bool hasAny = !state.notifications.empty();
        float clearAlpha = hasAny ? 1.0f : 0.42f;
        ctx.pushOpacity(clearAlpha);
        Color clearBg = Color::lerp(p.surfaceContainerHigh, p.error.withAlpha(0.22f),
                                    hasAny ? clearHoverAnim_ : 0.0f);
        Color clearFg = Color::lerp(p.onSurfaceVariant, p.error,
                                    hasAny ? clearHoverAnim_ : 0.0f);
        ctx.fillRoundedRect(L.clearBtn, 14.0f, clearBg);
        ctx.drawText(L"Clear All", L.clearBtn, 10.5f, FontWeight::SemiBold, clearFg,
                     HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
        ctx.popOpacity();
    }

    // Hairline divider beneath header
    ctx.fillLine({ kPadX, kHeaderH + 1.0f }, { kWidth - kPadX, kHeaderH + 1.0f },
                 1.0f, p.outlineVariant.mulAlpha(0.28f), false);

    // ========================================================================
    // Notification List or Empty State
    // ========================================================================
    ctx.pushClipRect(L.listRect);

    if (L.cards.empty()) {
        float cx = L.listRect.centerX();
        float cy = L.listRect.centerY() - 18.0f;
        ctx.fillCircle(cx, cy, 30.0f, p.surfaceContainer);
        ctx.strokeCircle(cx, cy, 30.0f, 1.0f, p.outlineVariant.mulAlpha(0.32f));
        ctx.drawIconGlyph(icons::Bell, { cx - 18.0f, cy - 18.0f, 36.0f, 36.0f },
                          20.0f, p.primary.mulAlpha(0.85f));
        ctx.drawText(L"You're all caught up",
                     { L.listRect.x, cy + 42.0f, L.listRect.w, 22.0f },
                     14.0f, FontWeight::SemiBold, p.onSurface,
                     HAlign::Center, VAlign::Center, FontFamily::Sans, false, false);
        ctx.drawText(L"Apps & system notifications appear here",
                     { L.listRect.x + 12.0f, cy + 64.0f, L.listRect.w - 24.0f, 18.0f },
                     11.2f, FontWeight::Regular, p.onSurfaceVariant.mulAlpha(0.78f),
                     HAlign::Center, VAlign::Center, FontFamily::Sans, true, false);
    } else {
        for (const auto& cl : L.cards) {
            const NotificationItem& n = *cl.item;
            Rect card = {
                L.listRect.x + cl.rect.x,
                L.listRect.y + cl.rect.y - scrollY_,
                cl.rect.w,
                cl.rect.h
            };
            if (card.bottom() < L.listRect.top() - 6.0f ||
                card.top() > L.listRect.bottom() + 6.0f) {
                continue;
            }

            const bool isHover = (hoverCardId_ == cl.id);
            const bool isCloseHover = (hoverCloseId_ == cl.id);
            Color accent = accentColor(n.kind, p, state.isDark);

            ctx.fillRoundedRect(card, 16.0f,
                                isHover ? p.surfaceContainerHigh : p.surfaceContainer);
            ctx.strokeRoundedRect(card.inset(0.5f), 15.5f, 1.0f,
                                  p.outlineVariant.mulAlpha(isHover ? 0.44f : 0.25f));

            // Left colored accent strip
            ctx.fillRoundedRect({ card.x + 1.5f, card.y + 11.0f, 3.5f, card.h - 22.0f },
                                1.75f, accent);

            // Icon badge
            Rect badge = { card.x + 14.0f, card.y + 14.0f, 28.0f, 28.0f };
            ctx.fillCircle(badge.centerX(), badge.centerY(), 14.0f, accent.mulAlpha(0.18f));
            ctx.drawIconGlyph(kindGlyph(n.kind), badge, 13.0f, accent);

            // Top meta line: app • relative time (+ unread dot)
            float tx = badge.right() + 10.0f;
            float tw = card.right() - tx - 34.0f;
            std::wstring app = n.app.empty() ? L"System" : n.app;
            std::wstring meta = app + L"  \u2022  " + formatRelativeTime(state.nowMs, n.timestampMs);
            if (!n.read) {
                ctx.fillCircle(tx + 3.0f, card.y + 16.5f, 3.0f, p.primary);
                ctx.drawText(meta, { tx + 10.0f, card.y + 9.0f, tw - 10.0f, 15.0f },
                             10.0f, FontWeight::Medium, p.onSurfaceVariant,
                             HAlign::Left, VAlign::Center, FontFamily::Sans, true, true);
            } else {
                ctx.drawText(meta, { tx, card.y + 9.0f, tw, 15.0f },
                             10.0f, FontWeight::Medium, p.onSurfaceVariant.mulAlpha(0.85f),
                             HAlign::Left, VAlign::Center, FontFamily::Sans, true, true);
            }

            // Title & optional wrapped body (2 lines max)
            ctx.drawText(n.title, { tx, card.y + 24.0f, tw + 18.0f, 20.0f },
                         12.5f, FontWeight::SemiBold, p.onSurface,
                         HAlign::Left, VAlign::Center, FontFamily::Sans, true, false);
            if (cl.hasBody) {
                ctx.drawText(n.body, { tx, card.y + 44.0f, tw + 22.0f, 32.0f },
                             11.2f, FontWeight::Regular, p.onSurfaceVariant,
                             HAlign::Left, VAlign::Top, FontFamily::Sans, true, false);
            }

            // Hover dismiss '×' button
            if (isHover || isCloseHover) {
                Rect closeR = {
                    L.listRect.x + cl.closeBtn.x,
                    L.listRect.y + cl.closeBtn.y - scrollY_,
                    cl.closeBtn.w,
                    cl.closeBtn.h
                };
                ctx.fillCircle(closeR.centerX(), closeR.centerY(), 11.0f,
                               isCloseHover ? p.error.withAlpha(0.24f) : p.surfaceContainerHighest);
                ctx.drawIconGlyph(icons::Close, closeR, 9.0f,
                                  isCloseHover ? p.error : p.onSurfaceVariant);
            }
        }

        // Thin scrollbar when list overflows
        if (L.maxScroll > 1.0f) {
            float barX = L.listRect.right() + 4.0f;
            float barH = L.listRect.h;
            float thumbH = std::max(26.0f, barH * (barH / L.contentH));
            float frac = clamp01(scrollY_ / L.maxScroll);
            float thumbY = L.listRect.y + frac * (barH - thumbH);
            ctx.fillRoundedRect({ barX, L.listRect.y, 3.5f, barH }, 1.75f,
                                p.surfaceContainerHighest.mulAlpha(0.32f));
            ctx.fillRoundedRect({ barX, thumbY, 3.5f, thumbH }, 1.75f, p.primary.mulAlpha(0.62f));
        }
    }

    ctx.popClipRect();

    if (useOpenAnim) {
        ctx.popTransform();
        ctx.popOpacity();
    }
    ctx.popClipRect();
}

bool NotificationsModule::onMouseMove(float x, float y, const AppState& state) {
    LayoutInfo L = computeLayout(state);
    bool nextDnd = L.dndBtn.contains(x, y);
    bool nextClear = L.clearBtn.contains(x, y) && !state.notifications.empty();

    int nextCard = -1;
    int nextClose = -1;
    if (L.listRect.contains(x, y)) {
        for (const auto& cl : L.cards) {
            Rect card = {
                L.listRect.x + cl.rect.x,
                L.listRect.y + cl.rect.y - scrollY_,
                cl.rect.w,
                cl.rect.h
            };
            if (card.contains(x, y)) {
                nextCard = cl.id;
                Rect closeR = {
                    L.listRect.x + cl.closeBtn.x,
                    L.listRect.y + cl.closeBtn.y - scrollY_,
                    cl.closeBtn.w,
                    cl.closeBtn.h
                };
                if (closeR.contains(x, y)) nextClose = cl.id;
                break;
            }
        }
    }

    if (nextDnd != hoverDnd_ || nextClear != hoverClear_ ||
        nextCard != hoverCardId_ || nextClose != hoverCloseId_) {
        hoverDnd_ = nextDnd;
        hoverClear_ = nextClear;
        hoverCardId_ = nextCard;
        hoverCloseId_ = nextClose;
        return true;
    }
    return false;
}

void NotificationsModule::onMouseLeave() {
    hoverDnd_ = false;
    hoverClear_ = false;
    hoverCardId_ = -1;
    hoverCloseId_ = -1;
}

bool NotificationsModule::onMouseDown(float x, float y, int button, const AppState& state) {
    if (button != 0) return false;
    LayoutInfo L = computeLayout(state);

    if (L.dndBtn.contains(x, y)) {
        state.emit(Action::simple(ActionKind::ToggleDnd));
        return true;
    }
    if (L.clearBtn.contains(x, y) && !state.notifications.empty()) {
        state.emit(Action::simple(ActionKind::ClearAllNotifications));
        scrollTarget_ = 0.0f;
        return true;
    }
    if (L.listRect.contains(x, y)) {
        for (const auto& cl : L.cards) {
            Rect closeR = {
                L.listRect.x + cl.closeBtn.x,
                L.listRect.y + cl.closeBtn.y - scrollY_,
                cl.closeBtn.w,
                cl.closeBtn.h
            };
            if (closeR.contains(x, y)) {
                Action a;
                a.kind = ActionKind::DismissNotification;
                a.intVal = cl.id;
                state.emit(a);
                return true;
            }
        }
    }
    return false;
}

bool NotificationsModule::onMouseWheel(float x, float y, float delta, const AppState& state) {
    (void)x; (void)y;
    LayoutInfo L = computeLayout(state);
    if (L.maxScroll <= 0.5f) return false;
    scrollTarget_ = clampf(scrollTarget_ - delta * 48.0f, 0.0f, L.maxScroll);
    return true;
}

bool NotificationsModule::onKeyDown(UINT vk, bool ctrl, bool shift, bool alt, const AppState& state) {
    (void)ctrl; (void)shift; (void)alt;
    if (vk == VK_ESCAPE) {
        state.emit(Action::closeDrawer());
        return true;
    }
    return false;
}

} // namespace winlite
