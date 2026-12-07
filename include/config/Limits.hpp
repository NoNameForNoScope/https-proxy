#ifndef LIMITS_HPP
#define LIMITS_HPP

#include <cstddef>

// valorile implicite si limite
// sunt fixe, nu se schimba din proxy.conf
namespace limits
{
    constexpr size_t kQueueSize = 64;                           // coada de conexiuni
    constexpr size_t kMaxHeaderSize = 16 * 1024;                // headere + request line => 431
    constexpr size_t kMaxBodySize = 50 * 1024 * 1024;           // body cerere => 413
    constexpr size_t kMaxRuleResponseSize = 5 * 1024 * 1024;    // raspuns pe care se aplica reguli
    constexpr int kConnectTimeoutSec = 10;                      // connect()
    constexpr int kIoTimeoutSec = 30;                           // recv() / send() => 408
    constexpr int kKeepAliveTimeoutSec = 15;                    // conexiune inactiva
    constexpr size_t kBlockSize = 8 * 1024;                     // blocul de transfer
    constexpr int kMinWorkers = 1;
    constexpr int kMaxWorkers = 64;
}

#endif
