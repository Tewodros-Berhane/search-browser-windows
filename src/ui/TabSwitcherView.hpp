#pragma once

#include "core/DesignTokens.hpp"
#include "core/Motion.hpp"
#include "core/Preferences.hpp"
#include "core/TabSwitcher.hpp"
#include "engine/FaviconStore.hpp"
#include "engine/SleepScheduler.hpp"
#include "engine/TabManager.hpp"
#include "ui/PinOverlays.hpp"
#include "ui/TabChromeLayout.hpp"
#include "ui/TabGroupView.hpp"
#include "ui/TabHighlight.hpp"

#include <d2d1_1.h>
#include <dwrite.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace search::ui {

struct SwitcherCardEntry {
    uint64_t tabId = 0;
    std::string chromeId;
    std::string label;
    std::string url;
    std::string monogram;
    bool isBlank = false;
    bool isPrivate = false;
    bool asleep = false;
    bool muted = false;
    bool isMoon = false;
    std::shared_ptr<engine::KeptPicture> preview;
};

/// Ctrl+Tab MRU card ring overlay (`TabSwitcher.swift` parity).
class TabSwitcherView {
public:
    static constexpr size_t maxCandidates = core::TabSwitcher::kMaxCandidates; // 10
    static constexpr size_t columns = core::TabSwitcher::kColumns;             // 5
    static constexpr size_t maxMoons = core::TabSwitcher::kMaxMoons;           // 9
    static constexpr float gridGapDip = 8.0f;
    static constexpr float panelPadDip = 12.0f;
    static constexpr float panelRadiusDip = 12.0f;
    static constexpr float cardRadiusDip = 8.0f;
    static constexpr float previewRadiusDip = 5.0f;
    static constexpr float maxCardWidthDip = 176.0f;
    static constexpr float minCardWidthDip = 72.0f;
    static constexpr float moonScale = 0.62f;

    struct CardLayout {
        SwitcherCardEntry entry;
        ChromeBox rect;
        ChromeBox previewRect;
        ChromeBox iconRect;
        ChromeBox titleRect;
        ChromeBox muteRect;
        bool selected = false;
    };

    struct Layout {
        bool visible = false;
        bool showLegend = false;
        bool selectedIsMoon = false;
        ChromeBox backdropRect;
        ChromeBox panelRect;
        ChromeBox legendRect;
        std::vector<CardLayout> cards;
        std::vector<CardLayout> moonCards;
        std::vector<std::pair<std::string, core::ChromeRect>> switcherRects;
    };

    struct Callbacks {
        std::function<void(std::string_view chromeId)> onPick;
        std::function<void()> onCancel;
    };

    void setCallbacks(Callbacks cb);

    static std::vector<SwitcherCardEntry> buildEntries(const core::TabSwitcher& switcher,
                                                     const engine::TabManager& tabManager);

    const Layout& computeLayout(float clientWidthDip,
                                float clientHeightDip,
                                const core::TabSwitcher& switcher,
                                const core::Preferences& prefs,
                                const std::vector<SwitcherCardEntry>& entries);

    void render(ID2D1DeviceContext* ctx,
                IDWriteFactory* dwrite,
                const core::TabSwitcher& switcher,
                const core::Preferences& prefs,
                const std::vector<SwitcherCardEntry>& entries,
                const engine::FaviconStore* favicons,
                const motion::MotionPolicy& policy,
                bool isDark);

    bool onMouseMove(float xDip, float yDip, core::TabSwitcher& switcher);
    bool onLeftClick(float xDip, float yDip, core::TabSwitcher& switcher);
    bool tick(double dtSeconds, const motion::MotionPolicy& policy) noexcept;
    void resetCaches() noexcept;

    const Layout& lastLayout() const noexcept { return lastLayout_; }
    LensMotion& selectionHighlight() noexcept { return selectionLens_; }

private:
    Callbacks callbacks_;
    Layout lastLayout_;
    LensMotion selectionLens_;
    ChromeBitmapCache iconCache_;
    std::unordered_map<std::string, KeptPictureBitmapCache> previewCaches_;
};

} // namespace search::ui
