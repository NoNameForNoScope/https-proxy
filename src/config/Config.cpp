#include "config/Config.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>

namespace
{
    std::string Trim(const std::string &s)
    {
        size_t start = s.find_first_not_of(" \t\r");
        if(start == std::string::npos)
            return "";
        size_t end = s.find_last_not_of(" \t\r");
        return s.substr(start, end - start + 1);
    }

    // strtol cu verificare: tot sirul trebuie sa fie numar si sa fie in [min, max]
    bool ParseNumber(const std::string &text, long min, long max, long &out)
    {
        if(text.empty())
            return false;
        errno = 0;
        char *end = nullptr;
        long value = std::strtol(text.c_str(), &end, 10);
        if(errno != 0 || *end != '\0' || value < min || value > max)
            return false;
        out = value;
        return true;
    }

    bool ParsePort(const std::string &text, uint16_t &port)
    {
        long value;
        if(!ParseNumber(text, 1, 65535, value))
            return false;
        port = static_cast<uint16_t>(value);
        return true;
    }

    bool ParseWorkers(const std::string &text, int &workers)
    {
        long value;
        if(!ParseNumber(text, limits::kMinWorkers, limits::kMaxWorkers, value))
            return false;
        workers = static_cast<int>(value);
        return true;
    }

    bool ParseYesNo(const std::string &text, bool &out)
    {
        if(text == "yes" || text == "1" || text == "true")
            out = true;
        else if(text == "no" || text == "0" || text == "false")
            out = false;
        else
            return false;
        return true;
    }

    // "host:port" pentru --upstream
    bool ParseHostPort(const std::string &text, std::string &host, uint16_t &port)
    {
        size_t colon = text.rfind(':');
        if(colon == std::string::npos || colon == 0)
            return false;
        host = text.substr(0, colon);
        return ParsePort(text.substr(colon + 1), port);
    }

    // o linie "cheie=valoare" din proxy.conf
    bool ApplyKey(Config &cfg, const std::string &key, const std::string &value)
    {
        if(key == "listen_addr")
        {
            cfg.listen_addr = value;
            return !value.empty();
        }
        if(key == "listen_port")
            return ParsePort(value, cfg.listen_port);
        if(key == "workers")
            return ParseWorkers(value, cfg.workers);
        if(key == "upstream_enabled")
            return ParseYesNo(value, cfg.upstream_enabled);
        if(key == "upstream_host")
        {
            cfg.upstream_host = value;
            return !value.empty();
        }
        if(key == "upstream_port")
            return ParsePort(value, cfg.upstream_port);
        if(key == "log_file")
        {
            cfg.log_file = value;
            return !value.empty();
        }
        // cheie necunoscuta: warning, nu eroare
        std::cerr << "warning: proxy.conf: cheie necunoscuta '" << key << "', ignorata\n";
        return true;
    }

    // daca fisierul lipseste pornim cu valorile implicite si afisam un warning
    bool LoadFile(const std::string &path, Config &cfg)
    {
        std::ifstream file(path);
        if(!file)
        {
            std::cerr << "warning: nu pot deschide " << path << " (" << std::strerror(errno)
                      << "), folosesc valorile implicite\n";
            return true;
        }

        std::string line;
        int line_no = 0;
        while(std::getline(file, line))
        {
            line_no++;
            // tot ce e dupa '#' e comentariu
            size_t hash = line.find('#');
            if(hash != std::string::npos)
                line.erase(hash);
            line = Trim(line);
            if(line.empty())
                continue;

            size_t eq = line.find('=');
            if(eq == std::string::npos)
            {
                std::cerr << "error: " << path << ":" << line_no << ": lipseste '='\n";
                return false;
            }
            std::string key = Trim(line.substr(0, eq));
            std::string value = Trim(line.substr(eq + 1));
            if(!ApplyKey(cfg, key, value))
            {
                std::cerr << "error: " << path << ":" << line_no << ": valoare invalida pentru '"
                          << key << "': '" << value << "'\n";
                return false;
            }
        }
        return true;
    }
}

ConfigResult LoadConfig(int argc, char *argv[], Config &cfg)
{
    // primul argument care nu incepe cu "--" e pathul lui proxy.conf
    std::string conf_path = "proxy.conf";
    int first_opt = 1;
    if(argc > 1 && std::strncmp(argv[1], "--", 2) != 0)
    {
        conf_path = argv[1];
        first_opt = 2;
    }

    // --help nu are nevoie de fisier
    for(int i = 1; i < argc; i++)
        if(std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0)
        {
            PrintUsage(argv[0]);
            return ConfigResult::Help;
        }

    if(!LoadFile(conf_path, cfg))
        return ConfigResult::Error;

    // argumentele din CLI are prioritate fata de fisier
    for(int i = first_opt; i < argc; i++)
    {
        std::string opt = argv[i];
        bool has_value = i + 1 < argc;

        if(opt == "--port" && has_value)
        {
            if(!ParsePort(argv[++i], cfg.listen_port))
            {
                std::cerr << "error: --port: port invalid '" << argv[i] << "'\n";
                return ConfigResult::Error;
            }
        }
        else if(opt == "--workers" && has_value)
        {
            if(!ParseWorkers(argv[++i], cfg.workers))
            {
                std::cerr << "error: --workers: trebuie intre " << limits::kMinWorkers << " si "
                          << limits::kMaxWorkers << "\n";
                return ConfigResult::Error;
            }
        }
        else if(opt == "--upstream" && has_value)
        {
            if(!ParseHostPort(argv[++i], cfg.upstream_host, cfg.upstream_port))
            {
                std::cerr << "error: --upstream: format asteptat host:port\n";
                return ConfigResult::Error;
            }
            cfg.upstream_enabled = true;
        }
        // upstream-ul se poate opri si din CLI
        else if(opt == "--no-upstream")
            cfg.upstream_enabled = false;
        else
        {
            std::cerr << "error: optiune necunoscuta sau fara valoare: " << opt << "\n";
            PrintUsage(argv[0]);
            return ConfigResult::Error;
        }
    }
    return ConfigResult::Ok;
}

void PrintUsage(const char *prog)
{
    Config def;
    std::cout << "Usage: " << prog << " [proxy.conf] [optiuni]\n"
              << "  --port N              portul de ascultare (implicit " << def.listen_port << ")\n"
              << "  --workers N           numarul de thread-uri worker, " << limits::kMinWorkers << "-"
              << limits::kMaxWorkers << " (implicit " << def.workers << ")\n"
              << "  --upstream host:port  trimite tot traficul prin alt proxy HTTP\n"
              << "  --no-upstream         dezactiveaza upstream-ul din proxy.conf\n"
              << "  --help                afiseaza acest mesaj\n"
              << "Fara fisier se folosesc: listen_addr=" << def.listen_addr
              << ", log_file=" << def.log_file << ", upstream dezactivat\n";
}

void PrintConfig(const Config &cfg)
{
    std::cout << "Proxy pornit pe " << cfg.listen_addr << ":" << cfg.listen_port
              << ", workers=" << cfg.workers << ", upstream=";
    if(cfg.upstream_enabled)
        std::cout << "activ (" << cfg.upstream_host << ":" << cfg.upstream_port << ")";
    else
        std::cout << "dezactivat";
    std::cout << ", log=" << cfg.log_file << std::endl;

    // warning daca nu ascultam doar local
    if(cfg.listen_addr != "127.0.0.1")
        std::cerr << "warning: proxy-ul asculta pe " << cfg.listen_addr
                  << " si poate fi folosit din afara masinii\n";
}
