#include "forward/SocketIO.hpp"
#include "config/Limits.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

bool SendAll(int fd, const char *data, size_t len)
{
    size_t sent = 0;
    while(sent < len)
    {
        // MSG_NOSIGNAL: daca clientul a inchis primim EPIPE, nu SIGPIPE care ar opri procesul
        ssize_t n = send(fd, data + sent, len - sent, MSG_NOSIGNAL);
        if(n < 0 && errno == EINTR)
            continue;
        if(n <= 0)
            return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool SendAll(int fd, const std::string &data)
{
    return SendAll(fd, data.data(), data.size());
}

bool SendChunk(int fd, const char *data, size_t len)
{
    char hdr[32];
    int n = std::snprintf(hdr, sizeof(hdr), "%zx\r\n", len);
    if(n <= 0)
        return false;
    if(!SendAll(fd, hdr, static_cast<size_t>(n)))
        return false;
    if(len > 0 && !SendAll(fd, data, len))
        return false;
    return SendAll(fd, "\r\n", 2);
}

bool SetSocketTimeouts(int fd, int seconds)
{
    struct timeval tv;
    tv.tv_sec = seconds;
    tv.tv_usec = 0;
    // dupa timeout recv()/send() intorc -1 cu errno EAGAIN sau EWOULDBLOCK (socket(7))
    return setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0 &&
           setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0;
}

int ConnectToTarget(const std::string &host, uint16_t port, int timeout_sec, bool &timed_out)
{
    timed_out = false;
    struct addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    std::string port_str = std::to_string(port);
    struct addrinfo *res = nullptr;
    if(getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res) != 0 || res == nullptr)
        return -1;

    int connected_fd = -1;
    for(struct addrinfo *rp = res; rp != nullptr; rp = rp->ai_next)
    {
        int fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if(fd < 0)
            continue;

        int flags = fcntl(fd, F_GETFL, 0);
        if(flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0)
        {
            close(fd);
            continue;
        }

        int rc = connect(fd, rp->ai_addr, rp->ai_addrlen);
        bool ok = (rc == 0);
        if(rc < 0 && errno == EINPROGRESS)
        {
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_sec);
            while(true)
            {
                auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now()).count();
                if(rem <= 0)
                {
                    timed_out = true;
                    break;
                }
                struct pollfd pfd;
                pfd.fd = fd;
                pfd.events = POLLOUT;
                pfd.revents = 0;
                int pr = poll(&pfd, 1, static_cast<int>(rem));
                if(pr < 0 && errno == EINTR)
                    continue;
                if(pr == 0)
                {
                    timed_out = true;
                    break;
                }
                if(pr > 0)
                {
                    int so_err = 0;
                    socklen_t slen = sizeof(so_err);
                    if(getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0)
                        ok = true;
                    else if(so_err == ETIMEDOUT)
                        timed_out = true;
                }
                break;
            }
        }
        else if(rc < 0 && errno == ETIMEDOUT)
        {
            timed_out = true;
        }

        if(ok && fcntl(fd, F_SETFL, flags) == 0)
        {
            SetSocketTimeouts(fd, limits::kIoTimeoutSec);
            connected_fd = fd;
            break;
        }
        close(fd);
        if(timed_out)
            break;
    }

    freeaddrinfo(res);
    return connected_fd;
}

ReadStatus RequestReader::Fill()
{
    char block[limits::kBlockSize];
    while(true)
    {
        ssize_t n = recv(_fd, block, sizeof(block), 0);
        if(n > 0)
        {
            _buffer.append(block, static_cast<size_t>(n));
            return ReadStatus::Ok;
        }
        // 0 = celalalt capat a inchis conexiunea
        if(n == 0)
            return ReadStatus::Closed;
        if(errno == EINTR)
            continue;
        if(errno == EAGAIN || errno == EWOULDBLOCK)
            return ReadStatus::Timeout;
        return ReadStatus::Error;
    }
}

ReadStatus RequestReader::ReadHeaders(std::string &out_headers)
{
    size_t scanned = 0;
    while(true)
    {
        // liniile goale dinaintea request lineului se ignora
        while(_buffer.compare(0, 2, "\r\n") == 0)
            _buffer.erase(0, 2);

        // cautam doar in partea noua, minus 3 octeti in caz ca \r\n\r\n e taiat intre doua recv()
        size_t from = scanned > 3 ? scanned - 3 : 0;
        size_t end = _buffer.find("\r\n\r\n", from);
        if(end != std::string::npos)
        {
            size_t header_len = end + 4;
            if(header_len > limits::kMaxHeaderSize)
                return ReadStatus::TooLarge;
            out_headers = _buffer.substr(0, header_len);
            // ce e dupa \r\n\r\n ramane in buffer pentru body
            _buffer.erase(0, header_len);
            return ReadStatus::Ok;
        }
        // peste kMaxHeaderSize fara sfarsit de headere
        if(_buffer.size() >= limits::kMaxHeaderSize)
            return ReadStatus::TooLarge;

        scanned = _buffer.size();
        ReadStatus st = Fill();
        if(st != ReadStatus::Ok)
            return st;
    }
}

ReadStatus RequestReader::StreamBody(size_t length, const BodySink &sink)
{
    size_t done = 0;
    while(done < length)
    {
        if(_buffer.empty())
        {
            ReadStatus st = Fill();
            if(st != ReadStatus::Ok)
                return st;
        }
        // cel mult un bloc de 8 KB odata, restul e inceputul requestului urmator
        size_t take = std::min({length - done, _buffer.size(), limits::kBlockSize});
        if(!sink(_buffer.data(), take))
            return ReadStatus::Error;
        _buffer.erase(0, take);
        done += take;
    }
    return ReadStatus::Ok;
}

ReadStatus RequestReader::ReadBody(size_t length, std::vector<uint8_t> &out)
{
    out.clear();
    out.reserve(length);
    return StreamBody(length, [&out](const char *data, size_t len)
    {
        out.insert(out.end(), data, data + len);
        return true;
    });
}

ReadStatus RequestReader::ReadLine(std::string &line, size_t max_len)
{
    while(true)
    {
        size_t eol = _buffer.find("\r\n");
        if(eol != std::string::npos)
        {
            if(eol > max_len)
                return ReadStatus::BadFormat;
            line = _buffer.substr(0, eol);
            _buffer.erase(0, eol + 2);
            return ReadStatus::Ok;
        }
        if(_buffer.size() > max_len)
            return ReadStatus::BadFormat;
        ReadStatus st = Fill();
        if(st != ReadStatus::Ok)
            return st;
    }
}

ReadStatus RequestReader::ReadChunkedBody(size_t max_size, std::vector<uint8_t> &out)
{
    out.clear();
    return StreamChunkedBody(max_size, [&out](const char *data, size_t len)
    {
        out.insert(out.end(), data, data + len);
        return true;
    });
}

ReadStatus RequestReader::StreamChunkedBody(size_t max_size, const BodySink &sink)
{
    // chunk = chunk-size [ chunk-ext ] CRLF chunk-data CRLF
    constexpr size_t kMaxLine = 1024;
    size_t total = 0;
    std::string line;
    while(true)
    {
        ReadStatus st = ReadLine(line, kMaxLine);
        if(st != ReadStatus::Ok)
            return st;

        // ignoram extensiile de dupa ';'
        size_t semi = line.find(';');
        if(semi != std::string::npos)
            line.erase(semi);
        while(!line.empty() && (line.back() == ' ' || line.back() == '\t'))
            line.pop_back();
        if(line.empty())
            return ReadStatus::BadFormat;

        // dimensiunea e in hexa
        size_t size = 0;
        for(char c : line)
        {
            int digit;
            if(c >= '0' && c <= '9')
                digit = c - '0';
            else if(c >= 'a' && c <= 'f')
                digit = c - 'a' + 10;
            else if(c >= 'A' && c <= 'F')
                digit = c - 'A' + 10;
            else
                return ReadStatus::BadFormat;
            if(size > (max_size - static_cast<size_t>(digit)) / 16)
                return ReadStatus::TooLarge;
            size = size * 16 + static_cast<size_t>(digit);
        }

        // ultimul chunk are dimensiunea 0, apoi vin trailerele pana la o linie goala
        if(size == 0)
        {
            size_t trailer_bytes = 0;
            while(true)
            {
                st = ReadLine(line, kMaxLine);
                if(st != ReadStatus::Ok)
                    return st;
                if(line.empty())
                    return ReadStatus::Ok;
                trailer_bytes += line.size();
                if(trailer_bytes > limits::kMaxHeaderSize)
                    return ReadStatus::TooLarge;
            }
        }

        // limita de 50 MB se aplica sumei chunk-urilor
        if(size > max_size - total)
            return ReadStatus::TooLarge;
        total += size;

        // datele chunk-ului merg mai departe in blocuri de 8 KB, nu asteptam tot chunkul
        st = StreamBody(size, sink);
        if(st != ReadStatus::Ok)
            return st;

        // dupa date trebuie sa vina CRLF
        while(_buffer.size() < 2)
        {
            st = Fill();
            if(st != ReadStatus::Ok)
                return st;
        }
        if(_buffer.compare(0, 2, "\r\n") != 0)
            return ReadStatus::BadFormat;
        _buffer.erase(0, 2);
    }
}

ReadStatus RequestReader::StreamUntilClose(const BodySink &sink)
{
    while(true)
    {
        while(!_buffer.empty())
        {
            size_t take = std::min(_buffer.size(), limits::kBlockSize);
            if(!sink(_buffer.data(), take))
                return ReadStatus::Error;
            _buffer.erase(0, take);
        }
        ReadStatus st = Fill();
        if(st == ReadStatus::Closed)
            return ReadStatus::Ok;
        if(st != ReadStatus::Ok)
            return st;
    }
}
