#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace search::core {

/// Watches a directory using Win32 ReadDirectoryChangesW and invokes `onChange` when `targetFilename` changes.
class FileWatcher {
public:
    using Callback = std::function<void()>;

    FileWatcher();
    ~FileWatcher();

    FileWatcher(const FileWatcher&) = delete;
    FileWatcher& operator=(const FileWatcher&) = delete;

    /// Starts watching `file.parent_path()` for writes/renames affecting `file.filename()`.
    bool start(const std::filesystem::path& file, Callback onChange);
    void stop();
    bool isRunning() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace search::core
