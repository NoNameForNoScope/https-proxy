#include "core/HTTPResponse.hpp"

#include <cctype>
#include <cstdlib>

namespace
{
    bool EqualsIgnoreCase(std::string_view a, std::string_view b)
    {
        if(a.size() != b.size())
            return false;
        for(size_t i = 0; i < a.size(); i++)
            if(std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        return true;
    }

    std::string_view Trim(std::string_view s)
    {
        size_t start = s.find_first_not_of(" \t");
        if(start == std::string_view::npos)
            return {};
        size_t end = s.find_last_not_of(" \t");
        return s.substr(start, end - start + 1);
    }

    bool ContainsChunkedToken(std::string_view val)
    {
        size_t pos = 0;
        while(pos < val.size())
        {
            size_t comma = val.find(',', pos);
            std::string_view tok = Trim(val.substr(pos, comma - pos));
            if(EqualsIgnoreCase(tok, "chunked"))
                return true;
            if(comma == std::string_view::npos)
                break;
            pos = comma + 1;
        }
        return false;
    }
}

const char *ReasonPhrase(int status)
{
    switch(status)
    {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 408: return "Request Timeout";
        case 413: return "Content Too Large";
        case 431: return "Request Header Fields Too Large";
        case 501: return "Not Implemented";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        case 504: return "Gateway Timeout";
        case 505: return "HTTP Version Not Supported";
        default:  return "Unknown";
    }
}

std::string BuildTextResponse(int status, const std::string &body)
{
    std::string code = std::to_string(status);
    return "HTTP/1.1 " + code + " " + ReasonPhrase(status) + "\r\n"
           "Content-Type: text/plain; charset=utf-8\r\n"
           "Content-Length: " + std::to_string(body.size()) + "\r\n"
           "Connection: close\r\n"
           "\r\n" + body;
}

std::string BuildErrorResponse(int status, const std::string &detail)
{
    std::string body = std::to_string(status) + " " + ReasonPhrase(status);
    if(!detail.empty())
        body += ": " + detail;
    return BuildTextResponse(status, body + "\n");
}

bool ParseResponseHeaders(std::string_view raw_headers, ResponseMeta &meta)
{
    meta = ResponseMeta{};
    size_t pos = 0;
    auto next_line = [&](std::string_view &line) -> bool
    {
        if(pos >= raw_headers.size())
            return false;
        size_t eol = raw_headers.find('\n', pos);
        if(eol == std::string_view::npos)
            eol = raw_headers.size();
        line = raw_headers.substr(pos, eol - pos);
        pos = eol + 1;
        if(!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        return true;
    };

    std::string_view status_line;
    if(!next_line(status_line))
        return false;
    if(status_line.rfind("HTTP/", 0) != 0)
        return false;
    size_t sp1 = status_line.find(' ');
    if(sp1 == std::string_view::npos || sp1 + 4 > status_line.size())
        return false;
    std::string_view code_sv = status_line.substr(sp1 + 1, 3);
    for(char c : code_sv)
        if(c < '0' || c > '9')
            return false;
    if(sp1 + 4 < status_line.size() && status_line[sp1 + 4] != ' ')
        return false;
    meta.status_code = std::stoi(std::string(code_sv));

    std::string_view line;
    while(next_line(line))
    {
        if(line.empty())
            break;
        size_t colon = line.find(':');
        if(colon == std::string_view::npos || colon == 0)
            continue;
        std::string_view key = Trim(line.substr(0, colon));
        std::string_view val = Trim(line.substr(colon + 1));

        if(EqualsIgnoreCase(key, "Transfer-Encoding") && ContainsChunkedToken(val))
        {
            meta.chunked = true;
        }
        else if(EqualsIgnoreCase(key, "Content-Length") && !val.empty())
        {
            bool digits = true;
            for(char c : val)
                if(c < '0' || c > '9')
                    digits = false;
            if(digits)
            {
                char *end = nullptr;
                unsigned long long cl = std::strtoull(std::string(val).c_str(), &end, 10);
                if(end != nullptr && *end == '\0')
                {
                    meta.has_content_length = true;
                    meta.content_length = static_cast<size_t>(cl);
                }
            }
        }
    }
    if(meta.chunked)
        meta.has_content_length = false;
    return true;
}

bool ResponseHasNoBody(std::string_view request_method, int status_code)
{
    if(EqualsIgnoreCase(request_method, "HEAD"))
        return true;
    if(status_code >= 100 && status_code < 200)
        return true;
    return status_code == 204 || status_code == 304;
}
