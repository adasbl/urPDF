#pragma once

// Windows SDK / WinRT
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>

namespace winrt::urPDF::implementation
{
    inline bool IsFocusInsideElement(
        winrt::Microsoft::UI::Xaml::XamlRoot const& xamlRoot,
        winrt::Microsoft::UI::Xaml::DependencyObject const& container)
    {
        if (!xamlRoot || !container) { return false; }
        auto focused = winrt::Microsoft::UI::Xaml::Input::FocusManager::GetFocusedElement(xamlRoot)
            .try_as<winrt::Microsoft::UI::Xaml::DependencyObject>();
        while (focused)
        {
            if (focused == container) { return true; }
            focused = winrt::Microsoft::UI::Xaml::Media::VisualTreeHelper::GetParent(focused);
        }
        return false;
    }
}
