#include "AiBridgeApi.h"
#include "EditorSession.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>

int wmain(int argc, wchar_t** argv)
{
    using namespace aerig;
    using namespace std::chrono_literals;
    if (argc != 3)
    {
        return 2;
    }
    EditorSession session;
    ImageLayer layer;
    layer.name = "Rig test artwork";
    layer.width = 64;
    layer.height = 48;
    layer.rgbaPixels.resize(static_cast<std::size_t>(layer.width) * layer.height * 4, 255);
    if (session.AddImageLayer(layer) != CommandResult::Applied)
    {
        return 3;
    }
    layer.name = "Pin test artwork";
    layer.position = {16, 16};
    if (session.AddImageLayer(std::move(layer)) != CommandResult::Applied ||
        session.ResetMeshToQuadForLayer(2) != CommandResult::Applied ||
        session.AddPin(0, PinKind::Position, {32, 32}) != CommandResult::Applied ||
        session.AddPin(0, PinKind::Position, {56, 38}) != CommandResult::Applied)
    {
        return 4;
    }
    AiBridgeServer server;
    if (!server.Start(argv[1], L"Rig API test"))
    {
        std::fprintf(stderr, "Failed to open test endpoint\n");
        return 5;
    }
    AiBridgeServer rival;
    if (rival.Start(argv[1], L"Duplicate endpoint"))
    {
        std::fprintf(stderr, "Multiple servers own the same endpoint file\n");
        return 6;
    }
    const auto deadline = std::chrono::steady_clock::now() + 65s;
    const std::filesystem::path stopFile(argv[2]);
    while (!std::filesystem::exists(stopFile))
    {
        if (std::chrono::steady_clock::now() >= deadline)
        {
            return 7;
        }
        server.Pump([&](const AiBridgeRequest& request) {
            return HandleAiBridgeRequest(session, {96, 72, 24, 0, {}, 0, false}, request);
        });
        std::this_thread::sleep_for(2ms);
    }
    server.Stop();
    return 0;
}
