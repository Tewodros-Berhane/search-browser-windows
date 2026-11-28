#include "ui/PopoverSide.hpp"

#include <algorithm>
#include <cmath>

namespace search::ui {

double PopoverSide::shift(double middle, double low, double high) noexcept {
    if (high - low < 2.0 * clearance) {
        return 0.0;
    }
    return std::clamp(middle, low + clearance, high - clearance) - middle;
}

PopoverSide::Placement PopoverSide::placement(const Rect& frame, const Rect& room, bool beside) noexcept {
    const double dx = shift(frame.midX(), room.minX(), room.maxX());
    if (!beside) {
        return {Turn::None, {dx, 0.0}};
    }
    const double dy = shift(frame.midY(), room.minY(), room.maxY());
    if (std::abs(dy) <= frame.height * 0.5) {
        return {Turn::None, {0.0, dy}};
    }
    // Windows Y grows downward: positive `dy` means anchor was near the top edge, so flip Under;
    // negative `dy` means anchor was near the bottom edge, so flip Above.
    return {dy > 0.0 ? Turn::Under : Turn::Above, {dx, 0.0}};
}

bool PopoverSide::strays(const Offset& move, const Size& anchorSize) noexcept {
    return std::abs(move.dx) > anchorSize.width * 0.5 || std::abs(move.dy) > anchorSize.height * 0.5;
}

PopoverSide::Offset PopoverSide::kept(const Offset& move, const Size& anchorSize) noexcept {
    const double rx = anchorSize.width * 0.5;
    const double ry = anchorSize.height * 0.5;
    return {std::clamp(move.dx, -rx, rx), std::clamp(move.dy, -ry, ry)};
}

#ifdef _WIN32
namespace {
double dpiScaleForMonitor(HMONITOR mon, double fallbackScale) noexcept {
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (!shcore) {
        return fallbackScale;
    }
    auto fn = reinterpret_cast<GetDpiForMonitorFn>(
        reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor")));
    UINT dpiX = 96;
    UINT dpiY = 96;
    double result = fallbackScale;
    if (fn && SUCCEEDED(fn(mon, 0 /* MDT_EFFECTIVE_DPI */, &dpiX, &dpiY)) && dpiX > 0) {
        result = static_cast<double>(dpiX) / 96.0;
    }
    FreeLibrary(shcore);
    return result;
}
} // namespace

PopoverSide::Rect PopoverSide::monitorWorkArea(HWND hwnd, const Rect& anchorScreenDip) noexcept {
    const UINT winDpi = (hwnd && IsWindow(hwnd)) ? GetDpiForWindow(hwnd) : 96u;
    const double winScale = winDpi > 0u ? static_cast<double>(winDpi) / 96.0 : 1.0;

    RECT pxRect{
        static_cast<LONG>(std::round(anchorScreenDip.minX() * winScale)),
        static_cast<LONG>(std::round(anchorScreenDip.minY() * winScale)),
        static_cast<LONG>(std::round(anchorScreenDip.maxX() * winScale)),
        static_cast<LONG>(std::round(anchorScreenDip.maxY() * winScale)),
    };
    HMONITOR mon = MonitorFromRect(&pxRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        const double monScale = dpiScaleForMonitor(mon, winScale);
        const RECT& w = mi.rcWork;
        return {
            static_cast<double>(w.left) / monScale,
            static_cast<double>(w.top) / monScale,
            static_cast<double>(w.right - w.left) / monScale,
            static_cast<double>(w.bottom - w.top) / monScale,
        };
    }
    return {0.0, 0.0, 1920.0, 1080.0};
}
#endif

} // namespace search::ui
