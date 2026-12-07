#pragma once

// Standard C++
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Windows SDK
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace urpdf
{
    struct ActivationPayload
    {
        std::vector<std::wstring> filePaths;

        bool operator==(ActivationPayload const&) const = default;
    };

    enum class ForwardActivationResult
    {
        Forwarded,
        NotFound,
        Failed,
    };

    // Wire serialization helpers for single-instance activation messages.
    std::vector<std::uint8_t> EncodeActivationPayload(ActivationPayload const& payload);
    std::optional<ActivationPayload> DecodeActivationPayload(std::span<std::uint8_t const> bytes);

    // Builds a Windows named pipe path scoped to the current user, session, and scope key.
    std::wstring BuildActivationPipeName(std::wstring_view scopeKey);

    // Returns a scope key identifying the current installation (package family name when packaged,
    // canonical executable path hash when unpackaged).
    std::wstring CurrentActivationScopeKey();

    // Sends an activation payload to an existing primary instance listening on pipeName.
    // Grants foreground permission to the server process before transmitting and waits for an ACK.
    ForwardActivationResult TryForwardActivation(
        std::wstring const& pipeName,
        ActivationPayload const& payload,
        std::chrono::milliseconds timeout = std::chrono::milliseconds{ 3000 });

    // Owns the primary instance's named pipe and dispatches incoming activations on a background thread.
    class ActivationServer final
    {
    public:
        using Handler = std::function<void(ActivationPayload)>;

        ActivationServer() = default;
        ~ActivationServer();

        ActivationServer(ActivationServer const&) = delete;
        ActivationServer& operator=(ActivationServer const&) = delete;

        // Atomically claims primary-instance ownership via FILE_FLAG_FIRST_PIPE_INSTANCE.
        // Returns false if another instance already owns pipeName or pipe creation fails.
        bool TryStart(std::wstring pipeName, Handler handler);

        // Stops accepting new connections, joins the listener thread, and closes the pipe handle.
        void Stop() noexcept;

        bool IsRunning() const noexcept;

    private:
        void ListenLoop();
        void HandleConnectedClient();

        std::wstring m_pipeName;
        Handler m_handler;
        HANDLE m_pipe{ INVALID_HANDLE_VALUE };
        HANDLE m_stopEvent{ nullptr };
        std::thread m_listener;
    };
}
