#include "engine/FeedXmlReader.hpp"

#include <windows.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <wrl/client.h>

#include <cstring>
#include <utility>
#include <vector>

namespace search::engine {

namespace {

std::string wideToUtf8(const wchar_t* ptr, UINT len) {
    if (!ptr || len == 0) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, ptr, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ptr, static_cast<int>(len), out.data(), needed, nullptr, nullptr);
    return out;
}

} // namespace

std::optional<core::Feed::ParsedFeed> FeedXmlReader::parse(std::string_view bytes,
                                                           std::string_view sourceUrl) {
    if (bytes.empty() || bytes.size() > static_cast<size_t>(MAXDWORD)) {
        return std::nullopt;
    }

    Microsoft::WRL::ComPtr<IStream> memStream;
    memStream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()),
                                       static_cast<UINT>(bytes.size())));
    if (!memStream) {
        return std::nullopt;
    }

    Microsoft::WRL::ComPtr<IXmlReader> reader;
    if (FAILED(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(reader.GetAddressOf()), nullptr))) {
        return std::nullopt;
    }

    // Explicitly prohibit DTDs and external entities against XXE / billion-laughs.
    if (FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit))) {
        return std::nullopt;
    }
    if (FAILED(reader->SetInput(memStream.Get()))) {
        return std::nullopt;
    }

    core::FeedReader feed;
    feed.reset(sourceUrl);
    XmlNodeType nodeType = XmlNodeType_None;
    HRESULT hr = S_OK;

    while (!feed.shouldAbort()) {
        hr = reader->Read(&nodeType);
        if (hr != S_OK) {
            break;
        }

        if (nodeType == XmlNodeType_Element) {
            const wchar_t* localW = nullptr;
            UINT localLen = 0;
            if (FAILED(reader->GetLocalName(&localW, &localLen))) break;
            const std::string localName = wideToUtf8(localW, localLen);
            const bool isEmptyElem = reader->IsEmptyElement() != FALSE;

            std::vector<std::pair<std::string, std::string>> attrs;
            if (reader->MoveToFirstAttribute() == S_OK) {
                do {
                    const wchar_t* attrNameW = nullptr;
                    UINT attrNameLen = 0;
                    const wchar_t* attrValW = nullptr;
                    UINT attrValLen = 0;
                    if (SUCCEEDED(reader->GetLocalName(&attrNameW, &attrNameLen)) &&
                        SUCCEEDED(reader->GetValue(&attrValW, &attrValLen))) {
                        std::string k = wideToUtf8(attrNameW, attrNameLen);
                        for (char& ch : k) {
                            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
                        }
                        attrs.emplace_back(std::move(k), wideToUtf8(attrValW, attrValLen));
                    }
                } while (reader->MoveToNextAttribute() == S_OK);
                reader->MoveToElement();
            }

            feed.onStartElement(localName, attrs);
            if (isEmptyElem) {
                feed.onEndElement(localName);
            }
        } else if (nodeType == XmlNodeType_EndElement) {
            const wchar_t* localW = nullptr;
            UINT localLen = 0;
            if (FAILED(reader->GetLocalName(&localW, &localLen))) break;
            feed.onEndElement(wideToUtf8(localW, localLen));
        } else if (nodeType == XmlNodeType_Text || nodeType == XmlNodeType_CDATA ||
                   nodeType == XmlNodeType_Whitespace) {
            const wchar_t* textW = nullptr;
            UINT textLen = 0;
            if (SUCCEEDED(reader->GetValue(&textW, &textLen)) && textLen > 0) {
                feed.onText(wideToUtf8(textW, textLen));
            }
        }
    }

    // Partial/malformed trailing XML keeps completed items ONLY if `<rss>`/`<feed>`/`<rdf>` root was identified.
    if (!feed.isFeed()) {
        return std::nullopt;
    }
    return feed.finish();
}

std::optional<core::Feed::ParsedFeed> FeedXmlReader::parseOrDiscover(
    std::string_view bytes,
    std::string_view sourceUrl,
    std::optional<std::string>& outAlternateFeedUrl) {
    outAlternateFeedUrl.reset();
    if (auto direct = parse(bytes, sourceUrl)) {
        return direct;
    }
    if (auto alt = core::Feed::discoverAlternateLink(bytes, sourceUrl)) {
        if (*alt != sourceUrl) {
            outAlternateFeedUrl = std::move(alt);
        }
    }
    return std::nullopt;
}

} // namespace search::engine
