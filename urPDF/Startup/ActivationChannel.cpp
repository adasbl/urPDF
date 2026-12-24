// Corresponding
#include "ActivationChannel.h"

// Standard C++
#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <memory>
#include <utility>

// Windows SDK
#include <appmodel.h>
#include <sddl.h>

#pragma comment(lib, "advapi32.lib")

namespace urpdf
{
    namespace
    {
        constexpr std::uint32_t WireMagic = 0x55525041u; // "URPA"
        constexpr std::uint32_t WireVersion = 1u;
        constexpr std::uint32_t MaxPathCount = 4096u;
        constexpr std::uint32_t MaxPathLength = 32768u;
        constexpr std::size_t MaxPayloadBytes = 4u * 1024u * 1024u;
        constexpr std::uint8_t AckByte = 0x01u;
        constexpr DWORD PipeBufferSize = 64u * 1024u;
        constexpr DWORD ServerIoTimeoutMs = 2000u;
        constexpr DWORD ServerDrainTimeoutMs = 500u;

        struct UniqueHandle
        {
            HANDLE value{ nullptr };

            ~UniqueHandle() { Reset(); }

            UniqueHandle() = default;
            explicit UniqueHandle(HANDLE handle) noexcept : value(handle) {}
            UniqueHandle(UniqueHandle const&) = delete;
            UniqueHandle& operator=(UniqueHandle const&) = delete;

            void Reset(HANDLE next = nullptr) noexcept
            {
                if (value != nullptr && value != INVALID_HANDLE_VALUE)
                {
                    ::CloseHandle(value);
                }
                value = next;
            }

            explicit operator bool() const noexcept
            {
                return value != nullptr && value != INVALID_HANDLE_VALUE;
            }
        };

        struct LocalFreeDeleter
        {
            void operator()(void* ptr) const noexcept
            {
                if (ptr != nullptr) { ::LocalFree(ptr); }
            }
        };

        void AppendU32(std::vector<std::uint8_t>& out, std::uint32_t value)
        {
            out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
            out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
            out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
            out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
        }

        bool ReadU32(std::span<std::uint8_t const> bytes, std::size_t& offset, std::uint32_t& out) noexcept
        {
            if (offset > bytes.size() || bytes.size() - offset < sizeof(std::uint32_t))
            {
                return false;
            }
            out = static_cast<std::uint32_t>(bytes[offset])
                | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8)
                | (static_cast<std::uint32_t>(bytes[offset + 2]) << 16)
                | (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
            offset += sizeof(std::uint32_t);
            return true;
        }

        std::uint64_t HashFnv1a64(std::wstring_view text) noexcept
        {
            std::uint64_t hash = 14695981039346656037ull;
            for (wchar_t ch : text)
            {
                const auto u = static_cast<std::uint16_t>(ch);
                hash ^= static_cast<std::uint8_t>(u & 0xFFu);
                hash *= 1099511628211ull;
                hash ^= static_cast<std::uint8_t>((u >> 8) & 0xFFu);
                hash *= 1099511628211ull;
            }
            return hash;
        }

        std::wstring Hex64(std::uint64_t value)
        {
            static constexpr wchar_t Digits[] = L"0123456789abcdef";
            std::wstring result(16, L'0');
            for (int i = 15; i >= 0; --i)
            {
                result[static_cast<std::size_t>(i)] = Digits[value & 0xFu];
                value >>= 4;
            }
            return result;
        }

        std::wstring CurrentUserSidString()
        {
            UniqueHandle token;
            if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token.value))
            {
                return {};
            }

            DWORD requiredBytes = 0;
            ::GetTokenInformation(token.value, TokenUser, nullptr, 0, &requiredBytes);
            if (requiredBytes == 0) { return {}; }

            std::vector<std::uint8_t> buffer(requiredBytes);
            if (!::GetTokenInformation(token.value, TokenUser, buffer.data(), requiredBytes, &requiredBytes))
            {
                return {};
            }

            auto const* user = reinterpret_cast<TOKEN_USER const*>(buffer.data());
            LPWSTR sidRaw = nullptr;
            if (!::ConvertSidToStringSidW(user->User.Sid, &sidRaw) || sidRaw == nullptr)
            {
                return {};
            }
            std::unique_ptr<wchar_t, LocalFreeDeleter> sidGuard{ sidRaw };
            return std::wstring{ sidRaw };
        }

        std::wstring CurrentExecutablePath()
        {
            std::wstring path(MAX_PATH, L'\0');
            while (true)
            {
                const DWORD length = ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
                if (length == 0) { return {}; }
                if (length < path.size())
                {
                    path.resize(length);
                    return path;
                }
                if (path.size() >= 32768u) { return {}; }
                path.resize(path.size() * 2);
            }
        }

        bool WaitOverlappedResult(HANDLE pipe, OVERLAPPED& overlapped, HANDLE stopEvent, DWORD timeoutMs, DWORD& transferred) noexcept
        {
            HANDLE handles[2] = { overlapped.hEvent, stopEvent };
            const DWORD handleCount = stopEvent != nullptr ? 2u : 1u;
            const DWORD waitResult = ::WaitForMultipleObjects(handleCount, handles, FALSE, timeoutMs);
            if (waitResult != WAIT_OBJECT_0)
            {
                ::CancelIoEx(pipe, &overlapped);
                DWORD ignored = 0;
                ::GetOverlappedResult(pipe, &overlapped, &ignored, TRUE);
                return false;
            }
            return ::GetOverlappedResult(pipe, &overlapped, &transferred, FALSE) != FALSE;
        }

        bool ReadExactOverlapped(HANDLE pipe, std::uint8_t* buffer, std::size_t size, HANDLE ioEvent, HANDLE stopEvent, DWORD timeoutMs) noexcept
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{ timeoutMs };
            std::size_t totalRead = 0;
            while (totalRead < size)
            {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline) { return false; }
                const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                const DWORD chunkTimeout = static_cast<DWORD>((std::max)(1LL, remaining));

                ::ResetEvent(ioEvent);
                OVERLAPPED overlapped{};
                overlapped.hEvent = ioEvent;
                const DWORD toRead = static_cast<DWORD>((std::min)(size - totalRead, static_cast<std::size_t>(64u * 1024u)));
                DWORD bytesRead = 0;
                const BOOL ok = ::ReadFile(pipe, buffer + totalRead, toRead, &bytesRead, &overlapped);
                if (!ok)
                {
                    const DWORD error = ::GetLastError();
                    if (error != ERROR_IO_PENDING) { return false; }
                    if (!WaitOverlappedResult(pipe, overlapped, stopEvent, chunkTimeout, bytesRead)) { return false; }
                }
                if (bytesRead == 0) { return false; }
                totalRead += bytesRead;
            }
            return true;
        }

        bool WriteExactOverlapped(HANDLE pipe, std::uint8_t const* buffer, std::size_t size, HANDLE ioEvent, HANDLE stopEvent, DWORD timeoutMs) noexcept
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{ timeoutMs };
            std::size_t totalWritten = 0;
            while (totalWritten < size)
            {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline) { return false; }
                const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                const DWORD chunkTimeout = static_cast<DWORD>((std::max)(1LL, remaining));

                ::ResetEvent(ioEvent);
                OVERLAPPED overlapped{};
                overlapped.hEvent = ioEvent;
                const DWORD toWrite = static_cast<DWORD>((std::min)(size - totalWritten, static_cast<std::size_t>(64u * 1024u)));
                DWORD bytesWritten = 0;
                const BOOL ok = ::WriteFile(pipe, buffer + totalWritten, toWrite, &bytesWritten, &overlapped);
                if (!ok)
                {
                    const DWORD error = ::GetLastError();
                    if (error != ERROR_IO_PENDING) { return false; }
                    if (!WaitOverlappedResult(pipe, overlapped, stopEvent, chunkTimeout, bytesWritten)) { return false; }
                }
                if (bytesWritten == 0) { return false; }
                totalWritten += bytesWritten;
            }
            return true;
        }

        std::unique_ptr<void, LocalFreeDeleter> CreateCurrentUserSecurityDescriptor()
        {
            const std::wstring sid = CurrentUserSidString();
            if (sid.empty()) { return nullptr; }

            const std::wstring sddl = L"D:(A;;GA;;;" + sid + L")";
            PSECURITY_DESCRIPTOR rawDescriptor = nullptr;
            if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl.c_str(), SDDL_REVISION_1, &rawDescriptor, nullptr))
            {
                return nullptr;
            }
            return std::unique_ptr<void, LocalFreeDeleter>{ rawDescriptor };
        }
    }

    std::vector<std::uint8_t> EncodeActivationPayload(ActivationPayload const& payload)
    {
        std::vector<std::uint8_t> bytes;
        const std::uint32_t count = static_cast<std::uint32_t>((std::min)(payload.filePaths.size(), static_cast<std::size_t>(MaxPathCount)));
        bytes.reserve(12u + count * 64u);
        AppendU32(bytes, WireMagic);
        AppendU32(bytes, WireVersion);
        AppendU32(bytes, count);

        for (std::uint32_t i = 0; i < count; ++i)
        {
            auto const& path = payload.filePaths[i];
            const std::uint32_t length = static_cast<std::uint32_t>((std::min)(path.size(), static_cast<std::size_t>(MaxPathLength)));
            const std::size_t byteCount = static_cast<std::size_t>(length) * sizeof(wchar_t);
            if (bytes.size() + sizeof(std::uint32_t) + byteCount > MaxPayloadBytes)
            {
                // Rewrite the count field to match only the paths that fit.
                bytes[8] = static_cast<std::uint8_t>(i & 0xFFu);
                bytes[9] = static_cast<std::uint8_t>((i >> 8) & 0xFFu);
                bytes[10] = static_cast<std::uint8_t>((i >> 16) & 0xFFu);
                bytes[11] = static_cast<std::uint8_t>((i >> 24) & 0xFFu);
                break;
            }

            AppendU32(bytes, length);
            if (byteCount > 0)
            {
                const std::size_t start = bytes.size();
                bytes.resize(start + byteCount);
                std::memcpy(bytes.data() + start, path.data(), byteCount);
            }
        }
        return bytes;
    }

    std::optional<ActivationPayload> DecodeActivationPayload(std::span<std::uint8_t const> bytes)
    {
        if (bytes.size() > MaxPayloadBytes) { return std::nullopt; }

        std::size_t offset = 0;
        std::uint32_t magic = 0;
        std::uint32_t version = 0;
        std::uint32_t count = 0;
        if (!ReadU32(bytes, offset, magic) || !ReadU32(bytes, offset, version) || !ReadU32(bytes, offset, count))
        {
            return std::nullopt;
        }
        if (magic != WireMagic || version != WireVersion || count > MaxPathCount)
        {
            return std::nullopt;
        }

        ActivationPayload payload;
        payload.filePaths.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i)
        {
            std::uint32_t length = 0;
            if (!ReadU32(bytes, offset, length) || length > MaxPathLength)
            {
                return std::nullopt;
            }
            const std::size_t byteCount = static_cast<std::size_t>(length) * sizeof(wchar_t);
            if (bytes.size() - offset < byteCount)
            {
                return std::nullopt;
            }
            std::wstring path(length, L'\0');
            if (byteCount > 0)
            {
                std::memcpy(path.data(), bytes.data() + offset, byteCount);
                offset += byteCount;
                if (path.find(L'\0') != std::wstring::npos)
                {
                    return std::nullopt;
                }
            }
            payload.filePaths.push_back(std::move(path));
        }

        if (offset != bytes.size()) { return std::nullopt; }
        return payload;
    }

    std::wstring CurrentActivationScopeKey()
    {
        UINT32 familyLength = 0;
        if (::GetCurrentPackageFamilyName(&familyLength, nullptr) == ERROR_INSUFFICIENT_BUFFER && familyLength > 1)
        {
            std::wstring family(familyLength, L'\0');
            if (::GetCurrentPackageFamilyName(&familyLength, family.data()) == ERROR_SUCCESS)
            {
                while (!family.empty() && family.back() == L'\0') { family.pop_back(); }
                if (!family.empty()) { return L"packaged:" + family; }
            }
        }

        std::wstring executable = CurrentExecutablePath();
        if (!executable.empty())
        {
            std::error_code error;
            auto normalized = std::filesystem::weakly_canonical(executable, error);
            if (!error && !normalized.empty()) { executable = normalized.wstring(); }
            std::transform(executable.begin(), executable.end(), executable.begin(),
                [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
            return L"unpackaged:" + executable;
        }
        return L"unpackaged:default";
    }

    std::wstring BuildActivationPipeName(std::wstring_view scopeKey)
    {
        DWORD sessionId = 0;
        ::ProcessIdToSessionId(::GetCurrentProcessId(), &sessionId);

        const std::wstring sid = CurrentUserSidString();
        const std::wstring identity = sid + L"|" + std::to_wstring(sessionId) + L"|" + std::wstring{ scopeKey };
        return L"\\\\.\\pipe\\urPDF.activation." + std::to_wstring(sessionId) + L"." + Hex64(HashFnv1a64(identity));
    }

    ForwardActivationResult TryForwardActivation(
        std::wstring const& pipeName,
        ActivationPayload const& payload,
        std::chrono::milliseconds timeout)
    {
        const auto encoded = EncodeActivationPayload(payload);
        if (encoded.size() > MaxPayloadBytes) { return ForwardActivationResult::Failed; }

        const auto deadline = std::chrono::steady_clock::now() + timeout;
        UniqueHandle pipe;
        while (true)
        {
            pipe.Reset(::CreateFileW(
                pipeName.c_str(),
                GENERIC_READ | GENERIC_WRITE,
                0,
                nullptr,
                OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED,
                nullptr));
            if (pipe) { break; }

            const DWORD error = ::GetLastError();
            if (error == ERROR_FILE_NOT_FOUND)
            {
                return ForwardActivationResult::NotFound;
            }
            if (error != ERROR_PIPE_BUSY)
            {
                return ForwardActivationResult::Failed;
            }

            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) { return ForwardActivationResult::Failed; }
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
            const DWORD waitMs = static_cast<DWORD>((std::max)(1LL, remaining));
            if (!::WaitNamedPipeW(pipeName.c_str(), waitMs))
            {
                const DWORD waitError = ::GetLastError();
                if (waitError == ERROR_FILE_NOT_FOUND)
                {
                    return ForwardActivationResult::NotFound;
                }
                if (std::chrono::steady_clock::now() >= deadline)
                {
                    return ForwardActivationResult::Failed;
                }
            }
        }

        ULONG serverPid = 0;
        if (::GetNamedPipeServerProcessId(pipe.value, &serverPid) && serverPid != 0)
        {
            ::AllowSetForegroundWindow(serverPid);
        }

        UniqueHandle ioEvent{ ::CreateEventW(nullptr, TRUE, FALSE, nullptr) };
        if (!ioEvent) { return ForwardActivationResult::Failed; }

        const auto remainingMs = [&]() -> DWORD
        {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) { return 0; }
            return static_cast<DWORD>((std::max)(1LL,
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count()));
        };

        std::vector<std::uint8_t> framed;
        framed.reserve(sizeof(std::uint32_t) + encoded.size());
        AppendU32(framed, static_cast<std::uint32_t>(encoded.size()));
        framed.insert(framed.end(), encoded.begin(), encoded.end());

        const DWORD writeTimeout = remainingMs();
        if (writeTimeout == 0 || !WriteExactOverlapped(pipe.value, framed.data(), framed.size(), ioEvent.value, nullptr, writeTimeout))
        {
            return ForwardActivationResult::Failed;
        }

        std::uint8_t ack = 0;
        const DWORD readTimeout = remainingMs();
        if (readTimeout == 0 || !ReadExactOverlapped(pipe.value, &ack, 1, ioEvent.value, nullptr, readTimeout))
        {
            return ForwardActivationResult::Failed;
        }
        return ack == AckByte ? ForwardActivationResult::Forwarded : ForwardActivationResult::Failed;
    }

    ActivationServer::~ActivationServer()
    {
        Stop();
    }

    bool ActivationServer::TryStart(std::wstring pipeName, Handler handler)
    {
        Stop();
        if (pipeName.empty() || !handler) { return false; }

        auto securityDescriptor = CreateCurrentUserSecurityDescriptor();
        SECURITY_ATTRIBUTES securityAttributes{};
        SECURITY_ATTRIBUTES* securityPtr = nullptr;
        if (securityDescriptor)
        {
            securityAttributes.nLength = sizeof(securityAttributes);
            securityAttributes.lpSecurityDescriptor = securityDescriptor.get();
            securityAttributes.bInheritHandle = FALSE;
            securityPtr = &securityAttributes;
        }

        HANDLE pipe = ::CreateNamedPipeW(
            pipeName.c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            1,
            PipeBufferSize,
            PipeBufferSize,
            0,
            securityPtr);
        if (pipe == INVALID_HANDLE_VALUE)
        {
            return false;
        }

        HANDLE stopEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (stopEvent == nullptr)
        {
            ::CloseHandle(pipe);
            return false;
        }

        m_pipeName = std::move(pipeName);
        m_handler = std::move(handler);
        m_pipe = pipe;
        m_stopEvent = stopEvent;

        try
        {
            m_listener = std::thread([this] { ListenLoop(); });
        }
        catch (...)
        {
            ::CloseHandle(std::exchange(m_stopEvent, nullptr));
            ::CloseHandle(std::exchange(m_pipe, INVALID_HANDLE_VALUE));
            m_handler = nullptr;
            m_pipeName.clear();
            return false;
        }
        return true;
    }

    void ActivationServer::Stop() noexcept
    {
        if (m_stopEvent != nullptr)
        {
            ::SetEvent(m_stopEvent);
        }
        if (m_pipe != INVALID_HANDLE_VALUE)
        {
            ::CancelIoEx(m_pipe, nullptr);
        }
        if (m_listener.joinable())
        {
            m_listener.join();
        }
        if (m_pipe != INVALID_HANDLE_VALUE)
        {
            ::CloseHandle(std::exchange(m_pipe, INVALID_HANDLE_VALUE));
        }
        if (m_stopEvent != nullptr)
        {
            ::CloseHandle(std::exchange(m_stopEvent, nullptr));
        }
        m_handler = nullptr;
        m_pipeName.clear();
    }

    bool ActivationServer::IsRunning() const noexcept
    {
        return m_pipe != INVALID_HANDLE_VALUE && m_listener.joinable();
    }

    void ActivationServer::ListenLoop()
    {
        UniqueHandle connectEvent{ ::CreateEventW(nullptr, TRUE, FALSE, nullptr) };
        if (!connectEvent) { return; }

        while (::WaitForSingleObject(m_stopEvent, 0) == WAIT_TIMEOUT)
        {
            ::ResetEvent(connectEvent.value);
            OVERLAPPED overlapped{};
            overlapped.hEvent = connectEvent.value;

            bool connected = false;
            if (::ConnectNamedPipe(m_pipe, &overlapped))
            {
                connected = true;
            }
            else
            {
                const DWORD error = ::GetLastError();
                if (error == ERROR_PIPE_CONNECTED)
                {
                    connected = true;
                }
                else if (error == ERROR_IO_PENDING)
                {
                    HANDLE handles[2] = { connectEvent.value, m_stopEvent };
                    const DWORD waitResult = ::WaitForMultipleObjects(2, handles, FALSE, INFINITE);
                    if (waitResult == WAIT_OBJECT_0)
                    {
                        DWORD ignored = 0;
                        connected = ::GetOverlappedResult(m_pipe, &overlapped, &ignored, FALSE) != FALSE;
                    }
                    else
                    {
                        ::CancelIoEx(m_pipe, &overlapped);
                        DWORD ignored = 0;
                        ::GetOverlappedResult(m_pipe, &overlapped, &ignored, TRUE);
                        break;
                    }
                }
                else
                {
                    ::OutputDebugStringW(L"urPDF: activation pipe ConnectNamedPipe failed.\n");
                    break;
                }
            }

            if (connected)
            {
                HandleConnectedClient();
                ::DisconnectNamedPipe(m_pipe);
            }
        }
    }

    void ActivationServer::HandleConnectedClient()
    {
        UniqueHandle ioEvent{ ::CreateEventW(nullptr, TRUE, FALSE, nullptr) };
        if (!ioEvent) { return; }

        std::array<std::uint8_t, sizeof(std::uint32_t)> sizeBuffer{};
        if (!ReadExactOverlapped(m_pipe, sizeBuffer.data(), sizeBuffer.size(), ioEvent.value, m_stopEvent, ServerIoTimeoutMs))
        {
            return;
        }

        std::size_t sizeOffset = 0;
        std::uint32_t payloadSize = 0;
        if (!ReadU32(sizeBuffer, sizeOffset, payloadSize) || payloadSize == 0 || payloadSize > MaxPayloadBytes)
        {
            return;
        }

        std::vector<std::uint8_t> payloadBytes(payloadSize);
        if (!ReadExactOverlapped(m_pipe, payloadBytes.data(), payloadBytes.size(), ioEvent.value, m_stopEvent, ServerIoTimeoutMs))
        {
            return;
        }

        auto decoded = DecodeActivationPayload(payloadBytes);
        if (!decoded) { return; }

        try
        {
            if (m_handler)
            {
                m_handler(std::move(*decoded));
            }
        }
        catch (...)
        {
            ::OutputDebugStringW(L"urPDF: activation server handler threw an exception.\n");
            return;
        }

        if (!WriteExactOverlapped(m_pipe, &AckByte, 1, ioEvent.value, m_stopEvent, ServerDrainTimeoutMs))
        {
            return;
        }

        // Wait briefly for the client to read the ACK and close its end before disconnecting the pipe.
        std::uint8_t eofProbe = 0;
        ::ResetEvent(ioEvent.value);
        OVERLAPPED drainOverlapped{};
        drainOverlapped.hEvent = ioEvent.value;
        DWORD ignored = 0;
        if (!::ReadFile(m_pipe, &eofProbe, 1, &ignored, &drainOverlapped) && ::GetLastError() == ERROR_IO_PENDING)
        {
            WaitOverlappedResult(m_pipe, drainOverlapped, m_stopEvent, ServerDrainTimeoutMs, ignored);
        }
    }
}
