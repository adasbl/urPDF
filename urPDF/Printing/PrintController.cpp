#include "pch.h"

// Corresponding
#include "Printing/PrintController.h"

// Standard C++
#include <cstddef>
#include <utility>

// Windows SDK / WinRT
#include <printmanagerinterop.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>

namespace xaml       = winrt::Microsoft::UI::Xaml;
namespace controls   = winrt::Microsoft::UI::Xaml::Controls;
namespace media      = winrt::Microsoft::UI::Xaml::Media;
namespace imaging    = winrt::Microsoft::UI::Xaml::Media::Imaging;
namespace foundation = winrt::Windows::Foundation;
namespace printing   = winrt::Windows::Graphics::Printing;

namespace
{
    controls::Grid CreatePrintPageVisual(
        imaging::WriteableBitmap const& bitmap,
        foundation::Size const& printSize)
    {
        controls::Grid pageContainer;
        pageContainer.Width(printSize.Width);
        pageContainer.Height(printSize.Height);

        controls::Image pageImage;
        if (bitmap)
        {
            pageImage.Source(bitmap);
        }
        pageImage.Stretch(media::Stretch::Uniform);
        pageImage.HorizontalAlignment(xaml::HorizontalAlignment::Center);
        pageImage.VerticalAlignment(xaml::VerticalAlignment::Center);

        pageContainer.Children().Append(pageImage);
        return pageContainer;
    }
}

namespace winrt::urPDF::implementation
{
    PrintController::~PrintController()
    {
        Shutdown();
    }

    foundation::IAsyncOperation<bool> PrintController::StartPrintUi(
        PrintJobInput input,
        std::shared_ptr<std::atomic<bool>> workCancelled)
    {
        if (!input.hwnd)
        {
            return nullptr;
        }

        auto printPages = std::make_shared<std::vector<imaging::WriteableBitmap>>(std::move(input.pageBitmaps));
        auto cancelled = std::move(workCancelled);

        auto printInterop = winrt::get_activation_factory<printing::PrintManager, IPrintManagerInterop>();
        printing::PrintManager printManager{ nullptr };
        winrt::check_hresult(printInterop->GetForWindow(
            input.hwnd,
            winrt::guid_of<decltype(printManager)>(),
            winrt::put_abi(printManager)));

        m_printDocument = xaml::Printing::PrintDocument();
        auto printDocumentSource = m_printDocument.DocumentSource();
        auto printSize = std::make_shared<foundation::Size>(0.0f, 0.0f);

        m_printDocument.Paginate([printPages, cancelled, printSize](
            auto const& sender,
            xaml::Printing::PaginateEventArgs const& args)
        {
            if (cancelled && cancelled->load(std::memory_order_acquire)) { return; }
            auto senderDoc = sender.template as<xaml::Printing::PrintDocument>();

            auto pageDesc = args.PrintTaskOptions().GetPageDescription(1);
            printSize->Width = pageDesc.ImageableRect.Width;
            printSize->Height = pageDesc.ImageableRect.Height;

            senderDoc.SetPreviewPageCount(
                static_cast<int>(printPages->size()),
                xaml::Printing::PreviewPageCountType::Final);
        });

        m_printDocument.GetPreviewPage([printPages, cancelled, printSize](
            auto const& sender,
            xaml::Printing::GetPreviewPageEventArgs const& args)
        {
            if (cancelled && cancelled->load(std::memory_order_acquire)) { return; }
            auto senderDoc = sender.template as<xaml::Printing::PrintDocument>();
            if (args.PageNumber() > 0 && static_cast<std::size_t>(args.PageNumber()) <= printPages->size())
            {
                auto pageContainer = CreatePrintPageVisual((*printPages)[args.PageNumber() - 1], *printSize);
                senderDoc.SetPreviewPage(args.PageNumber(), pageContainer);
            }
        });

        m_printDocument.AddPages([printPages, cancelled, printSize](
            auto const& sender,
            xaml::Printing::AddPagesEventArgs const&)
        {
            if (cancelled && cancelled->load(std::memory_order_acquire)) { return; }
            auto senderDoc = sender.template as<xaml::Printing::PrintDocument>();
            for (std::size_t i = 0; i < printPages->size(); ++i)
            {
                auto pageContainer = CreatePrintPageVisual((*printPages)[i], *printSize);
                senderDoc.AddPage(pageContainer);
            }
            senderDoc.AddPagesComplete();
        });

        if (m_printManager && m_printTaskRequestedToken)
        {
            m_printManager.PrintTaskRequested(m_printTaskRequestedToken);
            m_printTaskRequestedToken = {};
        }

        m_printManager = printManager;
        m_printTaskRequestedToken = printManager.PrintTaskRequested(
            [printDocumentSource, documentTitle = std::move(input.documentTitle)](
                printing::PrintManager const&,
                printing::PrintTaskRequestedEventArgs const& args)
            {
                auto deferral = args.Request().GetDeferral();
                args.Request().CreatePrintTask(
                    documentTitle,
                    [printDocumentSource](printing::PrintTaskSourceRequestedArgs const& sourceArgs)
                    {
                        sourceArgs.SetSource(printDocumentSource);
                    });
                deferral.Complete();
            });

        foundation::IAsyncOperation<bool> showPrintUIOp{ nullptr };
        winrt::check_hresult(printInterop->ShowPrintUIForWindowAsync(
            input.hwnd,
            winrt::guid_of<decltype(showPrintUIOp)>(),
            winrt::put_abi(showPrintUIOp)));
        return showPrintUIOp;
    }

    void PrintController::Shutdown() noexcept
    {
        m_printDocument = nullptr;
        if (m_printManager && m_printTaskRequestedToken)
        {
            try { m_printManager.PrintTaskRequested(m_printTaskRequestedToken); } catch (...) {}
            m_printTaskRequestedToken = {};
        }
        m_printManager = nullptr;
    }
}
