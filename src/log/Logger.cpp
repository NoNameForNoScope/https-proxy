#include "log/Logger.hpp"

#include <cerrno>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <unistd.h>

namespace
{
    // "2026-10-08 14:32:11", localtime_r e varianta thread-safe a lui localtime
    std::string Timestamp()
    {
        time_t now = time(nullptr);
        struct tm tm_now;
        localtime_r(&now, &tm_now);
        char buf[32];
        strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_now);
        return buf;
    }
}

Logger::~Logger()
{
    Close();
}

bool Logger::Open(const std::string &path)
{
    _fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
    if(_fd < 0)
    {
        perror(("open " + path).c_str());
        return false;
    }
    return true;
}

void Logger::Close()
{
    pthread_mutex_lock(&_mutex);
    if(_fd >= 0)
        close(_fd);
    _fd = -1;
    pthread_mutex_unlock(&_mutex);
}

void Logger::WriteLine(const std::string &line)
{
    std::string full = Timestamp() + " " + line + "\n";

    // blocam mutex a.i. un singur thread sa scrie la un moment dat in fisier
    pthread_mutex_lock(&_mutex);
    if(_fd >= 0)
    {
        size_t written = 0;
        while(written < full.size())
        {
            ssize_t n = write(_fd, full.data() + written, full.size() - written);
            if(n < 0 && errno == EINTR)
                continue;
            if(n <= 0)
                break;
            written += static_cast<size_t>(n);
        }
    }
    pthread_mutex_unlock(&_mutex);
}

void Logger::LogRequest(const std::string &method, const std::string &host,
                        const std::string &path, int status, long duration_ms)
{
    // requesturile invalide pot sa nu aiba HOST/PATH, punem "-" ca linia din loggerfile sa aiba mereu 6 campuri
    WriteLine((method.empty() ? "-" : method) + " " + (host.empty() ? "-" : host) + " " +
              (path.empty() ? "-" : path) + " " + std::to_string(status) + " " +
              std::to_string(duration_ms) + "ms");
}

void Logger::LogError(const std::string &message)
{
    WriteLine("ERR " + message);
}
