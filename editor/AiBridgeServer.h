#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace aerig
{
struct AiBridgeRequest
{
    std::string method;
    std::string target;
    std::string body;
};

struct AiBridgeResponse
{
    int status = 200;
    std::string contentType = "application/json";
    std::string body;
};

class AiBridgeServer
{
public:
    AiBridgeServer();
    ~AiBridgeServer();
    AiBridgeServer(const AiBridgeServer&) = delete;
    AiBridgeServer& operator=(const AiBridgeServer&) = delete;

    static std::filesystem::path DefaultEndpointPath();
    bool Start(const std::filesystem::path& endpointPath, const wchar_t* title, std::string_view docTitle = {});
    void Stop();

    // Called once per editor frame, exclusively on the editor thread.
    void Pump(const std::function<AiBridgeResponse(const AiBridgeRequest&)>& handler);

private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace aerig
