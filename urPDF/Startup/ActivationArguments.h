#pragma once

// Standard C++
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace urpdf
{
    // Windows CreateProcessW lpCommandLine limit (including terminating NUL).
    inline constexpr std::size_t MaxCreateProcessCommandLineChars = 32767;
    // Upper bound on processes spawned while relaunching unhandled shutdown activations.
    inline constexpr std::size_t MaxShutdownRelaunchProcesses = 8;

    // Returns the document path from launch arguments forwarded by another instance.
    // Accepts a full command line (unpackaged apps report the executable first) or the
    // arguments alone (packaged apps). Only absolute paths are returned, because the
    // receiving instance cannot resolve a path against the sender's working directory.
    std::optional<std::wstring> DocumentPathFromLaunchArguments(std::wstring_view arguments);

    // True when argv names a document by a path relative to the current directory.
    // Such a launch must not be redirected as is; the path has to be made absolute first.
    bool HasRelativeDocumentPathArgument(int argc, wchar_t const* const* argv);

    // Escapes a single argument for Windows CommandLineToArgvW / CRT parsing.
    std::wstring QuoteCommandLineArgument(std::wstring_view argument);

    // Returns argv[1] as a candidate CLI command name, or std::nullopt when absent or "--" (end of options).
    std::optional<std::wstring_view> CommandLineCommandName(int argc, wchar_t const* const* argv) noexcept;

    // Returns absolute paths of all documents to open, supporting a leading "--" end-of-options separator.
    std::vector<std::wstring> DocumentPathArguments(int argc, wchar_t const* const* argv);

    // Builds bounded, properly escaped relaunch command lines separated by "--"
    // so document paths cannot be parsed as CLI flags and shutdown never causes a process storm.
    std::vector<std::wstring> BuildRelaunchCommandLines(
        std::wstring_view executable,
        std::span<std::wstring const> filePaths,
        bool includeEmptyLaunch = false,
        std::size_t maxCommandLineChars = MaxCreateProcessCommandLineChars,
        std::size_t maxProcessCount = MaxShutdownRelaunchProcesses);
}
