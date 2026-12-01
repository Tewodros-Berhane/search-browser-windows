#pragma once

#include "core/DesignTokens.hpp"
#include "core/Preferences.hpp"
#include "engine/FaviconStore.hpp"
#include "engine/PlayerController.hpp"
#include "engine/TabManager.hpp"
#include "ui/TabChromeLayout.hpp"
#include "ui/TabGroupView.hpp"

#include <d2d1_1.h>
#include <dwrite.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace search::ui {

struct PlayerRowEntry {
    uint64_t tabId = 0;
    std::string label;
    std::string url;
    std::string monogram;
    bool stilled = false;
    bool isPrivate = false;
};

/// Stacked background media mini-player rows above sidebar footer (`Player.swift` + `Side.swift` parity).
class PlayerView {
public:
    static constexpr float cardRadiusDip = design::HighlightTokens::tabCornerRadius; // 9
    static constexpr float bottomGapDip = design::Metrics::playerGap;                // 4
    static constexpr float cardGapDip = 2.0f;

    enum class HitKind { None, RowCard, PlayPauseButton, PutAwayButton };

    struct HitTarget {
        HitKind kind = HitKind::None;
        uint64_t tabId = 0;
        ChromeBox rect;
    };

    struct RenderedCard {
        PlayerRowEntry entry;
        ChromeBox rect;
        ChromeBox iconRect;
        ChromeBox titleRect;
        ChromeBox playPauseRect;
        ChromeBox putAwayRect;
        bool hovered = false;
        bool hoveredPlayPause = false;
        bool hoveredPutAway = false;
    };

    struct Layout {
        bool visible = false;
        ChromeBox totalRect;
        std::vector<RenderedCard> cards;
        std::vector<HitTarget> hits; // Paint order; inspect reverse for button priority
    };

    struct Callbacks {
        std::function<void(uint64_t tabId)> onGoToPlayer;
        std::function<void(uint64_t tabId)> onToggleStill; // Pause if playing, Play if stilled
        std::function<void(uint64_t tabId)> onPutAway;     // handPause when stilled && hovering
    };

    void setCallbacks(Callbacks cb);

    static bool shouldShow(const core::Preferences& prefs,
                           const std::vector<PlayerRowEntry>& entries) noexcept;

    static std::vector<PlayerRowEntry> buildEntries(const engine::PlayerController& player,
                                                    const engine::TabManager& tabManager,
                                                    const core::Preferences& prefs);

    static float requiredHeight(const core::Preferences& prefs, size_t count) noexcept;

    const Layout& computeLayout(const ChromeBox& regionDip,
                                const core::Preferences& prefs,
                                const std::vector<PlayerRowEntry>& entries);

    void render(ID2D1DeviceContext* ctx,
                IDWriteFactory* dwrite,
                const ChromeBox& regionDip,
                const core::Preferences& prefs,
                const std::vector<PlayerRowEntry>& entries,
                const engine::FaviconStore* favicons,
                bool isDark,
                bool isFrameSurface);

    HitTarget hitTest(float xDip, float yDip) const noexcept;
    bool onMouseMove(float xDip, float yDip) noexcept;
    bool onLeftClick(float xDip, float yDip);
    void clearHover() noexcept { hovered_ = HitTarget{}; }
    bool wantsHandCursor(float xDip, float yDip) const noexcept;
    const Layout& lastLayout() const noexcept { return lastLayout_; }

private:
    Callbacks callbacks_;
    Layout lastLayout_;
    HitTarget hovered_;
    ChromeBitmapCache iconCache_;
};

} // namespace search::ui
