#pragma once

// Project
#include "Settings/SettingsNavigation.h"

// Standard C++
#include <functional>
#include <utility>

// Windows SDK / WinRT
#include <unknwn.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>

namespace urpdf
{
    struct SettingsHostCallbacks
    {
        std::function<void(SettingsCategory)> navigateToCategory;
        std::function<void(winrt::hstring const&)> themeChanged;
        std::function<void(winrt::hstring const&)> backdropChanged;
        std::function<void(bool)> textSelectionColorChanged;
        std::function<void(bool)> imageSelectionChanged;
    };

    struct __declspec(uuid("7F5C9B6D-2A8E-4D1C-9E3A-6B1C4F8D2E01")) ISettingsHostContext : ::IUnknown
    {
        virtual void NavigateToCategory(SettingsCategory category) const = 0;
        virtual void NotifyThemeChanged(winrt::hstring const& themeTag) const = 0;
        virtual void NotifyBackdropChanged(winrt::hstring const& backdropTag) const = 0;
        virtual void NotifyTextSelectionColorChanged(bool enabled) const = 0;
        virtual void NotifyImageSelectionChanged(bool enabled) const = 0;
    };

    struct SettingsHostContext : winrt::implements<SettingsHostContext, winrt::Windows::Foundation::IInspectable, ISettingsHostContext>
    {
        explicit SettingsHostContext(SettingsHostCallbacks callbacks)
            : m_callbacks(std::move(callbacks))
        {
        }

        void NavigateToCategory(SettingsCategory category) const override
        {
            if (m_callbacks.navigateToCategory)
            {
                m_callbacks.navigateToCategory(category);
            }
        }

        void NotifyThemeChanged(winrt::hstring const& themeTag) const override
        {
            if (m_callbacks.themeChanged)
            {
                m_callbacks.themeChanged(themeTag);
            }
        }

        void NotifyBackdropChanged(winrt::hstring const& backdropTag) const override
        {
            if (m_callbacks.backdropChanged)
            {
                m_callbacks.backdropChanged(backdropTag);
            }
        }

        void NotifyTextSelectionColorChanged(bool enabled) const override
        {
            if (m_callbacks.textSelectionColorChanged)
            {
                m_callbacks.textSelectionColorChanged(enabled);
            }
        }

        void NotifyImageSelectionChanged(bool enabled) const override
        {
            if (m_callbacks.imageSelectionChanged)
            {
                m_callbacks.imageSelectionChanged(enabled);
            }
        }

    private:
        SettingsHostCallbacks m_callbacks;
    };
}
