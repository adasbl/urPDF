#include "pch.h"

// Corresponding
#include "CommandLine.h"

// Project
#include "Settings/AppSettings.h"
#include "Settings/SettingsStore.h"

// Standard C++
#include <filesystem>
#include <span>
#include <string_view>

// Windows SDK / WinRT
#include <winrt/base.h>

namespace urpdf
{
    namespace
    {
        using Arguments = std::span<wchar_t const* const>;

        struct Command
        {
            std::wstring_view name;
            int (*run)(Arguments arguments);
        };

        std::optional<std::filesystem::path> SinglePathArgument(Arguments arguments)
        {
            if (arguments.size() != 1 || arguments[0][0] == L'\0') { return std::nullopt; }
            return std::filesystem::path{ arguments[0] };
        }

        int ExportSettings(Arguments arguments)
        {
            auto path = SinglePathArgument(arguments);
            if (!path) { return CommandFailed; }

            WriteTextFileAtomically(*path, winrt::to_string(AppSettings::Instance().ExportJson()));
            return CommandSucceeded;
        }

        int ImportSettings(Arguments arguments)
        {
            auto path = SinglePathArgument(arguments);
            if (!path) { return CommandFailed; }

            auto content = ReadTextFile(*path);
            const bool imported = content && AppSettings::Instance().ImportJson(winrt::to_hstring(*content));
            return imported ? CommandSucceeded : CommandFailed;
        }

        constexpr Command Commands[] = {
            { L"--export-settings", ExportSettings },
            { L"--import-settings", ImportSettings },
        };
    }

    std::optional<int> RunCommandLine(int argc, wchar_t const* const* argv)
    {
        if (argc < 2 || argv == nullptr || argv[1] == nullptr) { return std::nullopt; }

        const std::wstring_view name = argv[1];
        if (name == L"--") { return std::nullopt; }
        for (auto const& command : Commands)
        {
            if (command.name != name) { continue; }

            try
            {
                return command.run(Arguments{ argv + 2, static_cast<size_t>(argc - 2) });
            }
            catch (...)
            {
                return CommandFailed;
            }
        }
        return std::nullopt;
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

    std::optional<std::wstring> DocumentPathArgument(int argc, wchar_t const* const* argv)
    {
        auto paths = DocumentPathArguments(argc, argv);
        if (paths.empty()) { return std::nullopt; }
        return std::move(paths.front());
    }
}
