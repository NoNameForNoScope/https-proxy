#include "config/Config.hpp"
#include "intercept/InterceptQueue.hpp"
#include "log/Logger.hpp"
#include "pool/ThreadPool.hpp"
#include "server/ClientHandler.hpp"
#include "server/Server.hpp"
#include "ui/TerminalEditor.hpp"

#include <iostream>

int main(int argc, char *argv[])
{
    // config
    Config cfg;
    ConfigResult res = LoadConfig(argc, argv, cfg);
    if(res == ConfigResult::Help)
        return 0;
    if(res == ConfigResult::Error)
        return 1;

    
    // logger
    Logger log;
    if(!log.Open(cfg.log_file))
        return 1;


    // semnale server
    if(!Server::InstallSignalHandlers())
        return 1;

    
    // thread UI
    InterceptQueue intercept;
    TerminalEditor editor(intercept);


    // thread pool
    ThreadPool pool(cfg.workers, limits::kQueueSize,
                    [&cfg, &log, &intercept](int fd) { HandleClient(fd, cfg, log, intercept); });
    if(!pool.Start())
    {
        pool.Shutdown();
        return 1;
    }

    // start server
    Server server(cfg, pool, log);
    // daca bind esueaza
    if(!server.Start())
        return 1;


    PrintConfig(cfg);


    // start editor thread
    if(!editor.Start())
    {
        server.Close();
        pool.Shutdown();
        return 1;
    }


    // runnning server
    server.Run();

    // asteptam workerii, inchidem socketul si loggerul
    server.Close();
    intercept.CancelAll();
    editor.Stop();
    pool.Shutdown();
    log.Close();
    std::cout << "Proxy oprit." << std::endl;


    return 0;
}
