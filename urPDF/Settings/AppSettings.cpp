// Corresponding
#include "AppSettings.h"

// Standard C++
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

// Windows SDK / WinRT
#include <winrt/base.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

namespace json = winrt::Windows::Data::Json;

namespace urpdf
{
    namespace
    {
        constexpr std::wstring_view SchemaVersionKey = L"schemaVersion";
        constexpr std::wstring_view ThemeKey = L"AppTheme";
        constexpr std::wstring_view BackdropKey = L"Transparency";
        constexpr std::wstring_view WindowStateKey = L"WindowState";
        constexpr std::wstring_view DefaultPrintDialogKey = L"DefaultPrintDialog";
        constexpr std::wstring_view WindowStartupModeKey = L"WindowStartupMode";

        bool IsValid(WindowState const& state) noexcept
        {
            return (!state.normalSize || (state.normalSize->width > 0 && state.normalSize->height > 0))
                && (!state.normalPosition || (state.normalSize && !state.normalPosition->monitorDevice.empty()));
        }

        json::JsonObject WindowStateJson(WindowState const& state)
        {
            json::JsonObject root;
            root.SetNamedValue(L"maximized", json::JsonValue::CreateBooleanValue(state.maximized));
            if (state.normalSize)
            {
                root.SetNamedValue(L"normalWidth", json::JsonValue::CreateNumberValue(state.normalSize->width));
                root.SetNamedValue(L"normalHeight", json::JsonValue::CreateNumberValue(state.normalSize->height));
            }
            if (state.normalPosition)
            {
                root.SetNamedValue(L"normalOffsetX", json::JsonValue::CreateNumberValue(state.normalPosition->x));
                root.SetNamedValue(L"normalOffsetY", json::JsonValue::CreateNumberValue(state.normalPosition->y));
                root.SetNamedValue(L"monitorDevice", json::JsonValue::CreateStringValue(state.normalPosition->monitorDevice));
            }
            return root;
        }

        std::optional<std::int32_t> ParseDimension(json::IJsonValue const& value)
        {
            if (value.ValueType() != json::JsonValueType::Number) { return std::nullopt; }
            const double number = value.GetNumber();
            if (!std::isfinite(number) || number <= 0
                || number > (std::numeric_limits<std::int32_t>::max)() || number != std::floor(number))
            {
                return std::nullopt;
            }
            return static_cast<std::int32_t>(number);
        }

        std::optional<WindowState> ParseWindowState(json::IJsonValue const& value)
        {
            if (value.ValueType() != json::JsonValueType::Object) { return std::nullopt; }
            auto root = value.GetObject();
            if (!root.HasKey(L"maximized")) { return std::nullopt; }
            auto maximized = root.GetNamedValue(L"maximized");
            if (maximized.ValueType() != json::JsonValueType::Boolean) { return std::nullopt; }

            WindowState state;
            state.maximized = maximized.GetBoolean();
            if (root.HasKey(L"normalWidth") || root.HasKey(L"normalHeight"))
            {
                if (!root.HasKey(L"normalWidth") || !root.HasKey(L"normalHeight")) { return std::nullopt; }
                auto width = ParseDimension(root.GetNamedValue(L"normalWidth"));
                auto height = ParseDimension(root.GetNamedValue(L"normalHeight"));
                if (!width || !height) { return std::nullopt; }
                state.normalSize = WindowSize{ *width, *height };
            }
            if (root.HasKey(L"normalOffsetX") || root.HasKey(L"normalOffsetY") || root.HasKey(L"monitorDevice"))
            {
                if (!state.normalSize || !root.HasKey(L"normalOffsetX")
                    || !root.HasKey(L"normalOffsetY") || !root.HasKey(L"monitorDevice")) { return std::nullopt; }
                auto x = root.GetNamedValue(L"normalOffsetX");
                auto y = root.GetNamedValue(L"normalOffsetY");
                auto device = root.GetNamedValue(L"monitorDevice");
                if (x.ValueType() != json::JsonValueType::Number || y.ValueType() != json::JsonValueType::Number
                    || device.ValueType() != json::JsonValueType::String || device.GetString().empty()) { return std::nullopt; }
                const auto validCoordinate = [](double number)
                {
                    return std::isfinite(number) && number == std::floor(number)
                        && number >= (std::numeric_limits<std::int32_t>::min)()
                        && number <= (std::numeric_limits<std::int32_t>::max)();
                };
                if (!validCoordinate(x.GetNumber()) || !validCoordinate(y.GetNumber())) { return std::nullopt; }
                state.normalPosition = WindowPosition{ static_cast<std::int32_t>(x.GetNumber()),
                    static_cast<std::int32_t>(y.GetNumber()), std::wstring{ device.GetString() } };
            }
            return state;
        }

        constexpr std::wstring_view OpenFilesInExistingWindowKey = L"OpenFilesInExistingWindow";
        constexpr std::wstring_view UseWindowsAccentColorForSelectionKey = L"UseWindowsAccentColorForSelection";
        constexpr std::wstring_view AllowSelectingImagesKey = L"AllowSelectingImages";
        constexpr std::wstring_view AskToSetAsDefaultPdfViewerKey = L"AskToSetAsDefaultPdfViewer";
        constexpr std::wstring_view LastUpdateCheckKey = L"LastUpdateCheckTicks";
        constexpr std::wstring_view CheckUpdatesAtStartupKey = L"CheckUpdatesAtStartup";

        std::wstring_view ToString(bool value) noexcept
        {
            return value ? L"true" : L"false";
        }

        std::optional<bool> ParseBool(std::wstring_view text) noexcept
        {
            if (text == L"true") { return true; }
            if (text == L"false") { return false; }
            return std::nullopt;
        }

        template<typename T, typename Parse>
        bool TryReadImportedValue(json::JsonObject const& root, std::wstring_view key, Parse parse, T& value)
        {
            if (!root.HasKey(key)) { return true; }

            auto entry = root.GetNamedValue(key);
            if (entry.ValueType() != json::JsonValueType::String) { return false; }

            auto parsed = parse(entry.GetString());
            if (!parsed) { return false; }

            value = *parsed;
            return true;
        }

        bool TryReadImportedBool(json::JsonObject const& root, std::wstring_view key, bool& value)
        {
            if (!root.HasKey(key)) { return true; }

            auto entry = root.GetNamedValue(key);
            if (entry.ValueType() != json::JsonValueType::Boolean) { return false; }

            value = entry.GetBoolean();
            return true;
        }
    }

    std::wstring_view ToString(AppTheme theme) noexcept
    {
        switch (theme)
        {
        case AppTheme::Light: return L"Light";
        case AppTheme::Dark: return L"Dark";
        default: return L"Default";
        }
    }

    std::wstring_view ToString(Backdrop backdrop) noexcept
    {
        switch (backdrop)
        {
        case Backdrop::Mica: return L"Mica";
        case Backdrop::MicaAlt: return L"MicaAlt";
        default: return L"None";
        }
    }

    std::optional<AppTheme> ParseAppTheme(std::wstring_view text) noexcept
    {
        if (text == L"Default") { return AppTheme::Default; }
        if (text == L"Light") { return AppTheme::Light; }
        if (text == L"Dark") { return AppTheme::Dark; }
        return std::nullopt;
    }

    std::wstring_view ToString(PrintDialogMode mode) noexcept
    {
        switch (mode)
        {
        case PrintDialogMode::System: return L"System";
        default: return L"UrPdf";
        }
    }
    std::wstring_view ToString(WindowStartupMode mode) noexcept
    {
        switch (mode)
        {
        case WindowStartupMode::Maximized: return L"Maximized";
        case WindowStartupMode::Normal: return L"Normal";
        default: return L"RememberLastState";
        }
    }

    std::optional<PrintDialogMode> ParseDefaultPrintDialog(std::wstring_view text) noexcept
    {
        if (text == L"UrPdf") { return PrintDialogMode::UrPdf; }
        if (text == L"System") { return PrintDialogMode::System; }
        return std::nullopt;
    }
    std::optional<WindowStartupMode> ParseWindowStartupMode(std::wstring_view text) noexcept
    {
        if (text == L"RememberLastState") { return WindowStartupMode::RememberLastState; }
        if (text == L"Maximized") { return WindowStartupMode::Maximized; }
        if (text == L"Normal") { return WindowStartupMode::Normal; }
        return std::nullopt;
    }

    std::optional<Backdrop> ParseBackdrop(std::wstring_view text) noexcept
    {
        if (text == L"None") { return Backdrop::None; }
        if (text == L"Mica") { return Backdrop::Mica; }
        if (text == L"MicaAlt") { return Backdrop::MicaAlt; }
        return std::nullopt;
    }

    AppSettings::AppSettings(std::unique_ptr<ISettingsStore> store)
        : m_store(std::move(store))
    {
        auto tryRead = [&](std::wstring_view key) -> std::optional<std::wstring>
        {
            if (!m_store) { return std::nullopt; }
            try { return m_store->Read(key); }
            catch (...) { return std::nullopt; }
        };

        if (auto text = tryRead(ThemeKey))
        {
            m_cache.theme = ParseAppTheme(*text).value_or(m_cache.theme);
        }
        if (auto text = tryRead(BackdropKey))
        {
            m_cache.backdrop = ParseBackdrop(*text).value_or(m_cache.backdrop);
        }
        if (auto text = tryRead(WindowStateKey))
        {
            try
            {
                json::JsonObject root{ nullptr };
                if (json::JsonObject::TryParse(*text, root))
                {
                    m_cache.windowState = ParseWindowState(root).value_or(m_cache.windowState);
                }
            }
            catch (...) {}
        }
        if (auto text = tryRead(DefaultPrintDialogKey))
        {
            m_cache.defaultPrintDialog = ParseDefaultPrintDialog(*text).value_or(m_cache.defaultPrintDialog);
        }
        if (auto text = tryRead(WindowStartupModeKey))
        {
            m_cache.windowStartupMode = ParseWindowStartupMode(*text).value_or(m_cache.windowStartupMode);
        }
        if (auto text = tryRead(OpenFilesInExistingWindowKey))
        {
            m_cache.openFilesInExistingWindow = ParseBool(*text).value_or(m_cache.openFilesInExistingWindow);
        }
        if (auto text = tryRead(UseWindowsAccentColorForSelectionKey))
        {
            m_cache.useWindowsAccentColorForSelection = ParseBool(*text).value_or(m_cache.useWindowsAccentColorForSelection);
        }
        if (auto text = tryRead(AllowSelectingImagesKey))
        {
            m_cache.allowSelectingImages = ParseBool(*text).value_or(m_cache.allowSelectingImages);
        }
        if (auto text = tryRead(AskToSetAsDefaultPdfViewerKey))
        {
            m_cache.askToSetAsDefaultPdfViewer = ParseBool(*text).value_or(m_cache.askToSetAsDefaultPdfViewer);
        }
        if (auto text = tryRead(CheckUpdatesAtStartupKey))
        {
            m_cache.checkUpdatesAtStartup = ParseBool(*text).value_or(m_cache.checkUpdatesAtStartup);
        }
    }

    SettingsData AppSettings::Get() const
    {
        return m_cache;
    }

    void AppSettings::SetTheme(AppTheme theme)
    {
        m_cache.theme = theme;
        if (!m_store) { return; }
        try { m_store->Write(ThemeKey, ToString(theme)); }
        catch (...) {}
    }

    void AppSettings::SetBackdrop(Backdrop backdrop)
    {
        m_cache.backdrop = backdrop;
        if (!m_store) { return; }
        try { m_store->Write(BackdropKey, ToString(backdrop)); }
        catch (...) {}
    }

    void AppSettings::SetOpenFilesInExistingWindow(bool enabled)
    {
        m_cache.openFilesInExistingWindow = enabled;
        if (!m_store) { return; }
        try { m_store->Write(OpenFilesInExistingWindowKey, ToString(enabled)); }
        catch (...) {}
    }

    void AppSettings::SetUseWindowsAccentColorForSelection(bool enabled)
    {
        m_cache.useWindowsAccentColorForSelection = enabled;
        if (!m_store) { return; }
        try { m_store->Write(UseWindowsAccentColorForSelectionKey, ToString(enabled)); }
        catch (...) {}
    }

    void AppSettings::SetAllowSelectingImages(bool enabled)
    {
        m_cache.allowSelectingImages = enabled;
        if (!m_store) { return; }
        try { m_store->Write(AllowSelectingImagesKey, ToString(enabled)); }
        catch (...) {}
    }

    void AppSettings::SetAskToSetAsDefaultPdfViewer(bool enabled)
    {
        m_cache.askToSetAsDefaultPdfViewer = enabled;
        if (!m_store) { return; }
        try { m_store->Write(AskToSetAsDefaultPdfViewerKey, ToString(enabled)); }
        catch (...) {}
    }

    void AppSettings::SetCheckUpdatesAtStartup(bool enabled)
    {
        m_cache.checkUpdatesAtStartup = enabled;
        if (!m_store) { return; }
        try { m_store->Write(CheckUpdatesAtStartupKey, ToString(enabled)); }
        catch (...) {}
    }

    void AppSettings::RecordUpdateCheck() noexcept
    {
        if (!m_store) { return; }
        try { m_store->Write(LastUpdateCheckKey, std::to_wstring(winrt::clock::now().time_since_epoch().count())); }
        catch (...) {} // A failed history write must not invalidate a successful check.
    }

    std::optional<std::int64_t> AppSettings::LastUpdateCheckTicks() const noexcept
    {
        if (!m_store) { return std::nullopt; }
        try
        {
            if (auto text = m_store->Read(LastUpdateCheckKey))
            {
                size_t end{};
                auto ticks = std::stoll(*text, &end);
                if (end == text->size() && ticks > 0 && ticks <= winrt::clock::now().time_since_epoch().count())
                {
                    return ticks;
                }
            }
        }
        catch (...) {}
        return std::nullopt;
    }

    std::wstring AppSettings::ExportJson() const
    {
        json::JsonObject root;
        root.SetNamedValue(SchemaVersionKey, json::JsonValue::CreateNumberValue(SettingsSchemaVersion));
        root.SetNamedValue(ThemeKey, json::JsonValue::CreateStringValue(ToString(m_cache.theme)));
        root.SetNamedValue(BackdropKey, json::JsonValue::CreateStringValue(ToString(m_cache.backdrop)));
        root.SetNamedValue(WindowStateKey, WindowStateJson(m_cache.windowState));
        root.SetNamedValue(DefaultPrintDialogKey, json::JsonValue::CreateStringValue(ToString(m_cache.defaultPrintDialog)));
        root.SetNamedValue(WindowStartupModeKey, json::JsonValue::CreateStringValue(ToString(m_cache.windowStartupMode)));
        root.SetNamedValue(OpenFilesInExistingWindowKey, json::JsonValue::CreateBooleanValue(m_cache.openFilesInExistingWindow));
        root.SetNamedValue(UseWindowsAccentColorForSelectionKey, json::JsonValue::CreateBooleanValue(m_cache.useWindowsAccentColorForSelection));
        root.SetNamedValue(AllowSelectingImagesKey, json::JsonValue::CreateBooleanValue(m_cache.allowSelectingImages));
        root.SetNamedValue(AskToSetAsDefaultPdfViewerKey, json::JsonValue::CreateBooleanValue(m_cache.askToSetAsDefaultPdfViewer));
        root.SetNamedValue(CheckUpdatesAtStartupKey, json::JsonValue::CreateBooleanValue(m_cache.checkUpdatesAtStartup));
        return std::wstring{ root.Stringify() };
    }

    bool AppSettings::ImportJson(std::wstring_view text)
    {
        json::JsonObject root{ nullptr };
        if (!json::JsonObject::TryParse(text, root)) { return false; }

        if (!root.HasKey(SchemaVersionKey)) { return false; }
        auto version = root.GetNamedValue(SchemaVersionKey);
        if (version.ValueType() != json::JsonValueType::Number) { return false; }
        const double versionNumber = version.GetNumber();
        if (versionNumber < 1 || versionNumber > SettingsSchemaVersion || versionNumber != std::floor(versionNumber))
        {
            return false;
        }

        SettingsData imported = m_cache;
        if (!TryReadImportedValue(root, ThemeKey, ParseAppTheme, imported.theme)
            || !TryReadImportedValue(root, BackdropKey, ParseBackdrop, imported.backdrop)
            || !TryReadImportedValue(root, DefaultPrintDialogKey, ParseDefaultPrintDialog, imported.defaultPrintDialog)
            || !TryReadImportedValue(root, WindowStartupModeKey, ParseWindowStartupMode, imported.windowStartupMode)
            || !TryReadImportedBool(root, OpenFilesInExistingWindowKey, imported.openFilesInExistingWindow)
            || !TryReadImportedBool(root, UseWindowsAccentColorForSelectionKey, imported.useWindowsAccentColorForSelection)
            || !TryReadImportedBool(root, AllowSelectingImagesKey, imported.allowSelectingImages)
            || !TryReadImportedBool(root, AskToSetAsDefaultPdfViewerKey, imported.askToSetAsDefaultPdfViewer)
            || !TryReadImportedBool(root, CheckUpdatesAtStartupKey, imported.checkUpdatesAtStartup))
        {
            return false;
        }
        if (root.HasKey(WindowStateKey))
        {
            auto state = ParseWindowState(root.GetNamedValue(WindowStateKey));
            if (!state) { return false; }
            imported.windowState = *state;
        }

        try
        {
            Store(imported);
        }
        catch (...)
        {
            try { Store(m_cache); }
            catch (...) {}
            return false;
        }

        m_cache = imported;
        return true;
    }

    void AppSettings::Store(SettingsData const& settings)
    {
        if (!m_store) { throw std::runtime_error("Settings store unavailable."); }
        m_store->Write(ThemeKey, ToString(settings.theme));
        m_store->Write(BackdropKey, ToString(settings.backdrop));
        m_store->Write(OpenFilesInExistingWindowKey, ToString(settings.openFilesInExistingWindow));
        m_store->Write(UseWindowsAccentColorForSelectionKey, ToString(settings.useWindowsAccentColorForSelection));
        m_store->Write(AllowSelectingImagesKey, ToString(settings.allowSelectingImages));
        m_store->Write(AskToSetAsDefaultPdfViewerKey, ToString(settings.askToSetAsDefaultPdfViewer));
        m_store->Write(CheckUpdatesAtStartupKey, ToString(settings.checkUpdatesAtStartup));
        m_store->Write(WindowStateKey, WindowStateJson(settings.windowState).Stringify());
        m_store->Write(DefaultPrintDialogKey, ToString(settings.defaultPrintDialog));
        m_store->Write(WindowStartupModeKey, ToString(settings.windowStartupMode));
    }

    void AppSettings::SetWindowState(WindowState const& state)
    {
        if (!IsValid(state)) { return; }
        m_cache.windowState = state;
        if (!m_store) { return; }
        try { m_store->Write(WindowStateKey, WindowStateJson(state).Stringify()); }
        catch (...) {}
    }

    void AppSettings::SetDefaultPrintDialog(PrintDialogMode mode)
    {
        m_cache.defaultPrintDialog = mode;
        if (!m_store) { return; }
        try { m_store->Write(DefaultPrintDialogKey, ToString(mode)); }
        catch (...) {}
    }
    void AppSettings::SetWindowStartupMode(WindowStartupMode mode)
    {
        m_cache.windowStartupMode = mode;
        if (!m_store) { return; }
        try { m_store->Write(WindowStartupModeKey, ToString(mode)); }
        catch (...) {}
    }
}
