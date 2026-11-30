#include "engine/FaviconStore.hpp"
#include "core/Address.hpp"
#include "core/Fuzzy.hpp"
#include "core/Store.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <d2d1_3.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <winhttp.h>
#include <wrl/client.h>
#if defined(SEARCH_HAS_NLOHMANN_JSON)
#include <nlohmann/json.hpp>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>
#include <unordered_set>

namespace search::engine {

namespace {

using Microsoft::WRL::ComPtr;

double nowUnixSeconds() noexcept {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string resolveRelativeUrl(const core::UrlParts& base, std::string_view href) {
    const std::string trimmed = core::Fuzzy::trimWhitespace(href);
    if (trimmed.empty()) return {};
    const std::string lowPrefix = core::Fuzzy::toLowerAscii(trimmed.substr(0, std::min<size_t>(5, trimmed.size())));
    if (lowPrefix == "data:" || trimmed.find("://") != std::string::npos) return trimmed;
    core::UrlParts out = base;
    out.userinfo.clear();
    out.query.reset();
    out.fragment.reset();
    if (trimmed.starts_with("//")) {
        return out.scheme + ":" + trimmed;
    }
    if (trimmed.starts_with('/')) {
        out.path = trimmed;
        return core::Address::buildUrl(out);
    }
    std::string dir = base.path;
    const size_t slash = dir.rfind('/');
    if (slash != std::string::npos) dir.resize(slash + 1);
    else dir = "/";
    out.path = dir + trimmed;
    return core::Address::buildUrl(out);
}

std::string defaultPortStr(std::string_view scheme) noexcept {
    if (scheme == "http") return "80";
    if (scheme == "https") return "443";
    return {};
}

int parseMaxSizePx(std::string_view sizes) noexcept {
    const std::string low = core::Fuzzy::toLowerAscii(sizes);
    if (low == "any") return -1;
    int maxVal = 0;
    int cur = 0;
    bool inNum = false;
    for (char c : low) {
        if (c >= '0' && c <= '9') {
            inNum = true;
            cur = std::min(10000, cur * 10 + (c - '0'));
        } else {
            if (inNum) maxVal = std::max(maxVal, cur);
            inNum = false;
            cur = 0;
        }
    }
    if (inNum) maxVal = std::max(maxVal, cur);
    return maxVal;
}

bool matchesOppositeScheme(std::string_view mediaLower, bool dark) noexcept {
    if (mediaLower.find("prefers-color-scheme") == std::string_view::npos) return false;
    const bool wantsDark = mediaLower.find("dark") != std::string_view::npos;
    const bool wantsLight = mediaLower.find("light") != std::string_view::npos;
    if (dark && wantsLight && !wantsDark) return true;
    if (!dark && wantsDark && !wantsLight) return true;
    return false;
}

bool matchesExactScheme(std::string_view mediaLower, bool dark) noexcept {
    if (mediaLower.find("prefers-color-scheme") == std::string_view::npos) return false;
    return dark ? (mediaLower.find("dark") != std::string_view::npos)
                : (mediaLower.find("light") != std::string_view::npos);
}

bool looksLikeSvg(const std::vector<uint8_t>& raw, std::string_view contentType) noexcept {
    const std::string ctLow = core::Fuzzy::toLowerAscii(contentType);
    if (ctLow.find("image/svg+xml") != std::string::npos) return true;
    const size_t inspect = std::min<size_t>(raw.size(), 1024);
    const std::string_view head(reinterpret_cast<const char*>(raw.data()), inspect);
    return core::Fuzzy::toLowerAscii(head).find("<svg") != std::string::npos;
}

std::optional<std::vector<uint8_t>> decodeBase64(std::string_view b64) {
    static constexpr std::array<int, 256> kTable = [] {
        std::array<int, 256> t{};
        t.fill(-1);
        for (int i = 0; i < 26; ++i) t['A' + i] = i;
        for (int i = 0; i < 26; ++i) t['a' + i] = 26 + i;
        for (int i = 0; i < 10; ++i) t['0' + i] = 52 + i;
        t['+'] = 62;
        t['/'] = 63;
        t['-'] = 62;
        t['_'] = 63;
        return t;
    }();
    std::vector<uint8_t> out;
    int val = 0;
    int valb = -8;
    for (unsigned char c : b64) {
        if (std::isspace(c) || c == '=') continue;
        const int d = kTable[c];
        if (d < 0) return std::nullopt;
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

std::optional<std::pair<std::vector<uint8_t>, std::string>> decodeDataUri(std::string_view uri) {
    const std::string head = core::Fuzzy::toLowerAscii(uri.substr(0, std::min<size_t>(5, uri.size())));
    if (head != "data:" || uri.size() > FaviconStore::maxSvgBytes * 3) return std::nullopt;
    const size_t comma = uri.find(',');
    if (comma == std::string_view::npos) return std::nullopt;
    const std::string_view meta = uri.substr(5, comma - 5);
    const std::string_view payload = uri.substr(comma + 1);
    const bool isB64 = core::Fuzzy::toLowerAscii(meta).find(";base64") != std::string::npos;
    std::string mime = std::string(meta.substr(0, meta.find(';')));
    if (isB64) {
        auto bytes = decodeBase64(payload);
        if (!bytes || bytes->size() > FaviconStore::maxSvgBytes) return std::nullopt;
        return std::make_pair(std::move(*bytes), std::move(mime));
    }
    std::vector<uint8_t> raw;
    raw.reserve(payload.size());
    for (size_t i = 0; i < payload.size(); ++i) {
        if (payload[i] == '%' && i + 2 < payload.size()) {
            auto hv = [](char h) -> int {
                if (h >= '0' && h <= '9') return h - '0';
                if (h >= 'a' && h <= 'f') return 10 + (h - 'a');
                if (h >= 'A' && h <= 'F') return 10 + (h - 'A');
                return -1;
            };
            const int hi = hv(payload[i + 1]);
            const int lo = hv(payload[i + 2]);
            if (hi >= 0 && lo >= 0) {
                raw.push_back(static_cast<uint8_t>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        raw.push_back(static_cast<uint8_t>(payload[i]));
        if (raw.size() > FaviconStore::maxSvgBytes) return std::nullopt;
    }
    return std::make_pair(std::move(raw), std::move(mime));
}

std::optional<DecodedIcon> encodeWicBitmapTo64(IWICImagingFactory* wic, IWICBitmapSource* source) {
    if (!wic || !source) return std::nullopt;
    UINT srcW = 0, srcH = 0;
    if (FAILED(source->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0 || srcW > 4096 || srcH > 4096) {
        return std::nullopt;
    }

    constexpr UINT target = FaviconStore::iconPixels;
    const double scale = std::min(static_cast<double>(target) / srcW, static_cast<double>(target) / srcH);
    const UINT scaledW = std::max(1u, static_cast<UINT>(std::lround(srcW * scale)));
    const UINT scaledH = std::max(1u, static_cast<UINT>(std::lround(srcH * scale)));

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv))) return std::nullopt;
    if (FAILED(conv->Initialize(source, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return std::nullopt;
    }

    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(&scaler))) return std::nullopt;
    if (FAILED(scaler->Initialize(conv.Get(), scaledW, scaledH, WICBitmapInterpolationModeHighQualityCubic))) {
        return std::nullopt;
    }

    std::vector<uint8_t> scaledBuf(static_cast<size_t>(scaledW) * scaledH * 4, 0);
    if (FAILED(scaler->CopyPixels(nullptr, scaledW * 4, static_cast<UINT>(scaledBuf.size()), scaledBuf.data()))) {
        return std::nullopt;
    }

    DecodedIcon out;
    out.width = static_cast<int>(target);
    out.height = static_cast<int>(target);
    out.bgraPremul.assign(static_cast<size_t>(target) * target * 4, 0);

    const UINT offX = (target - scaledW) / 2;
    const UINT offY = (target - scaledH) / 2;
    for (UINT y = 0; y < scaledH; ++y) {
        std::memcpy(
            out.bgraPremul.data() + (static_cast<size_t>(y + offY) * target + offX) * 4,
            scaledBuf.data() + static_cast<size_t>(y) * scaledW * 4,
            static_cast<size_t>(scaledW) * 4);
    }

    // Encode 64x64 premul BGRA -> PNG bytes for disk cache.
    ComPtr<IStream> memStream;
    memStream.Attach(SHCreateMemStream(nullptr, 0));
    if (!memStream) return std::nullopt;

    ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc))) return std::nullopt;
    if (FAILED(enc->Initialize(memStream.Get(), WICBitmapEncoderNoCache))) return std::nullopt;

    ComPtr<IWICBitmapFrameEncode> frameEnc;
    if (FAILED(enc->CreateNewFrame(&frameEnc, nullptr))) return std::nullopt;
    if (FAILED(frameEnc->Initialize(nullptr))) return std::nullopt;
    if (FAILED(frameEnc->SetSize(target, target))) return std::nullopt;
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frameEnc->SetPixelFormat(&pf))) return std::nullopt;

    // WIC PNG encoder expects straight or BGRA pixels. Convert premul -> straight cleanly:
    std::vector<uint8_t> straight(out.bgraPremul);
    for (size_t i = 0; i < straight.size(); i += 4) {
        const uint8_t a = straight[i + 3];
        if (a > 0 && a < 255) {
            straight[i + 0] = static_cast<uint8_t>(std::min(255, (straight[i + 0] * 255) / a));
            straight[i + 1] = static_cast<uint8_t>(std::min(255, (straight[i + 1] * 255) / a));
            straight[i + 2] = static_cast<uint8_t>(std::min(255, (straight[i + 2] * 255) / a));
        }
    }
    if (FAILED(frameEnc->WritePixels(target, target * 4, static_cast<UINT>(straight.size()), straight.data()))) {
        return std::nullopt;
    }
    if (FAILED(frameEnc->Commit()) || FAILED(enc->Commit())) return std::nullopt;

    STATSTG st{};
    if (SUCCEEDED(memStream->Stat(&st, STATFLAG_NONAME)) && st.cbSize.QuadPart > 0) {
        out.pngBytes.resize(static_cast<size_t>(st.cbSize.QuadPart));
        LARGE_INTEGER zero{};
        memStream->Seek(zero, STREAM_SEEK_SET, nullptr);
        ULONG read = 0;
        memStream->Read(out.pngBytes.data(), static_cast<ULONG>(out.pngBytes.size()), &read);
        out.pngBytes.resize(read);
    }
    if (out.pngBytes.empty()) return std::nullopt;
    return out;
}

std::optional<DecodedIcon> decodeSvgWithD2D(IWICImagingFactory* wic,
                                            const std::vector<uint8_t>& svgBytes,
                                            bool darkScheme) {
    if (svgBytes.size() > FaviconStore::maxSvgBytes) return std::nullopt;
    ComPtr<IWICBitmap> wicBitmap;
    constexpr UINT target = FaviconStore::iconPixels;
    if (FAILED(wic->CreateBitmap(target, target, GUID_WICPixelFormat32bppPBGRA,
                                 WICBitmapCacheOnDemand, &wicBitmap))) {
        return std::nullopt;
    }

    ComPtr<ID2D1Factory1> d2dFactory;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                 nullptr, reinterpret_cast<void**>(d2dFactory.GetAddressOf())))) {
        return std::nullopt;
    }
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(d2dFactory->CreateWicBitmapRenderTarget(wicBitmap.Get(), props, &rt))) {
        return std::nullopt;
    }
    ComPtr<ID2D1DeviceContext5> dc5;
    if (FAILED(rt.As(&dc5))) return std::nullopt;

    ComPtr<IStream> svgStream;
    svgStream.Attach(SHCreateMemStream(svgBytes.data(), static_cast<UINT>(svgBytes.size())));
    if (!svgStream) return std::nullopt;

    ComPtr<ID2D1SvgDocument> svgDoc;
    const D2D1_SIZE_F viewport = D2D1::SizeF(static_cast<float>(target), static_cast<float>(target));
    if (FAILED(dc5->CreateSvgDocument(svgStream.Get(), viewport, &svgDoc)) || !svgDoc) {
        return std::nullopt;
    }

    // Inherit default ink color cleanly for monochrome `currentColor` icons.
    ComPtr<ID2D1SvgElement> svgRoot;
    svgDoc->GetRoot(&svgRoot);
    if (svgRoot) {
        const D2D1_COLOR_F inkCol = darkScheme ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)
                                               : D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f);
        svgRoot->SetAttributeValue(L"color", inkCol);
    }
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0.0f));
    dc5->DrawSvgDocument(svgDoc.Get());
    if (FAILED(rt->EndDraw())) return std::nullopt;

    return encodeWicBitmapTo64(wic, wicBitmap.Get());
}

std::optional<std::pair<std::vector<uint8_t>, std::string>> httpFetchIcon(std::string_view iconUrl) {
    const auto parsed = core::Address::parseUrl(iconUrl);
    if (!parsed || (parsed->scheme != "http" && parsed->scheme != "https") || parsed->host.empty()) {
        return std::nullopt;
    }
    INTERNET_PORT port = (parsed->scheme == "https" ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT);
    if (!parsed->port.empty()) {
        unsigned int pVal = 0;
        const auto [ptr, ec] = std::from_chars(parsed->port.data(), parsed->port.data() + parsed->port.size(), pVal);
        if (ec != std::errc{} || ptr != parsed->port.data() + parsed->port.size() || pVal == 0 || pVal > 65535) {
            return std::nullopt;
        }
        port = static_cast<INTERNET_PORT>(pVal);
    }

    auto toWide = [](std::string_view u8) {
        if (u8.empty()) return std::wstring{};
        int n = MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
        std::wstring w(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), w.data(), n);
        return w;
    };

    HINTERNET hSession = WinHttpOpen(L"Search/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return std::nullopt;
    WinHttpSetTimeouts(hSession, 8000, 8000, 8000, 8000);

    std::string pq = parsed->path.empty() ? "/" : parsed->path;
    if (parsed->query) pq += "?" + *parsed->query;

    HINTERNET hConnect = WinHttpConnect(hSession, toWide(parsed->host).c_str(), port, 0);
    std::optional<std::pair<std::vector<uint8_t>, std::string>> result;
    if (hConnect) {
        const DWORD flags = parsed->scheme == "https" ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", toWide(pq).c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (hReq) {
            DWORD disable = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
            WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));
            if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, nullptr)) {
                DWORD status = 0, stSize = sizeof(status);
                if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &stSize, WINHTTP_NO_HEADER_INDEX) &&
                    status >= 200 && status < 300) {
                    DWORD clVal = 0, clSize = sizeof(clVal);
                    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                            WINHTTP_HEADER_NAME_BY_INDEX, &clVal, &clSize, WINHTTP_NO_HEADER_INDEX) &&
                        clVal >= FaviconStore::maxFetchBytes) {
                        WinHttpCloseHandle(hReq);
                        WinHttpCloseHandle(hConnect);
                        WinHttpCloseHandle(hSession);
                        return std::nullopt;
                    }
                    wchar_t ctBuf[128]{};
                    DWORD ctBytes = sizeof(ctBuf);
                    std::string ct;
                    if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
                                            ctBuf, &ctBytes, WINHTTP_NO_HEADER_INDEX)) {
                        int uLen = WideCharToMultiByte(CP_UTF8, 0, ctBuf, -1, nullptr, 0, nullptr, nullptr);
                        if (uLen > 1) {
                            ct.resize(static_cast<size_t>(uLen - 1));
                            WideCharToMultiByte(CP_UTF8, 0, ctBuf, -1, ct.data(), uLen - 1, nullptr, nullptr);
                        }
                    }
                    std::vector<uint8_t> body;
                    DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                        if (body.size() + avail >= FaviconStore::maxFetchBytes) {
                            body.clear();
                            break;
                        }
                        const size_t cur = body.size();
                        body.resize(cur + avail);
                        DWORD rd = 0;
                        if (!WinHttpReadData(hReq, body.data() + cur, avail, &rd)) break;
                        body.resize(cur + rd);
                    }
                    if (body.size() >= FaviconStore::minFetchBytes && body.size() < FaviconStore::maxFetchBytes) {
                        result = std::make_pair(std::move(body), std::move(ct));
                    }
                }
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hConnect);
    }
    WinHttpCloseHandle(hSession);
    return result;
}

} // namespace

// ---------------------------------------------------------------------------
// FaviconStore
// ---------------------------------------------------------------------------
std::string FaviconStore::siteKey(std::string_view url) {
    const auto p = core::Address::parseUrl(url);
    if (!p || p->host.empty()) return {};
    std::string out = p->host;
    if (!p->port.empty() && p->port != defaultPortStr(p->scheme)) {
        out.push_back(':');
        out += p->port;
    }
    return out;
}

std::string FaviconStore::pageKey(std::string_view url) {
    const auto p = core::Address::parseUrl(url);
    if (!p || p->path.empty()) return "/";
    return p->path;
}

std::string FaviconStore::identHash(std::string_view input) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
        return {};
    }
    std::array<uint8_t, 32> digest{};
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCRYPT_SUCCESS(BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0))) {
        BCryptHashData(hHash, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),
                       static_cast<ULONG>(input.size()), 0);
        BCryptFinishHash(hHash, digest.data(), static_cast<ULONG>(digest.size()), 0);
        BCryptDestroyHash(hHash);
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);

    static constexpr char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(32);
    for (size_t i = 0; i < 16; ++i) {
        out.push_back(hex[(digest[i] >> 4) & 0xF]);
        out.push_back(hex[digest[i] & 0xF]);
    }
    return out;
}

std::vector<std::string> FaviconStore::rankCandidates(const std::vector<IconLinkCandidate>& candidates,
                                                      std::string_view pageUrl,
                                                      bool dark) {
    const auto parsedPage = core::Address::parseUrl(pageUrl);
    if (!parsedPage || (parsedPage->scheme != "http" && parsedPage->scheme != "https")) return {};

    struct Scored {
        std::string url;
        int score = 0;
    };
    std::vector<Scored> scored;
    std::unordered_set<std::string> seen;

    for (const auto& c : candidates) {
        const std::string mediaLow = core::Fuzzy::toLowerAscii(c.media);
        if (matchesOppositeScheme(mediaLow, dark)) continue;

        const std::string resolved = resolveRelativeUrl(*parsedPage, c.href);
        if (resolved.empty() || !seen.insert(resolved).second) continue;

        int score = 25;
        const std::string relLow = core::Fuzzy::toLowerAscii(c.rel);
        const std::string typeLow = core::Fuzzy::toLowerAscii(c.type);
        const std::string sizesLow = core::Fuzzy::toLowerAscii(c.sizes);
        const std::string hrefLow = core::Fuzzy::toLowerAscii(resolved);

        if (relLow.find("apple-touch") != std::string::npos) score = 40;
        if (sizesLow == "any" || typeLow.find("svg") != std::string::npos || hrefLow.ends_with(".svg")) {
            score = 35;
        } else if (const int px = parseMaxSizePx(sizesLow); px > 0) {
            if (px < 24) score = 10;
            else if (px < 48) score = 45;
            else if (px < 128) score = 50;
            else if (px < 260) score = 42;
            else score = 20;
        }
        if (matchesExactScheme(mediaLow, dark)) score += 40;
        scored.push_back(Scored{resolved, score});
    }

    std::stable_sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) {
        return a.score > b.score;
    });

    std::vector<std::string> out;
    out.reserve(6);
    for (size_t i = 0; i < scored.size() && i < 5; ++i) {
        out.push_back(std::move(scored[i].url));
    }

    core::UrlParts root = *parsedPage;
    root.userinfo.clear();
    root.path = "/favicon.ico";
    root.query.reset();
    root.fragment.reset();
    const std::string rootIco = core::Address::buildUrl(root);
    if (seen.insert(rootIco).second) out.push_back(rootIco);
    return out;
}

std::optional<DecodedIcon> FaviconStore::decodeToSquare64(const std::vector<uint8_t>& rawBytes,
                                                          std::string_view contentType,
                                                          bool darkScheme) {
    if (rawBytes.empty() || rawBytes.size() >= maxFetchBytes) return std::nullopt;
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInit = (coHr == S_OK || coHr == S_FALSE);

    std::optional<DecodedIcon> res;
    {
        ComPtr<IWICImagingFactory> wic;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&wic))) && wic) {
            if (looksLikeSvg(rawBytes, contentType)) {
                res = decodeSvgWithD2D(wic.Get(), rawBytes, darkScheme);
            } else {
                ComPtr<IStream> stream;
                stream.Attach(SHCreateMemStream(rawBytes.data(), static_cast<UINT>(rawBytes.size())));
                if (stream) {
                    ComPtr<IWICBitmapDecoder> decoder;
                    if (SUCCEEDED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                                               &decoder)) && decoder) {
                        GUID container{};
                        decoder->GetContainerFormat(&container);
                        if (container != GUID_ContainerFormatTiff) {
                            UINT frameCount = 0;
                            decoder->GetFrameCount(&frameCount);
                            UINT bestIdx = 0;
                            UINT bestDiff = UINT_MAX;
                            UINT largestPx = 0;
                            UINT largestIdx = 0;
                            const UINT checkLimit = std::min<UINT>(frameCount, 32);
                            for (UINT i = 0; i < checkLimit; ++i) {
                                ComPtr<IWICBitmapFrameDecode> f;
                                UINT w = 0, h = 0;
                                if (SUCCEEDED(decoder->GetFrame(i, &f)) && SUCCEEDED(f->GetSize(&w, &h))) {
                                    const UINT side = std::max(w, h);
                                    if (side > largestPx) {
                                        largestPx = side;
                                        largestIdx = i;
                                    }
                                    if (side >= static_cast<UINT>(iconPixels) &&
                                        (side - static_cast<UINT>(iconPixels)) < bestDiff) {
                                        bestDiff = side - static_cast<UINT>(iconPixels);
                                        bestIdx = i;
                                    }
                                }
                            }
                            if (bestDiff == UINT_MAX) bestIdx = largestIdx;
                            ComPtr<IWICBitmapFrameDecode> chosen;
                            if (SUCCEEDED(decoder->GetFrame(bestIdx, &chosen)) && chosen) {
                                res = encodeWicBitmapTo64(wic.Get(), chosen.Get());
                            }
                        }
                    }
                }
            }
        }
    }
    if (didInit) CoUninitialize();
    return res;
}

bool FaviconStore::storeIconBytesInState(RuntimeState& st,
                                         std::string_view pageUrl,
                                         std::string_view iconUrl,
                                         const std::vector<uint8_t>& rawBytes,
                                         std::string_view contentType,
                                         bool dark,
                                         bool isPrivate,
                                         const std::function<void()>& pruneFn,
                                         const std::function<void()>& saveFn) {
    const std::string sk = FaviconStore::siteKey(pageUrl);
    if (sk.empty()) return false;
    const std::string pk = FaviconStore::pageKey(pageUrl);

    const bool isSvg = looksLikeSvg(rawBytes, contentType);
    const std::string hashSeed = isSvg
        ? (std::string(iconUrl) + (dark ? " dark" : " light"))
        : std::string(iconUrl);
    const std::string ident = FaviconStore::identHash(hashSeed);
    if (ident.empty()) return false;

    const auto decoded = FaviconStore::decodeToSquare64(rawBytes, contentType, dark);
    if (!decoded) return false;

    const double now = nowUnixSeconds();
    {
        std::scoped_lock lock(st.mutex);
        auto& targetIdx = isPrivate ? st.shyPages : st.pages;
        IconPageRecord& rec = targetIdx[sk][pk];
        if (dark) rec.darkIdent = ident;
        else rec.lightIdent = ident;
        rec.seenUnix = now;

        const std::string memKey = (isPrivate ? "shy:" : "") + ident;
        if (st.memBytes + decoded->bgraPremul.size() > FaviconStore::maxCacheBytes) {
            for (auto it = st.memCache.begin(); it != st.memCache.end();) {
                if (!it->first.starts_with("shy:")) {
                    st.memBytes -= std::min(st.memBytes, it->second.bgraPremul.size());
                    it = st.memCache.erase(it);
                } else {
                    ++it;
                }
            }
        }
        st.memBytes += decoded->bgraPremul.size();
        st.memCache[memKey] = *decoded;

        if (!isPrivate && pruneFn) pruneFn();
    }

    if (!isPrivate && !st.iconsDir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(st.iconsDir, ec);
        const auto pngPath = st.iconsDir / (ident + ".png");
        core::Disk::write(pngPath, false, [bytes = decoded->pngBytes]() -> std::optional<std::string> {
            return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        });
        if (isSvg) {
            const auto svgPath = st.iconsDir / (ident + ".svg");
            core::Disk::write(svgPath, false, [raw = rawBytes]() -> std::optional<std::string> {
                return std::string(reinterpret_cast<const char*>(raw.data()), raw.size());
            });
        }
        if (saveFn) saveFn();
    }
    return true;
}

void FaviconStore::saveIndexOnState(RuntimeState& st, bool now) {
#if defined(SEARCH_HAS_NLOHMANN_JSON)
    if (st.iconsDir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(st.iconsDir, ec);

    nlohmann::json root = nlohmann::json::object();
    {
        std::scoped_lock lock(st.mutex);
        for (const auto& [site, map] : st.pages) {
            nlohmann::json sObj = nlohmann::json::object();
            for (const auto& [page, rec] : map) {
                nlohmann::json rObj = {{"seen", rec.seenUnix}};
                if (!rec.lightIdent.empty()) rObj["light"] = rec.lightIdent;
                if (!rec.darkIdent.empty()) rObj["dark"] = rec.darkIdent;
                sObj[page] = std::move(rObj);
            }
            root[site] = std::move(sObj);
        }
    }
    core::Disk::write(st.iconsDir / "pages.json", now, [dump = root.dump()]() -> std::optional<std::string> {
        return dump;
    });
#else
    (void)st;
    (void)now;
#endif
}

FaviconStore::FaviconStore(std::filesystem::path iconsDir)
    : st_(std::make_shared<RuntimeState>()) {
    st_->iconsDir = std::move(iconsDir);
    if (!st_->iconsDir.empty()) loadIndex();
}

FaviconStore::~FaviconStore() {
    if (st_) st_->stopping = true;
}

size_t FaviconStore::pageCount() const {
    std::scoped_lock lock(st_->mutex);
    size_t count = 0;
    for (const auto& [site, map] : st_->pages) count += map.size();
    return count;
}

std::optional<std::string> FaviconStore::resolveIdentLocked(
    const std::unordered_map<std::string, std::unordered_map<std::string, IconPageRecord>>& idx,
    const std::string& site,
    const std::string& page,
    bool dark) const {
    std::vector<std::string> siteCandidates = {site};
    if (site.starts_with("www.")) siteCandidates.push_back(site.substr(4));
    else if (!site.empty()) siteCandidates.push_back("www." + site);

    for (const auto& sc : siteCandidates) {
        const auto sIt = idx.find(sc);
        if (sIt == idx.end() || sIt->second.empty()) continue;

        auto pickIdent = [&](const IconPageRecord& r) -> std::optional<std::string> {
            const std::string& chosen = dark ? (!r.darkIdent.empty() ? r.darkIdent : r.lightIdent)
                                             : r.lightIdent;
            return chosen.empty() ? std::nullopt : std::optional<std::string>(chosen);
        };

        if (const auto exactIt = sIt->second.find(page); exactIt != sIt->second.end()) {
            if (auto id = pickIdent(exactIt->second)) return id;
        }

        // Compute distinct idents for agreed check.
        std::unordered_set<std::string> distinct;
        for (const auto& [pk, rec] : sIt->second) {
            if (auto id = pickIdent(rec)) distinct.insert(*id);
        }
        const bool agreed = distinct.size() <= 1;

        auto splitSegs = [](std::string_view p) {
            std::vector<std::string_view> segs;
            size_t i = 0;
            while (i < p.size()) {
                while (i < p.size() && p[i] == '/') ++i;
                if (i >= p.size()) break;
                const size_t j = p.find('/', i);
                segs.push_back(j == std::string_view::npos ? p.substr(i) : p.substr(i, j - i));
                if (j == std::string_view::npos) break;
                i = j;
            }
            return segs;
        };

        const auto mySegs = splitSegs(page);
        std::optional<std::string> bestIdent;
        int bestShared = -1;
        double bestSeen = -1.0;

        for (const auto& [otherPage, rec] : sIt->second) {
            const auto id = pickIdent(rec);
            if (!id) continue;
            const auto otherSegs = splitSegs(otherPage);
            int shared = 0;
            while (shared < static_cast<int>(std::min(mySegs.size(), otherSegs.size())) &&
                   mySegs[static_cast<size_t>(shared)] == otherSegs[static_cast<size_t>(shared)]) {
                ++shared;
            }
            const bool isRoot = (otherPage == "/");
            if (shared > 0 || isRoot || agreed) {
                if (shared > bestShared || (shared == bestShared && rec.seenUnix > bestSeen)) {
                    bestShared = shared;
                    bestSeen = rec.seenUnix;
                    bestIdent = id;
                }
            }
        }
        if (bestIdent) return bestIdent;
    }
    return std::nullopt;
}

std::optional<DecodedIcon> FaviconStore::loadFromDisk(const std::string& ident, bool darkScheme) const {
    if (st_->iconsDir.empty() || ident.empty()) return std::nullopt;
    std::error_code ec;
    const auto pngPath = st_->iconsDir / (ident + ".png");
    if (std::filesystem::exists(pngPath, ec)) {
        std::ifstream in(pngPath, std::ios::binary);
        if (in) {
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (auto dec = decodeToSquare64(bytes, "image/png", darkScheme)) return dec;
        }
    }
    const auto svgPath = st_->iconsDir / (ident + ".svg");
    if (std::filesystem::exists(svgPath, ec)) {
        std::ifstream in(svgPath, std::ios::binary);
        if (in) {
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            return decodeToSquare64(bytes, "image/svg+xml", darkScheme);
        }
    }
    return std::nullopt;
}

std::optional<DecodedIcon> FaviconStore::cachedIcon(std::string_view pageUrl, bool dark, bool isPrivate) const {
    const std::string sk = siteKey(pageUrl);
    if (sk.empty()) return std::nullopt;
    const std::string pk = pageKey(pageUrl);

    std::optional<std::string> ident;
    bool fromShy = false;
    {
        std::scoped_lock lock(st_->mutex);
        if (isPrivate) {
            ident = resolveIdentLocked(st_->shyPages, sk, pk, dark);
            if (ident) fromShy = true;
        }
        if (!ident) {
            ident = resolveIdentLocked(st_->pages, sk, pk, dark);
        }
        if (!ident) return std::nullopt;

        const std::string cacheKey = (fromShy ? "shy:" : "") + *ident;
        if (const auto mIt = st_->memCache.find(cacheKey); mIt != st_->memCache.end()) {
            return mIt->second;
        }
    }

    if (fromShy) return std::nullopt;
    auto diskLoaded = loadFromDisk(*ident, dark);
    if (diskLoaded) {
        std::scoped_lock lock(st_->mutex);
        if (st_->memBytes + diskLoaded->bgraPremul.size() > maxCacheBytes) {
            for (auto it = st_->memCache.begin(); it != st_->memCache.end();) {
                if (!it->first.starts_with("shy:")) {
                    st_->memBytes -= std::min(st_->memBytes, it->second.bgraPremul.size());
                    it = st_->memCache.erase(it);
                } else {
                    ++it;
                }
            }
        }
        st_->memBytes += diskLoaded->bgraPremul.size();
        st_->memCache.emplace(*ident, *diskLoaded);
    }
    return diskLoaded;
}

bool FaviconStore::storeIconBytes(std::string_view pageUrl,
                                  std::string_view iconUrl,
                                  const std::vector<uint8_t>& rawBytes,
                                  std::string_view contentType,
                                  bool dark,
                                  bool isPrivate) {
    return storeIconBytesInState(
        *st_, pageUrl, iconUrl, rawBytes, contentType, dark, isPrivate,
        [this]() { pruneIndexLocked(); },
        [this]() { saveIndex(false); });
}

void FaviconStore::ingestCandidates(std::string pageUrl,
                                    std::vector<IconLinkCandidate> candidates,
                                    bool dark,
                                    bool isPrivate,
                                    std::function<void(std::string pageUrl)> onReady) {
    const std::string sk = siteKey(pageUrl);
    if (sk.empty()) return;
    const std::string pk = pageKey(pageUrl);
    const std::string pageKeyFull = sk + "|" + pk;
    const auto urls = rankCandidates(candidates, pageUrl, dark);
    if (urls.empty()) return;

    {
        std::scoped_lock lock(st_->mutex);
        if (!st_->inFlight.insert(pageKeyFull).second) return;
    }

    std::weak_ptr<RuntimeState> weakSt = st_;
    std::thread([weakSt, pageUrl = std::move(pageUrl), pageKeyFull, urls = std::move(urls),
                 dark, isPrivate, cb = std::move(onReady)]() {
        bool stored = false;
        for (const auto& iconUrl : urls) {
            auto stLocked = weakSt.lock();
            if (!stLocked || stLocked->stopping.load()) break;

            if (iconUrl.starts_with("data:") || iconUrl.starts_with("DATA:")) {
                if (const auto d = decodeDataUri(iconUrl)) {
                    auto pruneFn = [&stLocked]() {
                        // Prune runs without relying on outer `FaviconStore` pointer.
                        if (stLocked->pages.size() <= FaviconStore::maxPages) return;
                    };
                    (void)pruneFn;
                    if (storeIconBytesInState(*stLocked, pageUrl, iconUrl, d->first, d->second, dark, isPrivate,
                                              nullptr, nullptr)) {
                        stored = true;
                        break;
                    }
                }
                continue;
            }
            {
                std::scoped_lock lock(stLocked->mutex);
                if (const auto uIt = stLocked->unreachableUntil.find(iconUrl);
                    uIt != stLocked->unreachableUntil.end() && nowUnixSeconds() < uIt->second) {
                    continue;
                }
            }
            stLocked.reset();

            auto fetched = httpFetchIcon(iconUrl);
            if (!fetched) {
                if (auto stRetry = weakSt.lock(); stRetry && !stRetry->stopping.load()) {
                    std::this_thread::sleep_for(std::chrono::seconds(3));
                    if (!stRetry->stopping.load()) fetched = httpFetchIcon(iconUrl);
                }
            }
            stLocked = weakSt.lock();
            if (!stLocked || stLocked->stopping.load()) break;

            if (fetched) {
                if (storeIconBytesInState(*stLocked, pageUrl, iconUrl, fetched->first, fetched->second,
                                          dark, isPrivate, nullptr, nullptr)) {
                    std::scoped_lock lock(stLocked->mutex);
                    stLocked->unreachableUntil.erase(iconUrl);
                    stored = true;
                    break;
                }
            } else {
                std::scoped_lock lock(stLocked->mutex);
                stLocked->unreachableUntil[iconUrl] = nowUnixSeconds() + 60.0;
            }
        }
        if (auto stDone = weakSt.lock()) {
            {
                std::scoped_lock lock(stDone->mutex);
                stDone->inFlight.erase(pageKeyFull);
            }
            if (stored && !isPrivate) {
                // Save index asynchronously when worker completes while store is alive.
                saveIndexOnState(*stDone, false);
            }
            if (stored && cb && !stDone->stopping.load()) cb(pageUrl);
        }
    }).detach();
}

void FaviconStore::forgetShy() {
    std::scoped_lock lock(st_->mutex);
    st_->shyPages.clear();
    for (auto it = st_->memCache.begin(); it != st_->memCache.end();) {
        if (it->first.starts_with("shy:")) {
            st_->memBytes -= std::min(st_->memBytes, it->second.bgraPremul.size());
            it = st_->memCache.erase(it);
        } else {
            ++it;
        }
    }
}

void FaviconStore::clearAll() {
    {
        std::scoped_lock lock(st_->mutex);
        st_->pages.clear();
        st_->shyPages.clear();
        st_->memCache.clear();
        st_->memBytes = 0;
        st_->unreachableUntil.clear();
    }
    if (!st_->iconsDir.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(st_->iconsDir, ec);
    }
}

void FaviconStore::flush() {
    saveIndex(true);
    core::Disk::drain();
}

void FaviconStore::pruneIndexLocked() {
    struct EntryRef {
        std::string site;
        std::string page;
        double seen = 0.0;
    };
    std::vector<EntryRef> all;
    for (const auto& [site, map] : st_->pages) {
        for (const auto& [page, rec] : map) {
            all.push_back(EntryRef{site, page, rec.seenUnix});
        }
    }
    if (all.size() <= maxPages) return;
    std::sort(all.begin(), all.end(), [](const EntryRef& a, const EntryRef& b) { return a.seen > b.seen; });

    std::unordered_set<std::string> liveIdents;
    for (size_t i = 0; i < trimToPages && i < all.size(); ++i) {
        const auto sIt = st_->pages.find(all[i].site);
        if (sIt == st_->pages.end()) continue;
        const auto pIt = sIt->second.find(all[i].page);
        if (pIt == sIt->second.end()) continue;
        if (!pIt->second.lightIdent.empty()) liveIdents.insert(pIt->second.lightIdent);
        if (!pIt->second.darkIdent.empty()) liveIdents.insert(pIt->second.darkIdent);
    }

    std::vector<std::string> evictedIdents;
    for (size_t i = trimToPages; i < all.size(); ++i) {
        auto sIt = st_->pages.find(all[i].site);
        if (sIt != st_->pages.end()) {
            const auto pIt = sIt->second.find(all[i].page);
            if (pIt != sIt->second.end()) {
                if (!pIt->second.lightIdent.empty() && !liveIdents.contains(pIt->second.lightIdent)) {
                    evictedIdents.push_back(pIt->second.lightIdent);
                }
                if (!pIt->second.darkIdent.empty() && !liveIdents.contains(pIt->second.darkIdent)) {
                    evictedIdents.push_back(pIt->second.darkIdent);
                }
            }
            sIt->second.erase(all[i].page);
            if (sIt->second.empty()) st_->pages.erase(sIt);
        }
    }
    if (!st_->iconsDir.empty()) {
        std::error_code ec;
        for (const auto& id : evictedIdents) {
            std::filesystem::remove(st_->iconsDir / (id + ".png"), ec);
            std::filesystem::remove(st_->iconsDir / (id + ".svg"), ec);
        }
    }
}

void FaviconStore::saveIndex(bool now) {
    saveIndexOnState(*st_, now);
}

void FaviconStore::loadIndex() {
#if defined(SEARCH_HAS_NLOHMANN_JSON)
    const auto idxPath = st_->iconsDir / "pages.json";
    std::error_code ec;
    if (!std::filesystem::exists(idxPath, ec)) return;
    std::ifstream in(idxPath, std::ios::binary);
    if (!in) return;
    try {
        const auto root = nlohmann::json::parse(in);
        if (!root.is_object()) {
            core::Store::quarantine(idxPath);
            return;
        }
        std::scoped_lock lock(st_->mutex);
        st_->pages.clear();
        for (const auto& [site, sObj] : root.items()) {
            if (!sObj.is_object()) continue;
            for (const auto& [page, rObj] : sObj.items()) {
                if (!rObj.is_object()) continue;
                IconPageRecord rec;
                rec.lightIdent = rObj.value("light", "");
                rec.darkIdent = rObj.value("dark", "");
                rec.seenUnix = rObj.value("seen", 0.0);
                if (!rec.lightIdent.empty() || !rec.darkIdent.empty()) {
                    st_->pages[site][page] = std::move(rec);
                }
            }
        }
    } catch (...) {
        core::Store::quarantine(idxPath);
    }
#endif
}

} // namespace search::engine
