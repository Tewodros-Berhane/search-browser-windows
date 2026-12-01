#pragma once

#include "core/Archive.hpp"
#include "core/DesignTokens.hpp"
#include "core/Preferences.hpp"
#include "engine/FaviconStore.hpp"
#include "ui/TabChromeLayout.hpp"
#include "ui/TabGroupView.hpp"

#include <d2d1_1.h>
#include <dwrite.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::ui {

/// Dedicated Direct2D view & layout model for `search://archive` (`Archive.swift` / `ArchivePanel` parity).
class ArchiveView {
public:
    static constexpr float plateMaxWidthDip = 600.0f;
    static constexpr float cardRadiusDip = 11.0f;
    static constexpr float rowHeightDip = 48.0f; // padding vertical 9 + title + subtitle
    static constexpr float iconSizeDip = 16.0f;

    enum class HitKind { None, ArchiveRow, RemoveButton, ClearButton };

    struct HitTarget {
        HitKind kind = HitKind::None;
        std::string entryId;
        std::string url;
        ChromeBox rect;
    };

    struct DaySection {
        std::string header;
        ChromeBox headerRect;
        ChromeBox cardRect;
        struct Row {
            core::ArchivedTab entry;
            ChromeBox rect;
            ChromeBox iconRect;
            ChromeBox titleRect;
            ChromeBox siteRect;
            ChromeBox clockOrRemoveRect;
            std::string clockText;
            bool hovered = false;
            bool removeHovered = false;
        };
        std::vector<Row> rows;
    };

    struct Layout {
        bool isEmpty = true;
        std::string emptyMessage;
        ChromeBox emptyCardRect;
        std::vector<DaySection> sections;
        ChromeBox footerRect;
        std::string footerText;
        ChromeBox clearButtonRect;
        bool clearHovered = false;
        float bottomY = 0.0f;
        std::vector<HitTarget> hits; // Paint order; reverse for RemoveButton over Row
    };

    struct Callbacks {
        std::function<void(const std::string& url, bool background)> onReopenUrl;
        std::function<void(std::string_view entryId)> onRemoved;
        std::function<void()> onCleared;
    };

    void setCallbacks(Callbacks cb);

    static std::string emptyStateMessage(std::string_view huntQuery,
                                         const core::Preferences& prefs) noexcept;

    const Layout& computeLayout(float colLeftDip,
                                float colRightDip,
                                float startYDip,
                                std::string_view huntQuery,
                                const core::Archive* archive,
                                const core::Preferences& prefs,
                                std::optional<double> nowUnixOverride = std::nullopt);

    void render(ID2D1DeviceContext* ctx,
                IDWriteFactory* dwrite,
                ID2D1SolidColorBrush* brush,
                const core::Preferences& prefs,
                const engine::FaviconStore* favicons,
                bool isDark);

    HitTarget hitTest(float xDip, float yDip) const noexcept;
    bool onMouseMove(float xDip, float yDip) noexcept;
    bool onLeftClick(float xDip, float yDip, bool background, core::Archive* archive);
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
