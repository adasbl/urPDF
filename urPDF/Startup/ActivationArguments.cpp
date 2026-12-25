// Corresponding
#include "ActivationArguments.h"

// Standard C++
#include <filesystem>
#include <memory>
#include <vector>

// Windows SDK
#include <windows.h>
#include <shellapi.h>

#pragma comment(lib, "shell32.lib")

namespace urpdf
{
    namespace
    {
        struct LocalFreeDeleter
        {
            void operator()(LPWSTR* arguments) const noexcept { ::LocalFree(arguments); }
        };

        std::vector<std::wstring> SplitCommandLine(std::wstring_view commandLine)
        {
            std::vector<std::wstring> tokens;
            // CommandLineToArgvW returns the current executable path for an empty string.
            if (commandLine.find_first_not_of(L" \t") == std::wstring_view::npos) { return tokens; }

            const std::wstring buffer{ commandLine };
            int count = 0;
            std::unique_ptr<LPWSTR, LocalFreeDeleter> arguments{ ::CommandLineToArgvW(buffer.c_str(), &count) };
            if (!arguments) { return tokens; }

            tokens.reserve(static_cast<std::size_t>(count));
            for (int i = 0; i < count; ++i) { tokens.emplace_back(arguments.get()[i]); }
            return tokens;
        }

        bool IsExecutablePath(std::wstring const& token)
        {
            const auto extension = std::filesystem::path{ token }.extension().wstring();
            return ::CompareStringOrdinal(extension.c_str(), static_cast<int>(extension.size()), L".exe", 4, TRUE) == CSTR_EQUAL;
        }
    }

    std::optional<std::wstring> DocumentPathFromLaunchArguments(std::wstring_view arguments)
    {
        const auto tokens = SplitCommandLine(arguments);
        const std::size_t first = !tokens.empty() && IsExecutablePath(tokens.front()) ? 1 : 0;
        if (tokens.size() <= first || tokens[first].empty()) { return std::nullopt; }

        const std::filesystem::path path{ tokens[first] };
        if (!path.is_absolute()) { return std::nullopt; }
        return path.lexically_normal().wstring();
    }

    bool HasRelativeDocumentPathArgument(int argc, wchar_t const* const* argv)
    {
        if (argc < 2 || argv == nullptr || argv[1] == nullptr || argv[1][0] == L'\0') { return false; }
        return !std::filesystem::path{ argv[1] }.is_absolute();
    }

    std::wstring QuoteCommandLineArgument(std::wstring_view argument)
    {
        std::wstring quoted;
        quoted.reserve(argument.size() + 2);
        quoted.push_back(L'"');

        std::size_t backslashes = 0;
        for (wchar_t ch : argument)
        {
            if (ch == L'\\')
            {
                ++backslashes;
                continue;
            }
            if (ch == L'"')
            {
                quoted.append(backslashes * 2 + 1, L'\\');
                quoted.push_back(L'"');
                backslashes = 0;
                continue;
            }
            if (backslashes > 0)
            {
                quoted.append(backslashes, L'\\');
                backslashes = 0;
            }
            quoted.push_back(ch);
        }

        if (backslashes > 0)
        {
            quoted.append(backslashes * 2, L'\\');
        }
        quoted.push_back(L'"');
        return quoted;
    }

    std::optional<std::wstring_view> CommandLineCommandName(int argc, wchar_t const* const* argv) noexcept
    {
        if (argc < 2 || argv == nullptr || argv[1] == nullptr || argv[1][0] == L'\0') { return std::nullopt; }
        const std::wstring_view name = argv[1];
        if (name == L"--") { return std::nullopt; }
        return name;
    }

    std::vector<std::wstring> DocumentPathArguments(int argc, wchar_t const* const* argv)
    {
        std::vector<std::wstring> paths;
        if (argc < 2 || argv == nullptr) { return paths; }

        int start = 1;
        if (argv[1] != nullptr && std::wstring_view{ argv[1] } == L"--")
        {
            start = 2;
        }

        for (int i = start; i < argc; ++i)
        {
            if (argv[i] == nullptr || argv[i][0] == L'\0') { continue; }
            std::error_code error;
            auto path = std::filesystem::absolute(argv[i], error);
            if (!error)
            {
                paths.push_back(path.wstring());
            }
        }
        return paths;
    }

    std::vector<std::wstring> BuildRelaunchCommandLines(
        std::wstring_view executable,
        std::span<std::wstring const> filePaths,
        bool includeEmptyLaunch,
        std::size_t maxCommandLineChars,
        std::size_t maxProcessCount)
    {
        if (executable.empty() || maxProcessCount == 0 || maxCommandLineChars <= 1
            || executable.find(L'\0') != std::wstring_view::npos
            || executable.find(L'"') != std::wstring_view::npos)
        {
            return {};
        }

        const std::size_t maxChars = maxCommandLineChars - 1; // Reserve space for NUL terminator.
        std::wstring exePrefix;
        exePrefix.reserve(executable.size() + 2);
        exePrefix.push_back(L'"');
        exePrefix.append(executable);
        exePrefix.push_back(L'"');
        if (exePrefix.size() > maxChars) { return {}; }

        const std::wstring batchPrefix = exePrefix + L" --";
        std::vector<std::wstring> commandLines;
        std::wstring current;

        for (auto const& path : filePaths)
        {
            if (path.empty() || path.find(L'\0') != std::wstring::npos) { continue; }

            const std::wstring addition = L" " + QuoteCommandLineArgument(path);
            if (batchPrefix.size() + addition.size() > maxChars) { continue; }

            if (current.empty())
            {
                current = batchPrefix + addition;
                continue;
            }

            if (current.size() + addition.size() <= maxChars)
            {
                current += addition;
                continue;
            }

            commandLines.push_back(std::move(current));
            current.clear();
            if (commandLines.size() >= maxProcessCount) { break; }
            current = batchPrefix + addition;
        }

        if (!current.empty() && commandLines.size() < maxProcessCount)
        {
            commandLines.push_back(std::move(current));
        }

        if (commandLines.empty() && includeEmptyLaunch)
        {
            commandLines.push_back(std::move(exePrefix));
        }
        return commandLines;
    }
}
