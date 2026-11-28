#pragma once

#ifdef _WIN32
#include <windows.h>
#endif

namespace search::ui {

/// Keeps popover arrows clear of rounded popover corners and inside monitor work area (PopoverSide.swift parity).
struct PopoverSide {
    static constexpr double clearance = 52.0;

    enum class Turn { None, Above, Under };

    struct Rect {
        double x = 0.0;
        double y = 0.0;
        double width = 0.0;
        double height = 0.0;

        constexpr double minX() const noexcept { return x; }
        constexpr double maxX() const noexcept { return x + width; }
        constexpr double midX() const noexcept { return x + width * 0.5; }
        constexpr double minY() const noexcept { return y; }
        constexpr double maxY() const noexcept { return y + height; }
        constexpr double midY() const noexcept { return y + height * 0.5; }
    };

    struct Size {
        double width = 0.0;
        double height = 0.0;
    };

    struct Offset {
        double dx = 0.0;
        double dy = 0.0;
        bool operator==(const Offset&) const = default;
    };

    struct Placement {
        Turn turn = Turn::None;
        Offset move{};
        bool operator==(const Placement&) const = default;
    };

    /// Minimum shift bringing `middle` at least `clearance` away from `[low, high]`.
    static double shift(double middle, double low, double high) noexcept;

    /// Computes turn & anchor shift in Windows top-left Y-down screen DIP coordinates.
    static Placement placement(const Rect& frame, const Rect& room, bool beside) noexcept;

    /// True if shift moves the anchor arrow off the triggering button.
    static bool strays(const Offset& move, const Size& anchorSize) noexcept;

    /// Clamps anchor shift within the button's own bounds so arrows stay pinned to the button.
    static Offset kept(const Offset& move, const Size& anchorSize) noexcept;

#ifdef _WIN32
    /// Resolves monitor work area (`rcWork`) in DIPs containing `anchorScreenDip`.
    static Rect monitorWorkArea(HWND hwnd, const Rect& anchorScreenDip) noexcept;
#endif
};

} // namespace search::ui
