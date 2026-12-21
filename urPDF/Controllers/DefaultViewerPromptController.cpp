#include "pch.h"

// Corresponding
#include "Controllers/DefaultViewerPromptController.h"

// Project
#include "Settings/AppSettings.h"
#include "Settings/DefaultPdfViewer.h"
#include "SettingsPage.xaml.h"

// Standard C++
#include <utility>

namespace xaml        = winrt::Microsoft::UI::Xaml;
namespace dispatching = winrt::Microsoft::UI::Dispatching;
namespace foundation  = winrt::Windows::Foundation;

namespace winrt::urPDF::implementation
{
    DefaultViewerPromptController::DefaultViewerPromptController(Host host)
        : m_host(std::move(host))
    {
    }

    DefaultViewerPromptController::~DefaultViewerPromptController()
    {
        Shutdown();
    }

    void DefaultViewerPromptController::Shutdown() noexcept
    {
        m_alive.reset();
    }

    bool DefaultViewerPromptController::IsClosed() const
    {
        return !m_alive || (m_host.isClosed && m_host.isClosed());
    }

    bool DefaultViewerPromptController::IsPresentationPending() const
    {
        return m_host.isPresentationPending && m_host.isPresentationPending();
    }

    void DefaultViewerPromptController::RefreshUi()
    {
        if (IsClosed()) { return; }

        if (m_host.settingsOverlay && m_host.settingsOverlay.Visibility() == xaml::Visibility::Visible && m_host.settingsFrame)
        {
            if (auto page = m_host.settingsFrame.Content().try_as<winrt::urPDF::SettingsPage>())
            {
                winrt::get_self<SettingsPage>(page)->RefreshDefaultPdfViewerStatus();
            }
        }

        if (m_host.prompt && m_host.prompt.Visibility() == xaml::Visibility::Visible
            && urpdf::QueryDefaultPdfViewerStatus() == urpdf::DefaultPdfViewerStatus::Default)
        {
            m_host.prompt.Visibility(xaml::Visibility::Collapsed);
        }
    }

    void DefaultViewerPromptController::SchedulePrompt()
    {
        if (IsClosed() || IsPresentationPending() || !m_host.dispatcher) { return; }

        std::weak_ptr<bool> weakAlive = m_alive;
        m_host.dispatcher.TryEnqueue(dispatching::DispatcherQueuePriority::Low, [this, weakAlive = std::move(weakAlive)]
        {
            if (!weakAlive.expired())
            {
                MaybeShowPrompt();
            }
        });
    }

    void DefaultViewerPromptController::MaybeShowPrompt()
    {
        if (IsClosed() || IsPresentationPending()
            || !m_host.prompt || m_host.prompt.Visibility() == xaml::Visibility::Visible
            || (m_host.printOverlay && m_host.printOverlay.Visibility() == xaml::Visibility::Visible)
            || (m_host.settingsOverlay && m_host.settingsOverlay.Visibility() == xaml::Visibility::Visible))
        {
            return;
        }

        const auto settings = urpdf::AppSettings::Instance().Get();

        urpdf::DefaultPdfViewerPromptContext promptContext;
        promptContext.promptEnabled = settings.askToSetAsDefaultPdfViewer;
        promptContext.isDeferredPresentation = IsPresentationPending();
        if (!promptContext.promptEnabled || promptContext.isDeferredPresentation) { return; }

        promptContext.status = urpdf::QueryDefaultPdfViewerStatus();
        if (!urpdf::ShouldShowDefaultPdfViewerPrompt(promptContext)) { return; }

        promptContext.alreadyPromptedThisSession = !(m_host.tryClaimPrompt && m_host.tryClaimPrompt());
        if (!urpdf::ShouldShowDefaultPdfViewerPrompt(promptContext)) { return; }

        if (m_host.dontAskAgainCheckBox)
        {
            m_host.dontAskAgainCheckBox.IsChecked(false);
        }
        m_host.prompt.Visibility(xaml::Visibility::Visible);
    }

    void DefaultViewerPromptController::DismissPrompt()
    {
        if (m_host.dontAskAgainCheckBox)
        {
            if (auto isChecked = m_host.dontAskAgainCheckBox.IsChecked(); isChecked && isChecked.Value())
            {
                urpdf::AppSettings::Instance().SetAskToSetAsDefaultPdfViewer(false);
                if (m_host.applySettingsToWindows)
                {
                    m_host.applySettingsToWindows();
                }
            }
        }

        HidePrompt();
    }

    void DefaultViewerPromptController::HidePrompt()
    {
        if (m_host.prompt)
        {
            m_host.prompt.Visibility(xaml::Visibility::Collapsed);
        }
    }

    void DefaultViewerPromptController::SetUseSolidBackground(bool useSolidBackground)
    {
        if (m_host.solidBackground)
        {
            m_host.solidBackground.Visibility(useSolidBackground ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        }
    }

    foundation::IAsyncOperation<bool> DefaultViewerPromptController::OpenDefaultAppsSettingsAsync()
    {
        DismissPrompt();
        return urpdf::OpenDefaultAppsSettingsAsync();
    }
}
