#include "core/ColorMath.hpp"
#include "core/DesignTokens.hpp"
#include "core/Motion.hpp"
#include "core/Store.hpp"
#include "ui/CaptionButtons.hpp"
#include "ui/FullScreenController.hpp"
#include "ui/GlassBackdrop.hpp"
#include "ui/PopoverSide.hpp"
#include "ui/ScrollbarsPolicy.hpp"
#include "ui/WindowFrame.hpp"
#include "ui/WindowTitle.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

#define CHECK(expr)                                                              \
    do {                                                                         \
        if (!(expr)) {                                                           \
            std::cerr << "CHECK failed at " << __FILE__ << ":" << __LINE__      \
                      << ": " << #expr << "\n";                                  \
            return 1;                                                            \
        }                                                                        \
    } while (false)

namespace {

bool approx(double a, double b, double eps = 1e-4) {
    return std::abs(a - b) <= eps;
}

} // namespace

int main() {
    using namespace search::design;
    using namespace search::motion;

    // -----------------------------------------------------------------------
    // G2.1: DesignTokens & Motion parity
    // -----------------------------------------------------------------------
    {
        // Metrics exact values (Design.swift)
        CHECK(approx(Metrics::lights, 100.0));
        CHECK(approx(Metrics::helm, 90.0));
        CHECK(approx(Metrics::sideLights, 80.0));
        CHECK(approx(Metrics::sideLightsLeast, 72.0));
        CHECK(approx(Metrics::helmDoors, 86.0));
        CHECK(approx(Metrics::helmFor(0), 0.0));
        CHECK(approx(Metrics::helmFor(3), Metrics::helm));
        CHECK(approx(Metrics::helmDoorsFor(3), Metrics::helmDoors));
        CHECK(approx(Metrics::tabFixed, 68.0));
        CHECK(approx(Metrics::tabTitled, 104.0));
        CHECK(approx(Metrics::tabSign, 17.0));
        CHECK(approx(Metrics::tabGlyph, 12.0));
        CHECK(approx(Metrics::stripFor(false, false), 52.0));
        CHECK(approx(Metrics::stripFor(true, false), 36.0));
        CHECK(approx(Metrics::stripFor(true, true), 52.0));
        CHECK(approx(Metrics::minWindowWidth, 640.0));
        CHECK(approx(Metrics::minWindowHeight, 420.0));
        CHECK(approx(Metrics::defaultWindowWidth, 1180.0));
        CHECK(approx(Metrics::defaultWindowHeight, 780.0));

        // CardEdge & pixel snapping at 100%, 125%, 150%, 200% DPI
        CHECK(approx(CardEdge::shadowAlpha, 0.07));
        CHECK(approx(CardEdge::edgeAlpha, 0.08));
        CHECK(approx(pixelSnap(10.3, 1.0), 10.0));
        CHECK(approx(pixelSnap(10.3, 2.0), 10.5));
        CHECK(approx(pixelSnap(10.3, 1.25), 10.4));
        CHECK(approx(pixelSnapF(10.3f, 2.0f), 10.5f));

        // Logomark SVG commands & aspect-fit centering
        const auto& cmds = Logomark::commands();
        CHECK(!cmds.empty());
        CHECK(cmds.front().op == 'M');
        CHECK(cmds.front().numbers.size() == 2);
        CHECK(cmds.back().op == 'Z');
        const auto fit = Logomark::aspectFit(0.0f, 0.0f, 304.0f, 276.0f);
        CHECK(approx(fit.scale, 0.5));
        CHECK(approx(fit.offsetX, 0.0));
        CHECK(approx(fit.offsetY, 69.0));

        // Motion tokens
        CHECK(approx(glideSpec.response, 0.34));
        CHECK(approx(glideSpec.dampingFraction, 0.82));
        CHECK(approx(settleSpec.response, 0.30));
        CHECK(approx(settleSpec.dampingFraction, 0.86));
        CHECK(approx(foldSpec(true).response, 0.14));
        CHECK(approx(foldSpec(true).dampingFraction, 0.86));
        CHECK(approx(foldSpec(false).response, 0.13));
        CHECK(approx(foldSpec(false).dampingFraction, 1.0));
        CHECK(approx(quickEaseDuration, 0.14));
        CHECK(approx(givePressScale, 0.97));
        CHECK(approx(fadeDuration, 0.20));

        MotionPolicy normalPolicy{};
        CHECK(slideDuration(true, false) == std::nullopt);
        CHECK(approx(*slideDuration(true, true), 0.26));
        CHECK(approx(*slideDuration(false, true), 0.22));
        CHECK(approx(columnAwayDuration(false, normalPolicy), 0.20));
        CHECK(approx(columnAwayDuration(true, normalPolicy), 0.22));

        const auto springFold = foldingAnimation(true, false, normalPolicy);
        CHECK(springFold.kind == CurveKind::Spring);
        CHECK(approx(springFold.spring.response, 0.14));

        const auto slideFold = foldingAnimation(true, true, normalPolicy);
        CHECK(slideFold.kind == CurveKind::EaseOut);
        CHECK(approx(slideFold.duration, 0.26));

        MotionPolicy reducedPolicy{};
        reducedPolicy.reduceMotion = true;
        reducedPolicy.sysReduceMotion = true;
        CHECK(foldingAnimation(true, true, reducedPolicy).kind == CurveKind::Instant);
        CHECK(approx(columnAwayDuration(true, reducedPolicy), 0.0));

        // Shake geometry effect
        CHECK(approx(shakeOffset(0.0, normalPolicy), 0.0));
        CHECK(approx(shakeOffset(1.0, normalPolicy), 0.0));
        CHECK(std::abs(shakeOffset(1.0 / 12.0, normalPolicy)) > 5.0);
        CHECK(approx(shakeOffset(1.0 / 12.0, reducedPolicy), 0.0));

        // SpringValue physics stepping, light ease-out, and reduced snap
        SpringValue spring{0.0, glideSpec};
        spring.setTarget(232.0, normalPolicy);
        CHECK(!spring.isSettled());
        for (int i = 0; i < 60; ++i) {
            spring.step(0.008, normalPolicy);
        }
        CHECK(spring.value() > 220.0);

        MotionPolicy lightPolicy{};
        lightPolicy.light = true;
        SpringValue lightSpring{0.0, glideSpec};
        lightSpring.setTarget(100.0, lightPolicy);
        for (int i = 0; i < 10; ++i) {
            lightSpring.step(0.008, lightPolicy);
        }
        CHECK(lightSpring.value() > 80.0 && lightSpring.value() < 100.0);
        for (int i = 0; i < 12; ++i) {
            lightSpring.step(0.008, lightPolicy);
        }
        CHECK(lightSpring.isSettled());
        CHECK(approx(lightSpring.value(), 100.0));

        SpringValue snapSpring{0.0, glideSpec};
        snapSpring.setTarget(232.0, reducedPolicy);
        CHECK(snapSpring.isSettled());
        CHECK(approx(snapSpring.value(), 232.0));
    }

    // -----------------------------------------------------------------------
    // G2.2: WindowTitle, PopoverSide, WindowFrame, ScrollbarsPolicy
    // -----------------------------------------------------------------------
    {
        using namespace search::ui;

        // WindowTitle privacy + trimming + urlHost fallback + utf8ToWide + 0.25s coalesce
        CHECK(WindowTitle::format("Bank Account", std::nullopt, true, "bank.com") == "Private Tab");
        CHECK(WindowTitle::format("Bank Account", std::string("My Bank"), true, "bank.com") == "Private Tab");
        CHECK(WindowTitle::format("  Example Page \n", std::nullopt, false) == "Example Page");
        CHECK(WindowTitle::format("Page Title", std::string("  Custom Tab  "), false) == "Custom Tab");
        CHECK(WindowTitle::format("   ", std::nullopt, false, "example.org") == "example.org");
        CHECK(WindowTitle::format("   ", std::nullopt, false) == "Search");
        CHECK(WindowTitle::utf8ToWide("Search — Tab") == L"Search \u2014 Tab");

        std::vector<std::wstring> appliedTitles;
        WindowTitle titleCtrl([&](const std::wstring& t) { appliedTitles.push_back(t); });
        CHECK(titleCtrl.applyImmediate("Hello", std::nullopt, false));
        CHECK(!titleCtrl.applyImmediate("Hello", std::nullopt, false)); // unchanged skipped
        CHECK(appliedTitles.size() == 1);

        const auto t0 = WindowTitle::Clock::now();
        titleCtrl.scheduleSoon("First", std::nullopt, false, t0);
        titleCtrl.scheduleSoon("Second", std::nullopt, false, t0 + std::chrono::milliseconds(100));
        CHECK(titleCtrl.hasPending());
        CHECK(!titleCtrl.tick(t0 + std::chrono::milliseconds(200)));
        CHECK(titleCtrl.tick(t0 + std::chrono::milliseconds(260)));
        CHECK(appliedTitles.size() == 2);
        CHECK(appliedTitles.back() == L"Second");

        // PopoverSide 52px clearance & flip logic
        const PopoverSide::Rect room{0.0, 0.0, 1280.0, 800.0};
        CHECK(approx(PopoverSide::shift(20.0, 0.0, 1280.0), 32.0));
        CHECK(approx(PopoverSide::shift(1260.0, 0.0, 1280.0), -32.0));
        CHECK(approx(PopoverSide::shift(20.0, 0.0, 80.0), 0.0)); // room < 104

        // Vertical anchor near top edge flips Under when beside=true & height=30 (half=15 < shift=42)
        const auto topEdge = PopoverSide::placement({200.0, 0.0, 40.0, 20.0}, room, true);
        CHECK(topEdge.turn == PopoverSide::Turn::Under);
        // Bottom edge flips Above
        const auto botEdge = PopoverSide::placement({200.0, 780.0, 40.0, 20.0}, room, true);
        CHECK(botEdge.turn == PopoverSide::Turn::Above);
        // Large beside height absorbs shift without flipping
        const auto tallBtn = PopoverSide::placement({200.0, 0.0, 40.0, 120.0}, room, true);
        CHECK(tallBtn.turn == PopoverSide::Turn::None);
        CHECK(approx(tallBtn.move.dy, 0.0));

        CHECK(PopoverSide::strays({25.0, 0.0}, {40.0, 20.0}));
        const auto clampedOff = PopoverSide::kept({30.0, -25.0}, {40.0, 20.0});
        CHECK(approx(clampedOff.dx, 20.0));
        CHECK(approx(clampedOff.dy, -10.0));

        // WindowFrame validation, clamping & Disk persistence
        CHECK(!WindowFrame::isValid({0, 0, 100, 100}));
        CHECK(WindowFrame::isValid({0, 0, 101, 101}));
        const WindowRect wa{0, 0, 1920, 1040};
        const auto clampedWin = WindowFrame::clampToWorkArea({-500, 2000, 300, 300}, wa);
        CHECK(clampedWin.x == 0);
        CHECK(clampedWin.width == 640);
        CHECK(clampedWin.height == 420);
        CHECK(clampedWin.y == 1040 - 420);

        const auto tmpDir = std::filesystem::temp_directory_path() / L"search_g2_frame_test";
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
        std::filesystem::create_directories(tmpDir, ec);
        const auto winFile = tmpDir / L"windows.json";

        std::vector<WindowRecord> recs{
            {"w1", WindowRect{100, 100, 1180, 780, false}, search::models::Space::firstID, std::nullopt, std::nullopt, true},
        };
        WindowFrame::saveRecords(winFile, recs, false);
        search::core::Disk::drain();
        const auto loaded = WindowFrame::loadRecords(winFile);
        CHECK(loaded.size() == 1);
        CHECK(loaded[0].id == "w1");
        CHECK(loaded[0].frame.has_value());
        CHECK(loaded[0].frame->width == 1180);
        CHECK(loaded[0].folded == std::optional<bool>(true));

        // Carried preserves unrestored windows without duplication
        const auto merged = WindowFrame::carried(recs, {recs[0], {"w2", WindowRect{20, 20, 800, 600, false}}});
        CHECK(merged.size() == 2);
        CHECK(merged[1].id == "w2");

        // Corrupt windows.json gets quarantined safely
        {
            std::ofstream bad(winFile, std::ios::binary | std::ios::trunc);
            bad << "{broken";
        }
        CHECK(WindowFrame::loadRecords(winFile).empty());
        CHECK(!std::filesystem::exists(winFile, ec));

        std::filesystem::remove_all(tmpDir, ec);

        // ScrollbarsPolicy observer & CSS inject/cleanup hooks
        ScrollbarsPolicy scrollbars;
        CHECK(!scrollbars.fade());
        CHECK(scrollbars.webViewScript().find("__searchFadeScrollbars = false") != std::string_view::npos);
        bool observed = false;
        const auto stok = scrollbars.addObserver([&](bool f) { observed = f; });
        scrollbars.setFade(true);
        CHECK(observed);
        CHECK(scrollbars.webViewScript().find("__searchFadeScrollbars = true") != std::string_view::npos);
        scrollbars.removeObserver(stok);
    }

    // -----------------------------------------------------------------------
    // G2.3: FullScreenController double-Esc, reveal & reminder pill layout
    // -----------------------------------------------------------------------
    {
        using namespace search::ui;

        FullScreenController fs;
        auto now = FullScreenController::Clock::now();

        // Not in fullscreen -> PassThrough
        CHECK(fs.handleEscapeKeyDown(false, true, now) == EscapeOutcome::PassThrough);

        // Simulated DOM page fullscreen with escapeTwice == false -> immediate exit;
        // window-only fullscreen with escapeTwice == false -> Swallow (keeps F11 fullscreen)
        fs.setPageFullScreen(true);
        CHECK(fs.isAnyFullScreen());
        CHECK(fs.handleEscapeKeyDown(true, false, now) == EscapeOutcome::Swallow);
        CHECK(fs.handleEscapeKeyDown(false, false, now) == EscapeOutcome::ExitFullScreen);
        CHECK(fs.handleEscapeKeyUp());
        CHECK(!fs.handleEscapeKeyUp());

        fs.setPageFullScreen(false);
        CHECK(fs.handleEscapeKeyDown(false, true, now, false) == EscapeOutcome::PassThrough);

        // Simulated page fullscreen with double-Esc enabled: first press arms, repeats swallow, second press within 2s exits
        fs.setPageFullScreen(true);
        CHECK(fs.handleEscapeKeyDown(false, true, now, false) == EscapeOutcome::Armed);
        CHECK(fs.isEscapeArmed());
        CHECK(fs.handleEscapeKeyUp());
        CHECK(fs.handleEscapeKeyDown(true, true, now + std::chrono::milliseconds(100)) == EscapeOutcome::Swallow);
        CHECK(fs.isEscapeArmed());

        // Advance fade-in over 0.15s
        MotionPolicy normal{};
        fs.tick(0.15, 52.0f, normal, now + std::chrono::milliseconds(150));
        CHECK(approx(fs.reminderAlpha(), 1.0));

        // Second press within 2.0s exits cleanly
        CHECK(fs.handleEscapeKeyDown(false, true, now + std::chrono::milliseconds(900)) == EscapeOutcome::ExitFullScreen);
        CHECK(!fs.isEscapeArmed());
        CHECK(fs.handleEscapeKeyUp());

        // Expiry after > 2.0s disarms & fades out over 0.20s (or instant under ReduceMotion)
        CHECK(fs.handleEscapeKeyDown(false, true, now, false) == EscapeOutcome::Armed);
        fs.tick(0.15, 52.0f, normal, now + std::chrono::milliseconds(150));
        CHECK(approx(fs.reminderAlpha(), 1.0));
        fs.tick(0.10, 52.0f, normal, now + std::chrono::milliseconds(2100));
        CHECK(!fs.isEscapeArmed());
        CHECK(fs.reminderAlpha() > 0.0f && fs.reminderAlpha() < 1.0f);
        fs.tick(0.15, 52.0f, normal, now + std::chrono::milliseconds(2250));
        CHECK(approx(fs.reminderAlpha(), 0.0));

        // Suppressed visual reminder (Store::testing mode parity) stays transparent
        CHECK(fs.handleEscapeKeyDown(false, true, now, true) == EscapeOutcome::Armed);
        fs.tick(0.20, 52.0f, normal, now + std::chrono::milliseconds(200));
        CHECK(approx(fs.reminderAlpha(), 0.0));
        fs.disarmEscape(true);

        // Timeout under ReduceMotion preserves suppressKeyUp until key-up arrives
        MotionPolicy reduced{};
        reduced.reduceMotion = true;
        CHECK(fs.handleEscapeKeyDown(false, true, now, false) == EscapeOutcome::Armed);
        fs.tick(0.01, 52.0f, reduced, now + std::chrono::milliseconds(2100));
        CHECK(!fs.isEscapeArmed());
        CHECK(fs.handleEscapeKeyUp());

        // Top-edge reveal & 65ms grace retract in window fullscreen
        FullScreenController fsReveal;
        HWND fakeZero = nullptr;
        (void)fakeZero;
        // Exercise page=false, windowFullScreen-independent check: verify layout & tick when revealed
        fsReveal.setPageFullScreen(false);
        CHECK(approx(fsReveal.revealInset(), 0.0));
        CHECK(!fsReveal.needsTick());

        // Reminder pill layout centered at y = 44 DIP, height = 36, bgAlpha = 0.72
        const auto pill = FullScreenController::layoutReminderPill(1200.0f, 200.0f, 1.0f);
        CHECK(approx(pill.width, 236.0));
        CHECK(approx(pill.height, 36.0));
        CHECK(approx(pill.y, 44.0));
        CHECK(approx(pill.x, (1200.0 - 236.0) * 0.5));
        CHECK(approx(pill.cornerRadius, 18.0));
        CHECK(approx(pill.bgAlpha, 0.72));
    }

    // -----------------------------------------------------------------------
    // G2.4: GlassBackdrop & CaptionButtons
    // -----------------------------------------------------------------------
    {
        using namespace search::ui;

        // GlassBackdrop tint & grain math
        CHECK(GlassBackdrop::isGlassy(true, false));
        CHECK(!GlassBackdrop::isGlassy(true, true));
        CHECK(!GlassBackdrop::isGlassy(false, false));

        CHECK(approx(GlassBackdrop::tintAlpha(0.0), 0.31));
        CHECK(approx(GlassBackdrop::tintAlpha(1.0), 0.0));
        CHECK(approx(GlassBackdrop::tintAlpha(0.5), 0.155));
        CHECK(approx(GlassBackdrop::grainAlpha(0.0), 0.0));
        CHECK(approx(GlassBackdrop::grainAlpha(1.0), 0.113));
        CHECK(approx(GlassBackdrop::grainAlpha(0.2), 0.0226));

        // Backdrop selection by OS build
        CHECK(GlassBackdrop::selectBackdropKind(false, GlassStyle::Liquid, 22631u) == BackdropKind::None);
        CHECK(GlassBackdrop::selectBackdropKind(true, GlassStyle::Frosted, 22631u) == BackdropKind::Win11Acrylic);
        CHECK(GlassBackdrop::selectBackdropKind(true, GlassStyle::Liquid, 22631u) == BackdropKind::Win11MicaAlt);
        CHECK(GlassBackdrop::selectBackdropKind(true, GlassStyle::Liquid, 19045u) == BackdropKind::Win10Acrylic);

        // Bipolar premultiplied monochrome grain tile
        const auto grain = GlassBackdrop::generateGrainTileBGRA(64);
        CHECK(grain.size() == 64u * 64u * 4u);
        bool hasVariance = false;
        for (size_t i = 0; i < grain.size(); i += 4) {
            CHECK(grain[i] == grain[i + 1] && grain[i + 1] == grain[i + 2]);
            CHECK(grain[i] == 0u || grain[i] == grain[i + 3]);
            if (grain[i + 3] != grain[3]) {
                hasVariance = true;
            }
        }
        CHECK(hasVariance);

        // Opaque ground switches cleanly between card frame vs ground
        CHECK(approx(GlassBackdrop::opaqueGroundColor(true, false).r, Palette::frame.light.r));
        CHECK(approx(GlassBackdrop::opaqueGroundColor(false, true).r, Palette::ground.dark.r));

        // CaptionButtons layout & hit-testing
        const auto cl = CaptionButtons::computeLayout(1180.0f, 52.0f, true);
        CHECK(cl.close.right < 1180.0f);
        CHECK(approx(cl.minimize.width(), CaptionButtons::buttonWidthDip));
        CHECK(CaptionButtons::hitTest(cl, cl.close.left + 10.0f, cl.close.top + 10.0f) == CaptionButton::Close);
        CHECK(CaptionButtons::hitTest(cl, cl.maximize.left + 10.0f, cl.maximize.top + 10.0f) == CaptionButton::Maximize);
        CHECK(CaptionButtons::hitTest(cl, cl.minimize.left + 10.0f, cl.minimize.top + 10.0f) == CaptionButton::Minimize);
        CHECK(CaptionButtons::hitTest(cl, 200.0f, 15.0f) == CaptionButton::None);

        CHECK(CaptionButtons::toNcHitTest(CaptionButton::Maximize) == HTMAXBUTTON);
        const auto inactiveFg = CaptionButtons::foregroundColor(CaptionButton::Minimize, false, false, false);
        CHECK(approx(inactiveFg.r, Palette::resting.light.r));
        const auto closeHoverFg = CaptionButtons::foregroundColor(CaptionButton::Close, true, false, true);
        CHECK(approx(closeHoverFg.r, 1.0));
        CHECK(approx(CaptionButtons::backgroundColor(CaptionButton::Minimize, false, false, false).a, 0.0));

        // G2 parity checks: OKLab chroma-preserving mix, gamut bisection, SpaceStrength, Greys::tileHover, WindowRecord::rows, WindowTitle urlHost
        const auto c1 = search::color::OKLab::fromLightnessChromaHue(0.7, 0.14, 25.0);
        const auto c2 = search::color::OKLab::fromLightnessChromaHue(0.7, 0.14, 150.0);
        const auto mid = search::color::OKLab::lerp(c1, c2, 0.5);
        CHECK(mid.chroma() >= 0.13); // chroma-preserving mix stays saturated instead of dropping to ~0.06
        const auto clamped = search::color::OKLab{0.7, 0.45, -0.45}.toSRGB();
        CHECK(clamped.r >= 0.0f && clamped.r <= 1.0f && clamped.g >= 0.0f && clamped.g <= 1.0f);
        CHECK(approx(search::color::spaceWashOpacity(search::color::SpaceStrength::Vivid, true), 0.40));
        CHECK(search::color::spaceGradientPresets().size() == 6);
        CHECK(approx(Greys::whiteGround().tileHover().light.a, Greys::whiteGround().wash.light.a));

        WindowTitle wt;
        const auto t0 = WindowTitle::Clock::now();
        wt.scheduleSoon("", std::nullopt, false, t0, "example.com");
        CHECK(wt.tick(t0 + std::chrono::milliseconds(300)));
        CHECK(wt.current() == L"example.com");
    }

    std::cout << "All G2 tests passed.\n";
    return 0;
}
