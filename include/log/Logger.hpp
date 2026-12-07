#ifndef LOGGER_HPP
#define LOGGER_HPP

#include <pthread.h>
#include <string>

// un singur fisier de log pentru toti workerii
// formatul liniilor se schimba doar aici
class Logger
{
private:
    int _fd = -1;
    pthread_mutex_t _mutex = PTHREAD_MUTEX_INITIALIZER;

    void WriteLine(const std::string &line);

public:
    Logger() = default;
    ~Logger();
    Logger(const Logger &) = delete;
    Logger &operator=(const Logger &) = delete;

    // deschide in mod append (CF12.3)
    bool Open(const std::string &path);
    void Close();

    // "2026-10-08 14:32:11 GET example.com /index.html 200 43ms"
    // fara body, cookieuri sau altele
    void LogRequest(const std::string &method, const std::string &host,
                    const std::string &path, int status, long duration_ms);

    // "2026-10-08 14:32:15 ERR connect example.com:80 timeout"
    void LogError(const std::string &message);
};

#endif
