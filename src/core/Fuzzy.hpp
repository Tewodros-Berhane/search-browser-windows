#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search::core {

/// Case-insensitive UTF-8/ASCII helpers and Damerau-Levenshtein fuzzy matcher (`Fuzzy.swift` parity).
class Fuzzy {
public:
    static std::string toLowerAscii(std::string_view s);
    static std::vector<std::string> splitWordsLower(std::string_view s);
    static std::string trimWhitespace(std::string_view s);

    /// Returns 1 if every typed word is an exact substring in `textLower`,
    /// 0 if every word is either substring or passes `nearly`, nullopt otherwise.
    static std::optional<int> match(const std::vector<std::string>& typedWordsLower, std::string_view textLower);

    /// True if `wordLower` starts at a word boundary in `textLower`.
    static bool startsWord(std::string_view wordLower, std::string_view textLower) noexcept;

    /// True if first byte matches and remaining bytes of `typedLower` appear in order in `wordLower`.
    static bool abbreviates(std::string_view typedLower, std::string_view wordLower) noexcept;

    /// Damerau-Levenshtein (optimal string alignment, transposition cost 1) against word prefixes in `textLower`.
    /// Edit budget: 0 for <4 bytes, 1 for 4..7 bytes, 2 for >=8 bytes.
    static bool nearly(std::string_view typedLower, std::string_view textLower) noexcept;
};

} // namespace search::core
