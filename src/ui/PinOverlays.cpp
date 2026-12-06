#include "ui/PinOverlays.hpp"

#include "core/Address.hpp"
#include "core/TabChromeState.hpp"
#include "ui/TextFieldKit.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <wincodec.h>

namespace search::ui {

namespace {

const std::array<std::string_view, 9> kMailHosts{{
    "mail.google.com",
    "outlook.live.com",
    "outlook.office.com",
    "outlook.office365.com",
    "mail.yahoo.com",
    "mail.proton.me",
    "app.fastmail.com",
    "www.icloud.com",
    "mail.zoho.com",
}};

bool isMailHost(std::string_view hostLower) noexcept {
    for (std::string_view m : kMailHosts) {
        if (hostLower == m) {
            return true;
        }
    }
    return false;
}

std::optional<std::string> parseTrailingParensCount(std::string_view segment) {
    // Handles formatted unread strings such as "(3)" or "(1 204)" / "(1,204)"
    const size_t open = segment.rfind('(');
    const size_t close = segment.rfind(')');
    if (open == std::string_view::npos || close == std::string_view::npos || close <= open + 1) {
        return std::nullopt;
    }
    std::string digits;
    for (size_t i = open + 1; i < close; ++i) {
        const unsigned char ch = static_cast<unsigned char>(segment[i]);
        if (std::isdigit(ch)) {
            digits.push_back(static_cast<char>(ch));
        } else if (ch != ' ' && ch != ',' && ch != '\xC2' && ch != '\xA0') {
            return std::nullopt;
        }
    }
    if (digits.empty()) {
        return std::nullopt;
    }
    try {
        const long long val = std::stoll(digits);
        if (val <= 0) {
            return std::nullopt;
        }
        return (val > 99) ? std::string("99+") : std::to_string(val);
    } catch (...) {
        return std::nullopt;
    }
}

ChromeBox inflateBox(const ChromeBox& b, float dx, float dy) noexcept {
    return ChromeBox{b.left - dx, b.top - dy, b.right + dx, b.bottom + dy};
}

} // namespace

ID2D1Bitmap* KeptPictureBitmapCache::bitmapFor(ID2D1DeviceContext* ctx, const engine::KeptPicture* pic) {
    if (!ctx || !pic) {
        return nullptr;
    }
    if (ctx != cachedCtx_) {
        reset();
        cachedCtx_ = ctx;
    }
    if (pic == lastPic_ && bitmap_) {
        return bitmap_.Get();
    }
    const std::vector<uint8_t> jpeg = pic->bytes();
    if (jpeg.empty()) {
        return nullptr;
    }
    if (bitmap_ && jpeg == lastBytes_) {
        lastPic_ = pic;
        return bitmap_.Get();
    }

    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream))) {
        return nullptr;
    }
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(jpeg.data()), static_cast<DWORD>(jpeg.size())))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter))) {
        return nullptr;
    }
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0.0f, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
    if (FAILED(ctx->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bmp))) {
        return nullptr;
    }
    lastPic_ = pic;
    lastBytes_ = jpeg;
    bitmap_ = std::move(bmp);
    return bitmap_.Get();
}

void KeptPictureBitmapCache::reset() noexcept {
    cachedCtx_ = nullptr;
    lastPic_ = nullptr;
    lastBytes_.clear();
    bitmap_.Reset();
}

std::optional<std::string> PinPreviewOverlay::refusal(bool pinPreviewsPref,
                                                      bool isPin,
                                                      bool isActiveTab,
                                                      bool editingPin,
                                                      bool mouseButtonDown,
                                                      bool windowFocused,
                                                      bool hasSquareRect) {
    if (!isPin) return std::string("not a pin");
    if (!pinPreviewsPref) return std::string("off");
    if (isActiveTab) return std::string("the pin in front");
    if (editingPin) return std::string("being renamed");
    if (mouseButtonDown) return std::string("a button is down");
    if (!windowFocused) return std::string("window not in front");
    if (!hasSquareRect) return std::string("no square");
    return std::nullopt;
}

std::optional<std::string> PinPreviewOverlay::glanceUnread(std::string_view title,
                                                           std::string_view url,
                                                           bool asleep) {
    if (asleep || title.empty()) {
        return std::nullopt;
    }
    if (auto front = core::UnreadBadge::count(title)) {
        return front;
    }
    const auto parsed = core::Address::parseUrl(url);
    if (!parsed) {
        return std::nullopt;
    }
    std::string host = parsed->host;
    if (!isMailHost(host)) {
        return std::nullopt;
    }
    // Check first " - " or UTF-8 " – " (`\xE2\x80\x93`) segment
    size_t cut = title.find(" - ");
    const size_t enDash = title.find(" \xE2\x80\x93 ");
    if (cut == std::string_view::npos || (enDash != std::string_view::npos && enDash < cut)) {
        cut = enDash;
    }
    if (cut == std::string_view::npos) {
        return std::nullopt;
    }
    return parseTrailingParensCount(title.substr(0, cut));
}

ChromeBox PinPreviewOverlay::computeCardRect(const ChromeBox& squareAnchorScreenDip,
                                             bool rightSideSidebar,
                                             bool hasPicture,
                                             const PopoverSide::Rect& workAreaDip) noexcept {
    const float imgH = hasPicture ? (cardWidthDip * previewAspect) : 0.0f;
    const float textH = 56.0f;
    const float cardH = imgH + textH;
    float x = rightSideSidebar ? (squareAnchorScreenDip.left - sideOffsetDip - cardWidthDip)
                               : (squareAnchorScreenDip.right + sideOffsetDip);
    float y = squareAnchorScreenDip.top - 4.0f;

    const float minX = static_cast<float>(workAreaDip.minX()) + screenMarginDip;
    const float maxX = static_cast<float>(workAreaDip.maxX()) - screenMarginDip - cardWidthDip;
    const float minY = static_cast<float>(workAreaDip.minY()) + screenMarginDip;
    const float maxY = static_cast<float>(workAreaDip.maxY()) - screenMarginDip - cardH;
    x = std::clamp(x, minX, std::max(minX, maxX));
    y = std::clamp(y, minY, std::max(minY, maxY));
    return ChromeBox{x, y, x + cardWidthDip, y + cardH};
}

void PinPreviewOverlay::beginHover(const CardModel& model, const ChromeBox& anchorScreenDip, bool rightSideSidebar,
                                   const PopoverSide::Rect& workAreaDip) {
    const bool hasPic = (!model.isPrivate && model.picture != nullptr);
    const ChromeBox nextRect = computeCardRect(anchorScreenDip, rightSideSidebar, hasPic, workAreaDip);
    if (visible_ && !fadingOut_ && model_.tabId == model.tabId) {
        model_ = model;
        cardRect_ = nextRect;
        graceRemainingSec_ = 0.0;
        return;
    }
    const bool alreadyShown = visible_;
    model_ = model;
    cardRect_ = nextRect;
    fadingOut_ = false;
    graceRemainingSec_ = 0.0;
    pendingDelaySec_ = alreadyShown ? nextDelaySec : firstDelaySec;
}

void PinPreviewOverlay::updatePicture(uint64_t tabId,
                                      std::shared_ptr<engine::KeptPicture> pic,
                                      const ChromeBox& anchorScreenDip,
                                      bool rightSideSidebar,
                                      const PopoverSide::Rect& workAreaDip) {
    if (model_.tabId != tabId || !pic) {
        return;
    }
    model_.picture = std::move(pic);
    const bool hasPic = !model_.isPrivate && model_.picture != nullptr;
    cardRect_ = computeCardRect(anchorScreenDip, rightSideSidebar, hasPic, workAreaDip);
}

void PinPreviewOverlay::endHover() noexcept {
    pendingDelaySec_ = 0.0;
    if (visible_ && !fadingOut_) {
        graceRemainingSec_ = leaveGraceSec;
    }
}

void PinPreviewOverlay::dismiss() noexcept {
    visible_ = false;
    fadingOut_ = false;
    pendingDelaySec_ = 0.0;
    graceRemainingSec_ = 0.0;
    opacity_ = 0.0;
    model_ = CardModel{};
}

bool PinPreviewOverlay::tick(double dtSeconds, const motion::MotionPolicy& policy) noexcept {
    if (dtSeconds <= 0.0) {
        return false;
    }
    bool anim = false;
    if (pendingDelaySec_ > 0.0) {
        pendingDelaySec_ = std::max(0.0, pendingDelaySec_ - dtSeconds);
        anim = true;
        if (pendingDelaySec_ == 0.0) {
            visible_ = true;
            fadingOut_ = false;
            if (policy.reduced()) {
                opacity_ = 1.0;
            }
        }
    }
    if (graceRemainingSec_ > 0.0) {
        graceRemainingSec_ = std::max(0.0, graceRemainingSec_ - dtSeconds);
        anim = true;
        if (graceRemainingSec_ == 0.0) {
            fadingOut_ = true;
            if (policy.reduced()) {
                dismiss();
                return true;
            }
        }
    }
    if (visible_) {
        const double fadeStep = (fadeSec > 0.0 && !policy.reduced()) ? (dtSeconds / fadeSec) : 1.0;
        if (!fadingOut_ && opacity_ < 1.0) {
            opacity_ = std::min(1.0, opacity_ + fadeStep);
            anim = true;
        } else if (fadingOut_) {
            opacity_ = std::max(0.0, opacity_ - fadeStep);
            anim = true;
            if (opacity_ == 0.0) {
                dismiss();
            }
        }
    }
    return anim;
}

void PinPreviewOverlay::render(ID2D1DeviceContext* ctx,
                               IDWriteFactory* dwrite,
                               bool isDark,
                               const PopoverSide::Rect* clipBounds) {
    (void)clipBounds;
    if (!ctx || !dwrite || !isVisible() || cardRect_.empty()) {
        return;
    }
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(ctx->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &brush))) {
        return;
    }
    const float a = opacity();
    brush->SetColor(TabChromeDraw::toColor(design::Palette::ground.resolve(isDark), a));
    ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(cardRect_), cardRadiusDip, cardRadiusDip),
                              brush.Get());
    brush->SetColor(TabChromeDraw::toColor(design::Palette::hairline.resolve(isDark), a));
    ctx->DrawRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(cardRect_), cardRadiusDip, cardRadiusDip),
                              brush.Get(), 1.0f);

    float textTop = cardRect_.top + 9.0f;
    if (!model_.isPrivate && model_.picture) {
        if (ID2D1Bitmap* bmp = picCache_.bitmapFor(ctx, model_.picture.get())) {
            const ChromeBox imgRect{cardRect_.left + 1.0f, cardRect_.top + 1.0f, cardRect_.right - 1.0f,
                                    cardRect_.top + cardWidthDip * previewAspect};
            ctx->PushAxisAlignedClip(TabChromeDraw::toD2D(imgRect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            const D2D1_SIZE_F bmpSz = bmp->GetSize();
            const float scale = std::max(imgRect.width() / std::max(1.0f, bmpSz.width),
                                         imgRect.height() / std::max(1.0f, bmpSz.height));
            const float drawW = bmpSz.width * scale;
            const float drawH = bmpSz.height * scale;
            const D2D1_RECT_F dest = D2D1::RectF(imgRect.left, imgRect.top, imgRect.left + drawW, imgRect.top + drawH);
            ctx->DrawBitmap(bmp, dest, a, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            ctx->PopAxisAlignedClip();
            textTop = imgRect.bottom + 8.0f;
        }
    }

    const ChromeBox titleRect{cardRect_.left + 11.0f, textTop, cardRect_.right - 11.0f, textTop + 28.0f};
    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(model_.title), titleRect, 12.0f,
                                      true, DWRITE_TEXT_ALIGNMENT_LEADING,
                                      TabChromeDraw::toColor(design::Palette::ink.resolve(isDark), a));

    std::string meta = core::Address::withoutWWW(core::Address::editable(model_.url));
    if (model_.unreadGlance.has_value()) {
        meta += " · " + *model_.unreadGlance + " unread";
    } else if (model_.asleep) {
        meta += " · Asleep";
    }
    const ChromeBox metaRect{cardRect_.left + 11.0f, titleRect.bottom + 2.0f, cardRect_.right - 11.0f,
                             titleRect.bottom + 18.0f};
    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(meta), metaRect, 11.0f, false,
                                      DWRITE_TEXT_ALIGNMENT_LEADING,
                                      TabChromeDraw::toColor(design::Palette::muted.resolve(isDark), a));
}

std::optional<std::string> FolderPeekOverlay::refusal(bool folderPeekPref,
                                                      bool isFoldedNonLiveFolder,
                                                      bool editingFolder,
                                                      size_t pageCount,
                                                      bool columnAway,
                                                      bool openingButtonDown,
                                                      bool windowFocused) {
    if (!folderPeekPref) return std::string("off");
    if (!isFoldedNonLiveFolder) return std::string("not a folded folder");
    if (editingFolder) return std::string("being renamed");
    if (pageCount == 0) return std::string("no pages");
    if (columnAway) return std::string("column away");
    if (openingButtonDown) return std::string("a button is down");
    if (!windowFocused) return std::string("window not in front");
    return std::nullopt;
}

ChromeBox FolderPeekOverlay::computePanelRect(const ChromeBox& headingAnchorScreenDip,
                                              bool rightSideSidebar,
                                              size_t rowCount,
                                              const PopoverSide::Rect& workAreaDip) noexcept {
    const size_t shown = std::min(rowCount, maxVisibleRows);
    const float headerH = 22.0f;
    const float panelH = panelPaddingDip * 2.0f + headerH + static_cast<float>(shown) * rowHeightDip;
    float x = rightSideSidebar ? (headingAnchorScreenDip.left - 6.0f - panelWidthDip)
                               : (headingAnchorScreenDip.right + 6.0f);
    float y = headingAnchorScreenDip.top - 6.0f;

    const float minX = static_cast<float>(workAreaDip.minX()) + 4.0f;
    const float maxX = static_cast<float>(workAreaDip.maxX()) - 4.0f - panelWidthDip;
    const float minY = static_cast<float>(workAreaDip.minY()) + 4.0f;
    const float maxY = static_cast<float>(workAreaDip.maxY()) - 4.0f - panelH;
    x = std::clamp(x, minX, std::max(minX, maxX));
    y = std::clamp(y, minY, std::max(minY, maxY));
    return ChromeBox{x, y, x + panelWidthDip, y + panelH};
}

void FolderPeekOverlay::beginHover(PanelModel model, const ChromeBox& headingAnchorScreenDip, bool rightSideSidebar,
                                   const PopoverSide::Rect& workAreaDip) {
    const ChromeBox nextRect = computePanelRect(headingAnchorScreenDip, rightSideSidebar, model.rows.size(), workAreaDip);
    const bool same = (model_.folderId == model.folderId);
    model_ = std::move(model);
    panelRect_ = nextRect;
    scrollY_ = 0.0f;
    hoveredRowIndex_ = -1;
    pointerInside_ = true;
    graceRemainingSec_ = 0.0;
    if (!same || !visible_) {
        delayRemainingSec_ = openDelaySec;
    }
}

void FolderPeekOverlay::watchPointer(float xDip, float yDip, const ChromeBox& headingRectDip,
                                     bool leftButtonDown) noexcept {
    (void)leftButtonDown;
    const bool inHeading = inflateBox(headingRectDip, 4.0f, 2.0f).contains(xDip, yDip);
    const bool inPanel = visible_ && inflateBox(panelRect_, 4.0f, 4.0f).contains(xDip, yDip);
    pointerInside_ = inHeading || inPanel;
    if (pointerInside_) {
        graceRemainingSec_ = 0.0;
    } else if (visible_ && graceRemainingSec_ <= 0.0) {
        graceRemainingSec_ = graceSec;
    } else if (!visible_) {
        delayRemainingSec_ = 0.0;
    }
}

bool FolderPeekOverlay::tick(double dtSeconds) noexcept {
    if (dtSeconds <= 0.0) {
        return false;
    }
    bool anim = false;
    if (delayRemainingSec_ > 0.0 && pointerInside_) {
        delayRemainingSec_ = std::max(0.0, delayRemainingSec_ - dtSeconds);
        anim = true;
        if (delayRemainingSec_ == 0.0) {
            visible_ = true;
        }
    }
    if (visible_ && !pointerInside_ && graceRemainingSec_ > 0.0) {
        graceRemainingSec_ = std::max(0.0, graceRemainingSec_ - dtSeconds);
        anim = true;
        if (graceRemainingSec_ == 0.0) {
            dismiss();
        }
    }
    return anim;
}

void FolderPeekOverlay::dismiss() noexcept {
    visible_ = false;
    delayRemainingSec_ = 0.0;
    graceRemainingSec_ = 0.0;
    pointerInside_ = false;
    hoveredRowIndex_ = -1;
    scrollY_ = 0.0f;
    model_ = PanelModel{};
}

bool FolderPeekOverlay::onMouseMove(float xDip, float yDip) noexcept {
    if (!visible_) {
        return false;
    }
    const float listTop = panelRect_.top + panelPaddingDip + 22.0f;
    const float listBottom = panelRect_.bottom - panelPaddingDip;
    int next = -1;
    if (xDip >= panelRect_.left + panelPaddingDip && xDip <= panelRect_.right - panelPaddingDip &&
        yDip >= listTop && yDip <= listBottom) {
        const int idx = static_cast<int>(std::floor((yDip - listTop + scrollY_) / rowHeightDip));
        if (idx >= 0 && idx < static_cast<int>(model_.rows.size())) {
            next = idx;
        }
    }
    if (next != hoveredRowIndex_) {
        hoveredRowIndex_ = next;
        return true;
    }
    return false;
}

std::optional<uint64_t> FolderPeekOverlay::onLeftClick(float xDip, float yDip) {
    if (!visible_) {
        return std::nullopt;
    }
    onMouseMove(xDip, yDip);
    if (hoveredRowIndex_ >= 0 && hoveredRowIndex_ < static_cast<int>(model_.rows.size())) {
        const uint64_t picked = model_.rows[static_cast<size_t>(hoveredRowIndex_)].tabId;
        dismiss();
        return picked;
    }
    dismiss();
    return std::nullopt;
}

bool FolderPeekOverlay::onMouseWheel(float xDip, float yDip, int wheelDelta) noexcept {
    if (!visible_ || !panelRect_.contains(xDip, yDip)) {
        return false;
    }
    const float listH = static_cast<float>(std::min(model_.rows.size(), maxVisibleRows)) * rowHeightDip;
    const float totalH = static_cast<float>(model_.rows.size()) * rowHeightDip;
    const float maxScroll = std::max(0.0f, totalH - listH);
    const float step = (static_cast<float>(wheelDelta) / 120.0f) * rowHeightDip;
    scrollY_ = std::clamp(scrollY_ - step, 0.0f, maxScroll);
    return true;
}

bool FolderPeekOverlay::wantsHandCursor(float xDip, float yDip) const noexcept {
    return visible_ && panelRect_.contains(xDip, yDip) && hoveredRowIndex_ >= 0;
}

void FolderPeekOverlay::render(ID2D1DeviceContext* ctx,
                               IDWriteFactory* dwrite,
                               const engine::FaviconStore* favicons,
                               bool isDark) {
    if (!ctx || !dwrite || !visible_ || panelRect_.empty()) {
        return;
    }
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(ctx->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &brush))) {
        return;
    }

    brush->SetColor(TabChromeDraw::toColor(design::Palette::ground.resolve(isDark)));
    ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(panelRect_), panelRadiusDip, panelRadiusDip),
                              brush.Get());
    brush->SetColor(TabChromeDraw::toColor(design::Palette::hairline.resolve(isDark)));
    ctx->DrawRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(panelRect_), panelRadiusDip, panelRadiusDip),
                              brush.Get(), 1.0f);

    const ChromeBox headerRect{panelRect_.left + panelPaddingDip + 8.0f, panelRect_.top + panelPaddingDip,
                               panelRect_.right - panelPaddingDip - 8.0f, panelRect_.top + panelPaddingDip + 20.0f};
    TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(model_.folderName), headerRect,
                                      11.0f, true, DWRITE_TEXT_ALIGNMENT_LEADING,
                                      TabChromeDraw::toColor(design::Palette::muted.resolve(isDark)));

    const ChromeBox listRect{panelRect_.left + panelPaddingDip, panelRect_.top + panelPaddingDip + 22.0f,
                             panelRect_.right - panelPaddingDip, panelRect_.bottom - panelPaddingDip};
    ctx->PushAxisAlignedClip(TabChromeDraw::toD2D(listRect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (size_t i = 0; i < model_.rows.size(); ++i) {
        const float topY = listRect.top + static_cast<float>(i) * rowHeightDip - scrollY_;
        if (topY + rowHeightDip < listRect.top || topY > listRect.bottom) {
            continue;
        }
        const ChromeBox rowRect{listRect.left, topY, listRect.right, topY + rowHeightDip};
        if (static_cast<int>(i) == hoveredRowIndex_) {
            brush->SetColor(TabChromeDraw::toColor(design::Palette::hover.resolve(isDark)));
            ctx->FillRoundedRectangle(D2D1::RoundedRect(TabChromeDraw::toD2D(rowRect), 6.0f, 6.0f), brush.Get());
        }
        const ChromeBox icBox{rowRect.left + 8.0f, rowRect.midY() - 7.5f, rowRect.left + 23.0f,
                              rowRect.midY() + 7.5f};
        TabChromeDraw::drawFaviconOrMonogram(ctx, dwrite, brush.Get(), iconCache_, favicons, icBox, model_.rows[i].url,
                                             model_.rows[i].monogram, 1.0f, isDark, model_.rows[i].isPrivate,
                                             model_.rows[i].asleep);
        const ChromeBox lblBox{icBox.right + 8.0f, rowRect.top, rowRect.right - 8.0f, rowRect.bottom};
        TabChromeDraw::drawSingleLineText(ctx, dwrite, brush.Get(), textkit::utf8ToWide(model_.rows[i].label), lblBox,
                                          12.0f, false, DWRITE_TEXT_ALIGNMENT_LEADING,
                                          TabChromeDraw::toColor(design::Palette::ink.resolve(isDark)));
    }
    ctx->PopAxisAlignedClip();
}

} // namespace search::ui
