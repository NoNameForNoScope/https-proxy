#ifndef CLIENTHANDLER_HPP
#define CLIENTHANDLER_HPP

#include "config/Config.hpp"
#include "intercept/InterceptQueue.hpp"
#include "log/Logger.hpp"

// ce face un worker cu o conexiune: citeste requestul, il parseaza, EVENTUAL il intercepteaza,
// trimite la server/upstream, retransmite responsul, scrie in logger
// NU inchide client_fd, il inchide ThreadPool dupa ce functia se termina
void HandleClient(int client_fd, const Config &cfg, Logger &log, InterceptQueue &intercept);

#endif
