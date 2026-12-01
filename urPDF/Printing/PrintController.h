#pragma once

// Standard C++
#include <atomic>
#include <memory>
#include <vector>

// Windows SDK / WinRT
#include <windows.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Printing.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.Printing.h>

namespace winrt::urPDF::implementation
{
    struct PrintJobInput
    {
        HWND hwnd{ nullptr };
        winrt::hstring documentTitle;
        std::vector<winrt::Microsoft::UI::Xaml::Media::Imaging::WriteableBitmap> pageBitmaps;
    };

    class PrintController final
    {
    public:
        PrintController() = default;
        ~PrintController();

        PrintController(PrintController const&) = delete;
        PrintController& operator=(PrintController const&) = delete;

        // Synchronously configures PrintDocument and PrintManager, then returns
        // the WinRT operation from ShowPrintUIForWindowAsync. The caller holds a
        // strong reference across co_await so PrintController never suspends.
        winrt::Windows::Foundation::IAsyncOperation<bool> StartPrintUi(
            PrintJobInput input,
            std::shared_ptr<std::atomic<bool>> workCancelled);

        void Shutdown() noexcept;

    private:
        winrt::Microsoft::UI::Xaml::Printing::PrintDocument m_printDocument{ nullptr };
        winrt::Windows::Graphics::Printing::PrintManager m_printManager{ nullptr };
        winrt::event_token m_printTaskRequestedToken{};
    };
}
