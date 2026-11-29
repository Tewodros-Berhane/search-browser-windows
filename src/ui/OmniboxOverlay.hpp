#pragma once

#include "core/Motion.hpp"
#include "core/Preferences.hpp"
#include "engine/FaviconStore.hpp"
#include "engine/OmniboxController.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace search::ui {

struct OmniboxRowLayout {
    size_t offerIndex = 0;
    D2D1_RECT_F rect{};
};

struct OmniboxLayout {
    bool visible = false;
    bool overlay = false;
    D2D1_RECT_F stageRect{};
    D2D1_RECT_F scrimRect{};
    D2D1_RECT_F pillRect{};
    D2D1_RECT_F chipRect{};
    D2D1_RECT_F editRect{};
    D2D1_RECT_F listRect{};
    D2D1_RECT_F siteOfferRect{};
    bool hasSiteOffer = false;
    std::vector<OmniboxRowLayout> rows;
    bool showBreath = false;
};

/// Native Direct2D/DirectWrite floating pill, Breath pulse, Shake feedback, SiteChip/SiteOffer,
/// Dropdown, Selection, Completion Tail & Blinking Caret (`Omnibox.swift` parity — zero GDI HWND).
class OmniboxOverlay {
public:
    static constexpr float fieldMaxWidth = 560.0f;
    static constexpr float fieldHeight = 50.0f;
    static constexpr float fieldRadius = 14.0f;
    static constexpr float fieldPadX = 22.0f;
    static constexpr float listOffsetY = 8.0f;
    static constexpr float listInnerPad = 6.0f;
    static constexpr float rowHeight = 36.0f;
    static constexpr float rowRadius = 9.0f;
    static constexpr float iconSize = 14.0f;
    static constexpr float chipHeight = 22.0f;
    static constexpr float chipRadius = 7.0f;
    static constexpr float breathDurationSec = 2.6f;
    static constexpr float shakeDurationSec = 0.50f;
    static constexpr float caretBlinkSec = 0.53f;

    struct Callbacks {
        std::function<void(const engine::SubmitAction& action)> onSubmitAction;
        std::function<void()> onDismissed;
        std::function<void()> onFocusHomeTiles;
        std::function<void()> onInvalidate;
    };

    OmniboxOverlay() = default;
    ~OmniboxOverlay() = default;

    OmniboxOverlay(const OmniboxOverlay&) = delete;
    OmniboxOverlay& operator=(const OmniboxOverlay&) = delete;

    static OmniboxLayout computeLayout(const D2D1_RECT_F& stageDip,
                                       const D2D1_RECT_F& windowDip,
                                       const std::optional<D2D1_RECT_F>& inlineAnchorDip,
                                       const engine::OmniboxController& ctrl,
                                       const core::Preferences& prefs,
                                       bool homeThemed,
                                       float shakeOffsetDip = 0.0f);

    void tick(double dtSeconds,
              const motion::MotionPolicy& policy,
              const engine::OmniboxController& ctrl);
    bool needsTick(const engine::OmniboxController& ctrl) const noexcept;

    void render(ID2D1DeviceContext* ctx,
                IDWriteFactory* dwrite,
                const D2D1_RECT_F& stageDip,
                const D2D1_RECT_F& windowDip,
                const std::optional<D2D1_RECT_F>& inlineAnchorDip,
                const engine::OmniboxController& ctrl,
                const core::Preferences& prefs,
                const engine::FaviconStore* favicons,
                bool isDark,
                bool homeThemed);

    // --- Focus & Text Synchronization ---
    void setFocused(bool focused) noexcept;
    bool isFocused() const noexcept { return focused_; }
    void syncFromController(const engine::OmniboxController& ctrl, bool selectAll = false);
    void selectAll(const engine::OmniboxController& ctrl);
    size_t caretPos() const noexcept { return caretPos_; }
    size_t selStart() const noexcept { return std::min(selAnchor_, caretPos_); }
    size_t selEnd() const noexcept { return std::max(selAnchor_, caretPos_); }

    // --- Keyboard, Character, Mouse & Context Menu ---
    bool handleKeyDown(HWND hwnd,
                       UINT vk,
                       bool ctrlHeld,
                       bool shiftHeld,
                       bool altHeld,
                       engine::OmniboxController& ctrl,
                       const Callbacks& callbacks);
    bool handleChar(wchar_t ch,
                    engine::OmniboxController& ctrl,
                    const Callbacks& callbacks);

    bool onMouseMove(float xDip, float yDip, const engine::OmniboxController& ctrl);
    void clearHover() noexcept;
    bool onLeftDown(float xDip,
                    float yDip,
                    bool doubleClick,
                    engine::OmniboxController& ctrl,
                    const Callbacks& callbacks);
    bool onLeftUp(float xDip,
                  float yDip,
                  bool ctrlHeld,
                  bool shiftHeld,
                  engine::OmniboxController& ctrl,
                  const Callbacks& callbacks);
    bool onRightClick(HWND hwnd,
                      float xDip,
                      float yDip,
                      float dpiScale,
                      engine::OmniboxController& ctrl,
                      const Callbacks& callbacks);
    bool wantsIBeamCursor(float xDip, float yDip) const noexcept;
    bool wantsHandCursor(float xDip, float yDip) const noexcept;

    const OmniboxLayout& lastLayout() const noexcept { return lastLayout_; }

private:
    ID2D1Bitmap* bitmapForIcon(ID2D1DeviceContext* ctx,
                               const engine::DecodedIcon& icon,
                               const std::string& key);
    void ensureTextFormat(IDWriteFactory* dwrite, float fontSize);
    size_t hitTestTextPos(float xDip, const std::wstring& text) const;
    float xForTextPos(size_t pos, const std::wstring& text) const;
    void updateScrollToCaret(const std::wstring& fullText);
    void commitTypedText(const std::wstring& nextTypedW,
                         size_t nextCaret,
                         bool isDeletion,
                         engine::OmniboxController& ctrl);

    bool focused_ = true;
    bool mouseSelecting_ = false;
    bool listOnlyMode_ = false;
    std::wstring editW_;        // Current editable string matching ctrl.displayText()
    size_t caretPos_ = 0;       // Code-unit index inside editW_
    size_t selAnchor_ = 0;
    float scrollX_ = 0.0f;
    float fontSize_ = 15.5f;
    std::string lastSyncedDisplay_;

    OmniboxLayout lastLayout_;
    int hoveredRow_ = -1; // -2 for SiteOfferRow
    double breathPhase_ = 0.0;
    double caretPhase_ = 0.0;
    bool caretVisible_ = true;
    double shakeElapsed_ = 0.0;
    bool shaking_ = false;
    uint64_t seenRefusals_ = 0;

    ID2D1DeviceContext* cachedCtx_ = nullptr;
    IDWriteFactory* cachedDwrite_ = nullptr;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> textFmt_;
    std::unordered_map<std::string, Microsoft::WRL::ComPtr<ID2D1Bitmap>> faviconCache_;
};

} // namespace search::ui
