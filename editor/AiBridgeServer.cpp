#include "AiBridgeServer.h"

#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>

namespace aerig
{
namespace
{
using namespace std::chrono_literals;
constexpr std::size_t kMaxHeaderBytes = 8192;
constexpr std::size_t kMaxBodyBytes = 128 * 1024;
using Clock = std::chrono::steady_clock;

AiBridgeResponse Error(int status, const char* message)
{
    return {status, "application/json", nlohmann::json{{"error", message}}.dump()};
}

const char* Reason(int status)
{
    switch (status)
    {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Content Too Large";
    case 422: return "Unprocessable Content";
    case 503: return "Service Unavailable";
    default: return "Internal Server Error";
    }
}

bool SendAll(SOCKET socket, std::string_view bytes, Clock::time_point deadline)
{
    while (!bytes.empty() && Clock::now() < deadline)
    {
        const int sent = send(socket, bytes.data(), static_cast<int>(std::min<std::size_t>(bytes.size(), 65536)), 0);
        if (sent <= 0)
        {
            return false;
        }
        bytes.remove_prefix(sent);
    }
    return bytes.empty();
}

void Send(SOCKET socket, const AiBridgeResponse& response)
{
    const std::string headers = "HTTP/1.1 " + std::to_string(response.status) + " " + Reason(response.status) +
        "\r\nContent-Type: " + response.contentType + "\r\nContent-Length: " +
        std::to_string(response.body.size()) +
        "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n";
    const auto deadline = Clock::now() + 2s;
    if (SendAll(socket, headers, deadline))
    {
        SendAll(socket, response.body, deadline);
    }
}

void FinishRejectedRequest(SOCKET socket, const AiBridgeResponse& response, const std::atomic<bool>& stopping)
{
    Send(socket, response);
    // Finish sending the status before closing a socket with an unread request body.
    shutdown(socket, SD_SEND);
    const auto deadline = Clock::now() + 400ms;
    std::array<char, 4096> discard{};
    while (!stopping && Clock::now() < deadline &&
           recv(socket, discard.data(), static_cast<int>(discard.size()), 0) > 0)
    {
    }
}

std::string_view TakeLine(std::string_view& input)
{
    const auto end = input.find("\r\n");
    const auto line = input.substr(0, end);
    input.remove_prefix(end == input.npos ? input.size() : end + 2);
    return line;
}

bool EqualToken(std::string_view lhs, std::string_view rhs)
{
    if (lhs.size() != rhs.size())
    {
        return false;
    }
    unsigned diff = 0;
    for (std::size_t i = 0; i < lhs.size(); ++i)
    {
        diff |= static_cast<unsigned>(lhs[i] ^ rhs[i]);
    }
    return diff == 0;
}

std::optional<AiBridgeResponse> ReadRequest(SOCKET socket, std::string_view host, std::string_view authorization,
                                            const std::atomic<bool>& stopping, AiBridgeRequest& request)
{
    std::string bytes;
    std::array<char, 4096> buffer{};
    const auto deadline = Clock::now() + 3s;
    const auto readMore = [&]() {
        if (stopping || Clock::now() >= deadline)
        {
            return false;
        }
        const int count = recv(socket, buffer.data(), static_cast<int>(buffer.size()), 0);
        if (count <= 0)
        {
            return false;
        }
        bytes.append(buffer.data(), count);
        return true;
    };
    auto headerEnd = bytes.find("\r\n\r\n");
    while (headerEnd == bytes.npos && bytes.size() < kMaxHeaderBytes && readMore())
    {
        headerEnd = bytes.find("\r\n\r\n");
    }
    if (headerEnd == bytes.npos || headerEnd > kMaxHeaderBytes)
    {
        return Error(400, "Invalid HTTP header");
    }

    std::string_view headers(bytes.data(), headerEnd);
    const auto line = TakeLine(headers);
    const auto methodEnd = line.find(' ');
    const auto targetEnd = line.rfind(' ');
    if (methodEnd == line.npos || targetEnd <= methodEnd + 1 || line.substr(targetEnd + 1) != "HTTP/1.1")
    {
        return Error(400, "Expected an HTTP/1.1 request");
    }
    request.method = line.substr(0, methodEnd);
    request.target = line.substr(methodEnd + 1, targetEnd - methodEnd - 1);
    if (request.target.front() != '/' ||
        std::any_of(request.target.begin(), request.target.end(), [](unsigned char c) { return c <= 32 || c > 126; }))
    {
        return Error(400, "Invalid request target");
    }
    if (request.method != "GET" && request.method != "POST")
    {
        return Error(405, "Use GET or POST");
    }

    std::optional<std::size_t> length;
    bool hostSeen = false;
    bool authorized = false;
    bool authSeen = false;
    bool jsonBody = false;
    while (!headers.empty())
    {
        const auto field = TakeLine(headers);
        const auto colon = field.find(':');
        if (colon == field.npos || colon == 0)
        {
            return Error(400, "Invalid HTTP header field");
        }
        std::string name(field.substr(0, colon));
        for (char& c : name)
        {
            if (c >= 'A' && c <= 'Z')
            {
                c += 'a' - 'A';
            }
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
            {
                return Error(400, "Invalid HTTP header name");
            }
        }
        auto value = field.substr(colon + 1);
        const auto start = value.find_first_not_of(" \t");
        value = start == value.npos ? std::string_view{} : value.substr(start, value.find_last_not_of(" \t") - start + 1);
        if (name == "origin" || name == "transfer-encoding")
        {
            return Error(403, "Browser origins and transfer encodings are rejected");
        }
        if (name == "host")
        {
            if (hostSeen || value != host)
            {
                return Error(403, "Invalid Host header");
            }
            hostSeen = true;
        }
        else if (name == "authorization")
        {
            if (authSeen)
            {
                return Error(400, "Duplicate Authorization header");
            }
            authSeen = true;
            authorized = EqualToken(value, authorization);
        }
        else if (name == "content-length")
        {
            std::size_t parsed = 0;
            if (length || value.empty())
            {
                return Error(400, "Invalid Content-Length");
            }
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
            if (error != std::errc{} || end != value.data() + value.size())
            {
                return Error(400, "Invalid Content-Length");
            }
            if (parsed > kMaxBodyBytes)
            {
                return Error(413, "JSON request exceeds 128 KiB");
            }
            length = parsed;
        }
        else if (name == "content-type")
        {
            jsonBody = value == "application/json" || value.starts_with("application/json;");
        }
    }
    if (!hostSeen || !authorized)
    {
        return Error(401, "Endpoint token required");
    }
    const std::size_t bodyBytes = length.value_or(0);
    if ((request.method == "POST" && (!jsonBody || bodyBytes == 0)) ||
        (request.method == "GET" && bodyBytes != 0))
    {
        return Error(400, "POST requires an application/json body and GET takes no body");
    }
    const std::size_t bodyStart = headerEnd + 4;
    while (bytes.size() < bodyStart + bodyBytes && readMore())
    {
    }
    if (bytes.size() != bodyStart + bodyBytes)
    {
        return Error(400, "Request does not match Content-Length");
    }
    request.body = bytes.substr(bodyStart);
    return {};
}

std::string NewToken()
{
    std::array<unsigned char, 32> random{};
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
    {
        return {};
    }
    std::string token;
    constexpr std::string_view hex = "0123456789abcdef";
    for (unsigned char byte : random)
    {
        token += hex[byte >> 4];
        token += hex[byte & 15];
    }
    return token;
}

std::string Utf8(const wchar_t* title)
{
    if (!title)
    {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, title, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1)
    {
        return {};
    }
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, title, -1, result.data(), size, nullptr, nullptr);
    result.pop_back();
    return result;
}
} // namespace

struct AiBridgeServer::State
{
    struct Job
    {
        AiBridgeRequest request;
        std::optional<AiBridgeResponse> response;
    };

    SOCKET listener = INVALID_SOCKET;
    HANDLE endpointLock = INVALID_HANDLE_VALUE;
    bool winsock = false;
    bool published = false;
    std::filesystem::path endpoint;
    std::string host;
    std::string authorization;
    std::thread thread;
    std::atomic<bool> stopping{false};
    std::mutex mutex;
    std::condition_variable ready;
    std::shared_ptr<Job> pending;

    ~State()
    {
        {
            std::lock_guard lock(mutex);
            stopping = true;
            ready.notify_all();
        }
        if (thread.joinable())
        {
            thread.join();
        }
        if (listener != INVALID_SOCKET)
        {
            closesocket(listener);
        }
        if (winsock)
        {
            WSACleanup();
        }
        if (published)
        {
            for (int attempt = 0; attempt < 3; ++attempt)
            {
                if (DeleteFileW(endpoint.c_str()) || GetLastError() != ERROR_SHARING_VIOLATION)
                {
                    break;
                }
                std::this_thread::sleep_for(20ms);
            }
        }
        if (endpointLock != INVALID_HANDLE_VALUE)
        {
            CloseHandle(endpointLock);
        }
    }

    void Handle(SOCKET socket)
    {
        const DWORD timeout = 400;
        setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        auto job = std::make_shared<Job>();
        if (auto error = ReadRequest(socket, host, authorization, stopping, job->request))
        {
            if (!stopping)
            {
                FinishRejectedRequest(socket, *error, stopping);
            }
            return;
        }

        std::unique_lock lock(mutex);
        if (stopping)
        {
            return;
        }
        pending = job;
        if (!ready.wait_for(lock, 8s, [&] { return stopping || pending != job; }))
        {
            pending.reset(); // It never reached the UI, so a retry cannot repeat an edit.
            lock.unlock();
            Send(socket, Error(503, "Editor is busy; request was not executed"));
            return;
        }
        ready.wait(lock, [&] { return stopping || job->response.has_value(); });
        if (!stopping)
        {
            lock.unlock();
            Send(socket, *job->response);
        }
    }

    void Listen()
    {
        while (!stopping)
        {
            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(listener, &readable);
            timeval wait{0, 100000};
            const int selected = select(0, &readable, nullptr, nullptr, &wait);
            if (selected == SOCKET_ERROR)
            {
                return;
            }
            if (selected == 0)
            {
                continue;
            }
            const SOCKET client = accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET)
            {
                continue;
            }
            try
            {
                Handle(client);
            }
            catch (...)
            {
                // A failed connection must leave the editor and listener running.
            }
            closesocket(client);
        }
    }
};

AiBridgeServer::AiBridgeServer() = default;
AiBridgeServer::~AiBridgeServer() = default;

std::filesystem::path AiBridgeServer::DefaultEndpointPath()
{
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
    {
        return {};
    }
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owned(local, CoTaskMemFree);
    return std::filesystem::path(local) / L"AeRig" / L"editor-endpoint.json";
}

bool AiBridgeServer::Start(const std::filesystem::path& endpointPath, const wchar_t* title, std::string_view docTitle)
{
    if (state_ || endpointPath.empty())
    {
        return false;
    }
    try
    {
        auto state = std::make_unique<State>();
        state->endpoint = endpointPath;
        std::filesystem::create_directories(endpointPath.parent_path());
        auto lockPath = endpointPath;
        lockPath += L".lock";
        state->endpointLock = CreateFileW(lockPath.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                          FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (state->endpointLock == INVALID_HANDLE_VALUE)
        {
            return false;
        }
        const std::string token = NewToken();
        WSADATA data{};
        if (token.empty() || WSAStartup(MAKEWORD(2, 2), &data) != 0)
        {
            return false;
        }
        state->winsock = true;
        state->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        const BOOL exclusive = TRUE;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int addrSize = sizeof(addr);
        if (state->listener == INVALID_SOCKET ||
            setsockopt(state->listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) != 0 ||
            bind(state->listener, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
            listen(state->listener, SOMAXCONN) != 0 ||
            getsockname(state->listener, reinterpret_cast<sockaddr*>(&addr), &addrSize) != 0)
        {
            return false;
        }
        const unsigned port = ntohs(addr.sin_port);
        state->host = "127.0.0.1:" + std::to_string(port);
        state->authorization = "Bearer " + token;
        const nlohmann::json details{{"url", "http://" + state->host}, {"port", port}, {"token", token},
                                     {"pid", GetCurrentProcessId()},
                                     {"docTitle", docTitle.empty() ? Utf8(title) : std::string(docTitle)}};
        const auto description = details.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        auto temp = endpointPath;
        temp += L".tmp";
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << description;
        out.close();
        if (!out || !MoveFileExW(temp.c_str(), endpointPath.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            DeleteFileW(temp.c_str());
            return false;
        }
        state->published = true;
        state->thread = std::thread([ptr = state.get()] { ptr->Listen(); });
        state_ = std::move(state);
        return true;
    }
    catch (...)
    {
        return false;
    }
}

void AiBridgeServer::Stop()
{
    state_.reset();
}

void AiBridgeServer::Pump(const std::function<AiBridgeResponse(const AiBridgeRequest&)>& handler)
{
    if (!state_)
    {
        return;
    }
    std::shared_ptr<State::Job> job;
    {
        std::lock_guard lock(state_->mutex);
        job = std::move(state_->pending);
        if (!job)
        {
            return;
        }
        state_->ready.notify_all();
    }
    AiBridgeResponse response;
    try
    {
        response = handler(job->request);
    }
    catch (...)
    {
        response = Error(500, "Editor command failed");
    }
    {
        std::lock_guard lock(state_->mutex);
        job->response = std::move(response);
        state_->ready.notify_all();
    }
}
} // namespace aerig
