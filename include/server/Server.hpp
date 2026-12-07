#ifndef SERVER_HPP
#define SERVER_HPP

#include "config/Config.hpp"
#include "log/Logger.hpp"
#include "pool/ThreadPool.hpp"

// socketul de ascultare si bucla de accept()
class Server
{
private:
    const Config &_cfg;
    ThreadPool &_pool;
    Logger &_log;
    int _listen_fd = -1;

public:
    Server(const Config &cfg, ThreadPool &pool, Logger &log) : _cfg(cfg), _pool(pool), _log(log) {}
    ~Server() { Close(); }
    Server(const Server &) = delete;
    Server &operator=(const Server &) = delete;

    // socket(), SO_REUSEADDR, bind(), listen()
    bool Start();

    // accept() in bucla pana la SIGINT/SIGTERM
    void Run();

    void Close();

    // SIGINT/SIGTERM opresc accept loopul
    // SIGPIPE e ignored
    static bool InstallSignalHandlers();
};

#endif
