#include "server/ClientHandler.hpp"
#include "core/HTTPRequest.hpp"
#include "core/HTTPResponse.hpp"
#include "forward/SocketIO.hpp"

#include <chrono>
#include <limits>
#include <unistd.h>

namespace
{
    struct ScopedFd
    {
        int fd = -1;
        ScopedFd() = default;
        explicit ScopedFd(int f) : fd(f) {}
        ~ScopedFd()
        {
            if(fd >= 0)
                close(fd);
        }
        ScopedFd(const ScopedFd &) = delete;
        ScopedFd &operator=(const ScopedFd &) = delete;
    };

    long ElapsedMs(std::chrono::steady_clock::time_point start)
    {
        auto diff = std::chrono::steady_clock::now() - start;
        return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(diff).count());
    }

    // trimite raspunsul de eroare si scrie linia in log
    void Reply(int fd, Logger &log, const HTTPRequest &req, int status, const std::string &detail,
               std::chrono::steady_clock::time_point start)
    {
        SendAll(fd, BuildErrorResponse(status, detail));
        log.LogRequest(req.GetMethod(), req.GetHost(), req.GetPath(), status, ElapsedMs(start));
    }

    void ReplyBodyReadError(int client_fd, Logger &log, const HTTPRequest &req, ReadStatus st,
                            std::chrono::steady_clock::time_point start)
    {
        if(st == ReadStatus::Timeout)
            Reply(client_fd, log, req, 408, "body incomplet dupa 30 s", start);
        else if(st == ReadStatus::TooLarge)
            Reply(client_fd, log, req, 413, "body-ul depaseste 50 MB", start);
        else if(st == ReadStatus::BadFormat)
            Reply(client_fd, log, req, 400, "chunked invalid", start);
    }
}

// fd-ul il inchide ThreadPool dupa ce functia se termina -> ThreadPool.hpp
void HandleClient(int client_fd, const Config &cfg, Logger &log, InterceptQueue &intercept)
{
    auto start = std::chrono::steady_clock::now();
    HTTPRequest req;

    // daca clientul nu mai trimite nimic 30 s, recv() se intoarce cu timeout
    if(!SetSocketTimeouts(client_fd, limits::kIoTimeoutSec))
        log.LogError("setsockopt timeout pe fd " + std::to_string(client_fd));

    RequestReader reader(client_fd);
    std::string raw_headers;
    ReadStatus st = reader.ReadHeaders(raw_headers);
    switch(st)
    {
        case ReadStatus::Ok:
            break;
        case ReadStatus::TooLarge:
            Reply(client_fd, log, req, 431, "header-ele depasesc 16 KB", start);
            return;
        case ReadStatus::Timeout:
            if(reader.HasPendingData())
                Reply(client_fd, log, req, 408, "cerere incompleta dupa 30 s", start);
            return;
        default:
            // clientul a inchis sau eroare de socket: nu avem cui sa raspundem
            return;
    }

    int err = req.ParseRequest(raw_headers);
    if(err != 0)
    {
        Reply(client_fd, log, req, err, "", start);
        return;
    }

    //daca Intercept este ON, retinem requestul pana la Send/Drop
    bool intercepted = intercept.IsEnabled();
    if(intercepted)
    {
        std::vector<uint8_t> body;
        if(req.IsChunked())
            st = reader.ReadChunkedBody(limits::kMaxBodySize, body);
        else if(req.GetContentLength() > 0)
            st = reader.ReadBody(req.GetContentLength(), body);
        else
            st = ReadStatus::Ok;

        if(st != ReadStatus::Ok)
        {
            ReplyBodyReadError(client_fd, log, req, st, start);
            return;
        }
        req.SetBody(std::move(body));

        if(!intercept.WaitForDecision(req))
        {
            Reply(client_fd, log, req, 403, "cerere oprita de utilizator (drop)", start);
            return;
        }

        // body-ul este decoded in memorie
        // normalizam Transfer-Encoding -> Content-Length
        if(req.IsChunked())
        {
            req.RemoveHeader("Transfer-Encoding");
            req.SetHeader("Content-Length", std::to_string(req.GetBody().size()));
        }
    }

    // conectarea la serverul destinatie sau la upstream proxy
    const std::string &target_host = cfg.upstream_enabled ? cfg.upstream_host : req.GetHost();
    uint16_t target_port = cfg.upstream_enabled ? cfg.upstream_port : req.GetPort();
    bool timed_out = false;
    ScopedFd server(ConnectToTarget(target_host, target_port, limits::kConnectTimeoutSec, timed_out));
    if(server.fd < 0)
    {
        log.LogError("connect " + target_host + ":" + std::to_string(target_port) +
                     (timed_out ? " timeout" : " failed"));
        Reply(client_fd, log, req, timed_out ? 504 : 502,
              target_host + ":" + std::to_string(target_port), start);
        return;
    }

    // trimiterea request lineului si a headerelor editate
    if(!SendAll(server.fd, req.BuildForwardHeaders(cfg.upstream_enabled)))
    {
        log.LogError("send headers " + target_host + ":" + std::to_string(target_port));
        Reply(client_fd, log, req, 502, "eroare la trimiterea cererii catre server", start);
        return;
    }

    // trimiterea bodyului
    if(intercepted)
    {
        const auto &body = req.GetBody();
        if(!body.empty() &&
           !SendAll(server.fd, reinterpret_cast<const char *>(body.data()), body.size()))
        {
            log.LogError("send body " + target_host + ":" + std::to_string(target_port));
            Reply(client_fd, log, req, 502, "eroare la trimiterea body-ului catre server", start);
            return;
        }
    }
    else
    {
        if(req.IsChunked())
        {
            BodySink send_chunk = [&server](const char *data, size_t len)
            {
                return SendChunk(server.fd, data, len);
            };
            st = reader.StreamChunkedBody(limits::kMaxBodySize, send_chunk);
            if(st == ReadStatus::Ok && !SendAll(server.fd, "0\r\n\r\n", 5))
                st = ReadStatus::Error;
        }
        else if(req.GetContentLength() > 0)
        {
            BodySink send_body = [&server](const char *data, size_t len)
            {
                return SendAll(server.fd, data, len);
            };
            st = reader.StreamBody(req.GetContentLength(), send_body);
        }
        else
        {
            st = ReadStatus::Ok;
        }

        if(st != ReadStatus::Ok)
        {
            if(st == ReadStatus::Error)
                Reply(client_fd, log, req, 502, "eroare la trimiterea body-ului catre server", start);
            else
                ReplyBodyReadError(client_fd, log, req, st, start);
            return;
        }
    }

    // citirea responsului de la server si forwardingul catre client
    RequestReader resp_reader(server.fd);
    std::string resp_headers;
    ReadStatus rst = resp_reader.ReadHeaders(resp_headers);
    if(rst != ReadStatus::Ok)
    {
        int code = (rst == ReadStatus::Timeout) ? 504 : 502;
        log.LogError("recv response headers " + target_host + ":" + std::to_string(target_port));
        Reply(client_fd, log, req, code, "eroare sau timeout la raspunsul serverului", start);
        return;
    }

    ResponseMeta meta;
    if(!ParseResponseHeaders(resp_headers, meta))
    {
        log.LogError("invalid response status line " + target_host + ":" + std::to_string(target_port));
        Reply(client_fd, log, req, 502, "status line invalid de la server", start);
        return;
    }

    if(!SendAll(client_fd, resp_headers))
        return;

    if(!ResponseHasNoBody(req.GetMethod(), meta.status_code))
    {
        if(meta.chunked)
        {
            BodySink chunk_to_client = [client_fd](const char *data, size_t len)
            {
                return SendChunk(client_fd, data, len);
            };
            rst = resp_reader.StreamChunkedBody(std::numeric_limits<size_t>::max(), chunk_to_client);
            if(rst == ReadStatus::Ok && !SendAll(client_fd, "0\r\n\r\n", 5))
                rst = ReadStatus::Error;
        }
        else
        {
            BodySink to_client = [client_fd](const char *data, size_t len)
            {
                return SendAll(client_fd, data, len);
            };
            if(meta.has_content_length)
                rst = resp_reader.StreamBody(meta.content_length, to_client);
            else
                rst = resp_reader.StreamUntilClose(to_client);
        }

        if(rst != ReadStatus::Ok && rst != ReadStatus::Error)
            log.LogError("incomplete response body from " + target_host + ":" + std::to_string(target_port));
    }

    log.LogRequest(req.GetMethod(), req.GetHost(), req.GetPath(), meta.status_code, ElapsedMs(start));

    // TODO: keep-alive
    // momentan un request pe conexiune
    // se raspunde cu Connection: close
}