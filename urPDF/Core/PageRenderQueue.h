#pragma once

#include "PageRenderView.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_set>

namespace urpdf
{
    enum class DispatchResult { queued, noSpace, failed };
    enum class RenderCompletion { applied, stale, cancelled, failed, rejected, noSpace };

    // UI-thread state. Only the cancellation flag crosses the worker boundary.
    class PageRenderQueue
    {
    public:
        struct Job
        {
            PageBitmapCacheKey key;
            std::uint64_t generation{};
            std::shared_ptr<std::atomic<bool>> cancelled{ std::make_shared<std::atomic<bool>>(false) };
        };
        using Ticket = std::shared_ptr<Job const>;

        void Update(BitmapView const& wanted, std::uint64_t generation, std::size_t cacheBytes)
        {
            if (generation != m_generation || wanted != m_wanted)
            {
                // A pan can change priorities without invalidating a failed render.
                if (generation != m_generation) { m_failed.clear(); }
                else { std::erase_if(m_failed, [&](auto const& key) { return !wanted.contains(key); }); }
                m_blocked.clear();
                m_wanted = wanted;
                m_generation = generation;
            }
            if (cacheBytes < m_cacheBytes) { m_blocked.clear(); }
            m_cacheBytes = cacheBytes;
            if (auto job = m_active.lock(); job && !Current(job)) { job->cancelled->store(true); }
        }

        void Detach() noexcept
        {
            if (auto job = m_active.lock()) { job->cancelled->store(true); }
            m_wanted.clear();
            m_failed.clear();
            m_blocked.clear();
        }

        bool Blocked(PageBitmapCacheKey const& key) const
        {
            return m_failed.contains(key) || m_blocked.contains(key);
        }

        void RetryAfterSwap() noexcept { m_blocked.clear(); }

        bool Busy() const noexcept { return !m_active.expired(); }

        template<typename Ready, typename Submit>
        void Dispatch(PageRenderView& view, Ready ready, Submit submit)
        {
            std::erase_if(view.requests, ready);
            if (Busy()) { return; }
            for (auto const& request : view.requests)
            {
                auto job = Start(request.key);
                if (!job) { continue; }
                DispatchResult result;
                try { result = submit(job, request); }
                catch (...) { result = DispatchResult::failed; }
                if (result == DispatchResult::queued) { return; }
                Finish(job, result == DispatchResult::noSpace ? RenderCompletion::noSpace : RenderCompletion::failed);
            }
        }

        Ticket Start(PageBitmapCacheKey const& key)
        {
            if (Busy() || !m_wanted.contains(key) || Blocked(key)) { return {}; }
            auto job = std::make_shared<Job>(Job{ key, m_generation });
            m_active = job;
            return job;
        }

        bool Current(Ticket const& job) const
        {
            return job && job == m_active.lock() && !job->cancelled->load()
                && job->generation == m_generation && m_wanted.contains(job->key);
        }

        void Finish(Ticket const& job, RenderCompletion outcome)
        {
            if (!job || job != m_active.lock()) { return; }
            m_active.reset();
            if (job->cancelled->load()) { return; }
            if (outcome == RenderCompletion::failed) { m_failed.insert(job->key); }
            if (outcome == RenderCompletion::rejected || outcome == RenderCompletion::noSpace)
            {
                m_blocked.insert(job->key);
            }
        }

    private:
        // A dropped dispatcher callback releases its marker even during shutdown.
        std::weak_ptr<Job const> m_active;
        std::uint64_t m_generation{};
        std::size_t m_cacheBytes{};
        BitmapView m_wanted;
        std::unordered_set<PageBitmapCacheKey, PageBitmapCacheKeyHash> m_failed, m_blocked;
    };
}
