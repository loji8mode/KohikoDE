#include "IPCServer.h"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <utility>

namespace Kohiko
{

IPCServer::~IPCServer()
{
    Stop();
}

bool IPCServer::Start(const std::string& path, Handler handler)
{
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path))
        return false;
    std::snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path.c_str());

    m_listenFd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (m_listenFd < 0)
        return false;

    ::unlink(path.c_str());
    if (bind(m_listenFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0)
    {
        Stop();
        return false;
    }
    m_path = path;
    if (listen(m_listenFd, 8) < 0)
    {
        Stop();
        return false;
    }

    m_handler = std::move(handler);
    return true;
}

void IPCServer::Close(Client& client)
{
    if (client.fd >= 0)
        ::close(client.fd);
    client = {};
}

void IPCServer::Stop()
{
    for (auto& client : m_clients)
        Close(client);

    if (m_listenFd >= 0)
    {
        ::close(m_listenFd);
        m_listenFd = -1;
    }

    if (!m_path.empty())
    {
        ::unlink(m_path.c_str());
        m_path.clear();
    }
}

IPCServer::Clock::time_point IPCServer::PreparePoll(std::vector<pollfd>& fds, Clock::time_point now)
{
    auto deadline = Clock::time_point::max();
    const auto listener = fds.size();
    fds.push_back({-1, POLLIN, 0});
    for (auto& client : m_clients)
    {
        if (client.fd >= 0 && client.deadline <= now)
            Close(client);

        if (client.fd < 0)
        {
            fds[listener].fd = m_listenFd;
            continue;
        }
        fds.push_back({client.fd, client.response.empty() ? short(POLLIN) : short(POLLOUT), 0});
        deadline = std::min(deadline, client.deadline);
    }
    return deadline;
}

void IPCServer::Dispatch(std::span<const pollfd> ready)
{
    size_t index = 1;
    for (auto& client : m_clients)
        if (client.fd >= 0)
            Service(client, ready[index++].revents);

    if (!(ready.front().revents & POLLIN))
        return;
    auto free = std::find_if(m_clients.begin(), m_clients.end(),
                             [](const Client& client) { return client.fd < 0; });
    if (free == m_clients.end())
        return;
    const int fd = accept4(m_listenFd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0)
        return;
    free->fd = fd;
    free->deadline = Clock::now() + std::chrono::seconds(1);
    Service(*free, POLLIN);
}

void IPCServer::Service(Client& client, short events)
{
    if (events & (POLLERR | POLLNVAL))
    {
        Close(client);
        return;
    }
    if (events & POLLHUP && !(events & POLLIN))
    {
        Close(client);
        return;
    }
    if (client.response.empty() && (events & POLLIN))
    {
        char buffer[4096];
        const auto received = read(client.fd, buffer, sizeof(buffer) - client.request.size());
        if (received < 0)
        {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
                Close(client);
            return;
        }

        client.request.append(buffer, static_cast<size_t>(received));
        const auto newline = client.request.find('\n');
        if (newline != std::string::npos)
            client.request.resize(newline);
        else if (received > 0 && client.request.size() < sizeof(buffer))
            return;
        else if (received > 0)
            client.response = "error: request too long";

        if (client.response.empty())
        {
            if (client.request.ends_with('\r'))
                client.request.pop_back();
            client.response = !client.request.empty() && m_handler ? m_handler(client.request) : "error: no handler";
        }
        client.response += '\n';
        events |= POLLOUT;
    }

    if (!client.response.empty() && (events & POLLOUT))
    {
        const auto remaining = client.response.size() - client.written;
        const auto sent = send(client.fd, client.response.data() + client.written, remaining, MSG_NOSIGNAL);
        if (sent > 0)
        {
            client.written += static_cast<size_t>(sent);
            if (client.written == client.response.size())
                Close(client);
        }
        else if (sent == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
        {
            Close(client);
        }
    }
}

}
