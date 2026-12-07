#include "server/Server.hpp"
#include "core/HTTPResponse.hpp"
#include "forward/SocketIO.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace
{
    volatile sig_atomic_t g_stop = 0;

    void OnStopSignal(int)
    {
        g_stop = 1;
    }

    // daca rulam 2 instante ale serverului
    void PrintSocketError(const char *op, const Config &cfg)
    {
        fprintf(stderr, "%s %s:%u: %s\n", op, cfg.listen_addr.c_str(),
                static_cast<unsigned>(cfg.listen_port), strerror(errno));
    }
}

bool Server::InstallSignalHandlers()
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = OnStopSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if(sigaction(SIGINT, &sa, nullptr) != 0 || sigaction(SIGTERM, &sa, nullptr) != 0)
    {
        perror("sigaction");
        return false;
    }

    // scrierea pe un socket inchis nu trebuie sa opreasca procesul
    signal(SIGPIPE, SIG_IGN);
    return true;
}

bool Server::Start()
{
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(_cfg.listen_port);
    if(inet_pton(AF_INET, _cfg.listen_addr.c_str(), &addr.sin_addr) != 1)
    {
        fprintf(stderr, "listen_addr invalid: %s (asteptam o adresa IPv4)\n", _cfg.listen_addr.c_str());
        return false;
    }

    _listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if(_listen_fd < 0)
    {
        PrintSocketError("socket", _cfg);
        return false;
    }

    // SO_REUSEADDR: putem reporni imediat pe acelasi port
    int yes = 1;
    if(setsockopt(_listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) != 0)
    {
        PrintSocketError("setsockopt SO_REUSEADDR", _cfg);
        Close();
        return false;
    }

    if(bind(_listen_fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0)
    {
        PrintSocketError("bind", _cfg);
        Close();
        return false;
    }

    if(listen(_listen_fd, SOMAXCONN) != 0)
    {
        PrintSocketError("listen", _cfg);
        Close();
        return false;
    }

    // accept() se intoarce cu EAGAIN la fiecare secunda, ca sa verificam g_stop
    // altfel un semnal venit chiar inainte de accept() ar fi observat abia la urmatorul client
    SetSocketTimeouts(_listen_fd, 1);
    return true;
}

void Server::Run()
{
    while(!g_stop)
    {
        struct sockaddr_in client_addr;
        socklen_t len = sizeof(client_addr);
        int client_fd = accept(_listen_fd, reinterpret_cast<struct sockaddr *>(&client_addr), &len);
        if(client_fd < 0)
        {
            // semnal sau timeout pe socketul de ascultare => verificam g_stop, logging, continue
            if(errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            _log.LogError(std::string("accept: ") + strerror(errno));
            continue;
        }

        // threadul principal doar pune fd-ul in coada
        // coada plina => 503 si inchidem imediat conexiunea noua cu acel client
        if(!_pool.TrySubmit(client_fd))
        {
            SetSocketTimeouts(client_fd, 1);
            SendAll(client_fd, BuildErrorResponse(503, "coada de conexiuni este plina"));
            close(client_fd);
            _log.LogError("queue full, conexiune respinsa cu 503");
        }
    }
    printf("Semnal de oprire primit, inchid proxy-ul...\n");
}

void Server::Close()
{
    if(_listen_fd >= 0)
        close(_listen_fd);
    _listen_fd = -1;
}
