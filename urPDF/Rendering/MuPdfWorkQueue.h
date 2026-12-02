#pragma once

// Project
#include "Core/BackgroundWork.h"

// Standard C++
#include <atomic>
#include <memory>
#include <optional>
#include <utility>

// Windows SDK / WinRT
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.Threading.h>
#include <winrt/Microsoft.UI.Dispatching.h>

namespace winrt::urPDF::implementation
{
    template<typename Work, typename Publish>
    void QueueMuPdfWork(urpdf::BackgroundWorkTracker::Registration registration, Work work, Publish publish)
    {
        struct Job
        {
            urpdf::BackgroundWorkTracker::Registration registration;
            std::optional<Work> work;
            Publish publish;
        };

        auto job = std::make_shared<Job>(Job{ std::move(registration), std::move(work), std::move(publish) });
        winrt::Windows::System::Threading::ThreadPool::RunAsync(
            [job](winrt::Windows::Foundation::IAsyncAction const&)
            {
                urpdf::ExecuteTrackedWork(std::move(job->registration), job->work, job->publish);
            });
    }

    template<typename Callback>
    bool TryPublishResult(
        winrt::Microsoft::UI::Dispatching::DispatcherQueue const& dispatcher,
        std::shared_ptr<std::atomic<bool>> const& cancelled,
        Callback callback) noexcept
    {
        if (cancelled->load(std::memory_order_acquire)) { return false; }
        try
        {
            if (dispatcher.TryEnqueue(std::move(callback))) { return true; }
        }
        catch (...) {}

        cancelled->store(true, std::memory_order_release);
        return false;
    }
}
