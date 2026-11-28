#include "core/Fuzzy.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

namespace search::core {

namespace {

constexpr bool isWordByte(unsigned char b) noexcept {
    return b >= 0x80 || (b >= '0' && b <= '9') || (b >= 'a' && b <= 'z');
}

constexpr bool isAsciiSpace(unsigned char b) noexcept {
    return b == ' ' || b == '\t' || b == '\r' || b == '\n' || b == '\v' || b == '\f';
}

bool matchesWordPrefixWithin(std::string_view typed, std::string_view word, int allowed) noexcept {
    if (allowed <= 0) return false;
    if (word.size() < 2 || word.size() + static_cast<size_t>(allowed) < typed.size()) return false;
    // Allow first-char exact match or adjacent transposition of first two chars.
    const bool firstOk = (word[0] == typed[0]) ||
                         (typed.size() >= 2 && word.size() >= 2 && word[0] == typed[1] && word[1] == typed[0]);
    if (!firstOk) return false;

    const size_t cols = std::min(word.size(), typed.size() + static_cast<size_t>(allowed));
    const size_t rows = typed.size();
    std::vector<int> prevPrev(cols + 1, 0);
    std::vector<int> prev(cols + 1, 0);
    std::vector<int> curr(cols + 1, 0);

    for (size_t j = 0; j <= cols; ++j) prev[j] = static_cast<int>(j);

    for (size_t i = 1; i <= rows; ++i) {
        curr[0] = static_cast<int>(i);
        int rowMin = curr[0];
        for (size_t j = 1; j <= cols; ++j) {
            const int cost = (typed[i - 1] == word[j - 1]) ? 0 : 1;
            int val = std::min({
                prev[j] + 1,
                curr[j - 1] + 1,
                prev[j - 1] + cost,
            });
            if (i >= 2 && j >= 2 && typed[i - 1] == word[j - 2] && typed[i - 2] == word[j - 1]) {
                val = std::min(val, prevPrev[j - 2] + 1);
            }
            curr[j] = val;
            rowMin = std::min(rowMin, val);
        }
        if (rowMin > allowed) return false;
        prevPrev.swap(prev);
        prev.swap(curr);
    }

    for (size_t j = 1; j <= cols; ++j) {
        if (prev[j] <= allowed) return true;
    }
    return false;
}

} // namespace

std::string Fuzzy::toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

std::string Fuzzy::trimWhitespace(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && isAsciiSpace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && isAsciiSpace(static_cast<unsigned char>(s[end - 1]))) --end;
    return std::string(s.substr(start, end - start));
}

std::vector<std::string> Fuzzy::splitWordsLower(std::string_view s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && isAsciiSpace(static_cast<unsigned char>(s[i]))) ++i;
        if (i >= s.size()) break;
        size_t j = i;
        while (j < s.size() && !isAsciiSpace(static_cast<unsigned char>(s[j]))) ++j;
        out.push_back(toLowerAscii(s.substr(i, j - i)));
        i = j;
    }
    return out;
}

std::optional<int> Fuzzy::match(const std::vector<std::string>& typedWordsLower, std::string_view textLower) {
    if (typedWordsLower.empty()) return std::nullopt;
    bool allExact = true;
    for (const auto& word : typedWordsLower) {
        if (word.empty()) continue;
        if (textLower.find(word) != std::string_view::npos) continue;
        allExact = false;
        if (!nearly(word, textLower)) return std::nullopt;
    }
    return allExact ? 1 : 0;
}

bool Fuzzy::startsWord(std::string_view wordLower, std::string_view textLower) noexcept {
    if (wordLower.empty() || textLower.size() < wordLower.size()) return false;
    const bool needBoundary = isWordByte(static_cast<unsigned char>(wordLower[0]));
    size_t pos = 0;
    while ((pos = textLower.find(wordLower, pos)) != std::string_view::npos) {
        if (!needBoundary || pos == 0 || !isWordByte(static_cast<unsigned char>(textLower[pos - 1]))) {
            return true;
        }
        ++pos;
    }
    return false;
}

bool Fuzzy::abbreviates(std::string_view typedLower, std::string_view wordLower) noexcept {
    if (typedLower.empty() || wordLower.empty() || typedLower[0] != wordLower[0]) return false;
    size_t tIdx = 1;
    for (size_t wIdx = 1; wIdx < wordLower.size() && tIdx < typedLower.size(); ++wIdx) {
        if (wordLower[wIdx] == typedLower[tIdx]) ++tIdx;
    }
    return tIdx == typedLower.size();
}

bool Fuzzy::nearly(std::string_view typedLower, std::string_view textLower) noexcept {
    const int allowed = typedLower.size() < 4 ? 0 : (typedLower.size() < 8 ? 1 : 2);
    if (allowed == 0) return false;

    size_t i = 0;
    while (i < textLower.size()) {
        while (i < textLower.size() && !isWordByte(static_cast<unsigned char>(textLower[i]))) ++i;
        if (i >= textLower.size()) break;
        size_t j = i;
        while (j < textLower.size() && isWordByte(static_cast<unsigned char>(textLower[j]))) ++j;
        if (matchesWordPrefixWithin(typedLower, textLower.substr(i, j - i), allowed)) return true;
        i = j;
    }
    return false;
}

} // namespace search::core
