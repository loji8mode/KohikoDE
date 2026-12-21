#pragma once

#include <array>
#include <chrono>
#include <functional>
#include <poll.h>
#include <span>
#include <string>
#include <vector>

namespace Kohiko
{

// One line per Unix socket connection. Handlers run on the WM thread,
// while incomplete requests and replies wait in the existing event loop.
class IPCServer
{
public:
    using Handler = std::function<std::string(const std::string&)>;
    using Clock = std::chrono::steady_clock;

    ~IPCServer();

    bool Start(const std::string& path, Handler handler);
    void Stop();

    Clock::time_point PreparePoll(std::vector<pollfd>& fds, Clock::time_point now);
    void Dispatch(std::span<const pollfd> ready);

private:
    struct Client
    {
        int fd = -1;
        Clock::time_point deadline{};
        std::string request;
        std::string response;
        size_t written = 0;
    };

    static void Close(Client& client);
    void Service(Client& client, short events);

    int m_listenFd = -1;
    std::string m_path;
    Handler m_handler;
    std::array<Client, 16> m_clients;
};

}
