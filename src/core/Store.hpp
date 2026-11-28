#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace search::core {

/// Storage root, test-world isolation, and corrupt-file quarantine (Store.swift parity).
class Store {
public:
    /// True if SEARCH_PROBE is set or the running executable lives inside a `\build\` folder.
    static bool testing() noexcept;

    /// Sanitized world name when `testing()` is true (e.g. "test" or "my-world"), or nullopt in production.
    static std::optional<std::string> world();

    /// True when both `testing()` and SEARCH_MEASURE are set.
    static bool measuring() noexcept;

    /// Sanitizes an arbitrary probe name to lowercase ASCII [a-z0-9-], defaulting to "test".
    static std::string sanitizeWorld(std::string_view raw);

    /// Base application folder: `%LOCALAPPDATA%\Search` or `Search (<world>)` (respects SEARCH_TEST_ROOT in test mode).
    static std::filesystem::path folder();

    /// Convenience helper returning `folder() / name`.
    static std::filesystem::path file(std::wstring_view name);

    /// Moves an unreadable/corrupt file aside to `<stem>.unreadable-<unix-ts><ext>` instead of overwriting it.
    /// Returns the quarantined path if moved, or nullopt if the file did not exist or could not be moved.
    static std::optional<std::filesystem::path> quarantine(const std::filesystem::path& target);
};

/// Serialized background file writer with newest-turn overtaking and atomic rename (Store.swift `Disk` parity).
class Disk {
public:
    using EncodeFn = std::function<std::optional<std::string>()>;

    /// Queues an atomic write to `target` (or executes synchronously on the caller thread if `now == true`).
    /// If a newer write or remove for `target` overtakes this turn before commit, this write is dropped.
    static void write(const std::filesystem::path& target, bool now, EncodeFn encode);

    /// Queues removal of `target` ordered after all prior writes and preventing superseded writes from resurrecting it.
    static void remove(const std::filesystem::path& target);

    /// Blocks until every write/remove queued before this call has finished.
    static void drain();
};

} // namespace search::core
