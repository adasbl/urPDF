#pragma once
#include <optional>
#include <utility>

namespace urpdf
{
    // All transitions run on the UI dispatcher. Only the current request is copied to the worker.
    template<class Request>
    class PreviewQueue
    {
    public:
        enum class Action { discard, render, publish };

        bool Matches(Request const& request) const { return m_latest == request; }
        void Clear() { m_latest.reset(); }
        Request const& Latest() const { return *m_latest; }

        bool Submit(Request request)
        {
            if (Matches(request)) { return false; }
            m_latest = std::move(request);
            return !std::exchange(m_busy, true);
        }

        Action Finish(Request const& completed, bool success)
        {
            if (m_latest && !Matches(completed)) { return Action::render; }
            m_busy = false;
            if (!m_latest) { return Action::discard; }
            if (!success) { Clear(); }
            return Action::publish;
        }

    private:
        bool m_busy{};
        std::optional<Request> m_latest;
    };
}
