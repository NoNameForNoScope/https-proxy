#ifndef CONFIG_HPP
#define CONFIG_HPP

#include "config/Limits.hpp"
#include <cstdint>
#include <string>

// setarile care se pot schimba fara recompilare
struct Config
{
    std::string listen_addr = "127.0.0.1";
    uint16_t listen_port = 8080;
    int workers = 8;
    bool upstream_enabled = false;
    std::string upstream_host = "127.0.0.1";
    uint16_t upstream_port = 8081;
    std::string log_file = "proxy.log";
};

enum class ConfigResult
{
    Ok,
    Help,
    Error
};

// citeste proxy.conf, apoi aplica argumentele din CLI
ConfigResult LoadConfig(int argc, char *argv[], Config &cfg);

// lista optiunilor si valorile implicite
void PrintUsage(const char *prog);

// adresa, portul, workerii si starea upstream-ului
void PrintConfig(const Config &cfg);

#endif
