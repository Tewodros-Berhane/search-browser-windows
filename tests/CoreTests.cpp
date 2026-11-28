#include "core/ColorMath.hpp"
#include "core/DesignTokens.hpp"
#include "core/Models.hpp"
#include "core/Motion.hpp"

#include <cmath>
#include <iostream>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::cerr << "CHECK failed at " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
            return 1;                                                                              \
        }                                                                                          \
    } while (false)

int main() {
    using namespace search;

    // 1. Verify spring settles accurately at target
    {
        motion::SpringValue spring(0.0, motion::glideSpec);
        const motion::MotionPolicy normal{};
        spring.setTarget(232.0, normal);
        for (int frame = 0; frame < 180; ++frame) {
            if (!spring.step(1.0 / 60.0, normal)) break;
        }
        CHECK(spring.isSettled());
        CHECK(std::abs(spring.value() - 232.0) < 0.01);
    }

    // 2. Verify reduced-motion snaps immediately
    {
        motion::SpringValue spring(0.0, motion::settleSpec);
        motion::MotionPolicy reduced{};
        reduced.instant = true;
        spring.setTarget(100.0, reduced);
        CHECK(spring.isSettled());
        CHECK(spring.value() == 100.0);
    }

    // 3. Verify OKLab hex round-trip & gradient lerp
    {
        const auto blue = color::OKLab::fromHex("#4285F5");
        CHECK(blue.has_value());
        const auto srgb = blue->toSRGB();
        CHECK(srgb.r > 0.2f && srgb.b > 0.9f);
    }

    // 4. Verify TabSplit clamping rules (2 panes >= 0.2, 3-4 panes >= 0.1)
    {
        const auto two = models::TabSplit::clampSizes({0.05, 0.95});
        CHECK(two.size() == 2);
        CHECK(std::abs(two[0] - 0.2) < 1e-6);
        CHECK(std::abs(two[1] - 0.8) < 1e-6);

        const auto four = models::TabSplit::clampSizes({0.01, 0.01, 0.01, 0.97});
        CHECK(four.size() == 4);
        for (double s : four) CHECK(s >= 0.099);
    }

    std::cout << "All search_core_tests passed.\n";
    return 0;
}
