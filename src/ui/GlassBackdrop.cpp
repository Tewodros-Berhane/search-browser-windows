#include "ui/GlassBackdrop.hpp"

#include <algorithm>

#ifdef _WIN32
#include <dwmapi.h>
#endif

namespace search::ui {

float GlassBackdrop::tintAlpha(double glassClear) noexcept {
    const float cleared = std::clamp(static_cast<float>(glassClear), 0.0f, 1.0f);
    return (1.0f - cleared) * mostTint;
}

float GlassBackdrop::grainAlpha(double glassGrain) noexcept {
    const float grain = std::clamp(static_cast<float>(glassGrain), 0.0f, 1.0f);
    return grain * mostGrain;
}

BackdropKind GlassBackdrop::selectBackdropKind(bool glassy,
                                               design::GlassStyle style,
                                               uint32_t osBuildNumber) noexcept {
    if (!glassy) {
        return BackdropKind::None;
    }
    // Windows 11 22H2 (build 22621+) supports DWMWA_SYSTEMBACKDROP_TYPE natively.
    if (osBuildNumber >= 22621u) {
        return style == design::GlassStyle::Liquid ? BackdropKind::Win11MicaAlt
                                                   : BackdropKind::Win11Acrylic;
    }
    return BackdropKind::Win10Acrylic;
}

std::vector<uint8_t> GlassBackdrop::generateGrainTileBGRA(int size, uint32_t seed) {
    if (size <= 0) {
        return {};
    }
    std::vector<uint8_t> pixels(static_cast<size_t>(size) * static_cast<size_t>(size) * 4u, 0);
    uint32_t state = seed != 0 ? seed : 0x5E4A91B3u;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        // Bipolar premultiplied white/black noise (SpaceGradient.swift parity):
        // bright specks have RGB = alpha, dark specks have RGB = 0 with alpha.
        const uint8_t alpha = static_cast<uint8_t>((state >> 24) & 0xFFu);
        const bool isWhite = ((state >> 23) & 1u) != 0;
        const uint8_t rgb = isWhite ? alpha : 0u;
        pixels[i + 0] = rgb;
        pixels[i + 1] = rgb;
        pixels[i + 2] = rgb;
        pixels[i + 3] = alpha;
    }
    return pixels;
}

#ifdef _WIN32
namespace {

struct WinAccentPolicy {
    int accentState;
    int accentFlags;
    DWORD gradientColor;
    int animationId;
};

struct WinCompAttrData {
    int attribute;
    PVOID data;
    SIZE_T sizeOfData;
};

constexpr int kWcaAccentPolicy = 19;
constexpr int kAccentDisabled = 0;
constexpr int kAccentEnableAcrylicBlurBehind = 4;

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
#else
constexpr DWORD kDwmwaUseImmersiveDarkMode = DWMWA_USE_IMMERSIVE_DARK_MODE;
#endif

constexpr DWORD kDwmwaSystemBackdropType = 38;
constexpr int kDwmSbtNone = 1;
constexpr int kDwmSbtTransientWindow = 3; // Acrylic
constexpr int kDwmSbtTabbedWindow = 4;    // Mica Alt

void setWin10Accent(HWND hwnd, bool enableAcrylic, bool isDark) noexcept {
    using SetWcaFn = BOOL(WINAPI*)(HWND, WinCompAttrData*);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) {
        return;
    }
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wcast-function-type"
#endif
    auto fn = reinterpret_cast<SetWcaFn>(reinterpret_cast<void*>(GetProcAddress(user32, "SetWindowCompositionAttribute")));
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
    if (!fn) {
        return;
    }
    WinAccentPolicy policy{};
    if (enableAcrylic) {
        policy.accentState = kAccentEnableAcrylicBlurBehind;
        policy.accentFlags = 2;
        // ABGR subtle dark/light base tint
        policy.gradientColor = isDark ? 0x66141414u : 0x66F3F3F3u;
    } else {
        policy.accentState = kAccentDisabled;
    }
    WinCompAttrData data{kWcaAccentPolicy, &policy, sizeof(policy)};
    fn(hwnd, &data);
}

} // namespace

uint32_t GlassBackdrop::windowsBuildNumber() noexcept {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) {
        return 19045u;
    }
    auto fn = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")));
    if (!fn) {
        return 19045u;
    }
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    if (fn(&info) == 0) {
        return info.dwBuildNumber;
    }
    return 19045u;
}

void GlassBackdrop::applyToWindow(HWND hwnd,
                                  bool isDark,
                                  BackdropKind kind,
                                  design::RGBA fallbackBg) noexcept {
    (void)fallbackBg;
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }

    const BOOL darkFlag = isDark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkMode, &darkFlag, sizeof(darkFlag));

    const MARGINS margins{-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    const uint32_t build = windowsBuildNumber();
    if (build >= 22621u) {
        int backdrop = kDwmSbtNone;
        if (kind == BackdropKind::Win11Acrylic) {
            backdrop = kDwmSbtTransientWindow;
        } else if (kind == BackdropKind::Win11MicaAlt) {
            backdrop = kDwmSbtTabbedWindow;
        }
        DwmSetWindowAttribute(hwnd, kDwmwaSystemBackdropType, &backdrop, sizeof(backdrop));
    } else {
        setWin10Accent(hwnd, kind == BackdropKind::Win10Acrylic, isDark);
    }
}
#endif

} // namespace search::ui
