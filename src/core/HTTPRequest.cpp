#include "core/HTTPRequest.hpp"
#include "config/Limits.hpp"
#include <cctype>
#include <algorithm>

namespace
{
    // comparatie fara majuscule, numele de header sunt case-insensitive
    bool EqualsIgnoreCase(std::string_view a, std::string_view b)
    {
        if(a.size() != b.size())
            return false;
        for(size_t i = 0; i < a.size(); i++)
            if(std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        return true;
    }

    // scoate spatiile si tab-urile de la capete
    std::string_view Trim(std::string_view s)
    {
        size_t start = s.find_first_not_of(" \t");
        if(start == std::string_view::npos)
            return {};     //linia contine doar spatii
        size_t end = s.find_last_not_of(" \t");
        return s.substr(start, end - start + 1);
    }

    bool IsDigits(std::string_view s)
    {
        if(s.empty())
            return false;
        for(char c : s)
            if(c < '0' || c > '9')
                return false;
        return true;
    }
}


int HTTPRequest::ParseRequest(std::string_view raw_request)
{
    // resetam tot, ca acelasi obiect sa poata fi refolosit pe keep-alive
    *this = HTTPRequest();

    size_t pos = 0;
    // citeste o linie din raw_request, fara \n si fara \r
    auto next_line = [&](std::string_view &line) -> bool
    {
        if(pos >= raw_request.size())
            return false;
        size_t eol = raw_request.find('\n', pos);
        if(eol == std::string_view::npos)
            eol = raw_request.size();
        line = raw_request.substr(pos, eol - pos);
        pos = eol + 1;
        //getline scoate \n, trebuie sa tratam noi \r
        if(!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        return true;
    };

    std::string_view line;

    //citim request line
    if(!next_line(line))
        return 400;
    int err = ParseRequestLine(line);
    if(err != 0)
        return err;

    //citim headerele
    
    while(next_line(line))
    {
        //rand gol => final de header
        if(line.empty())
            break;

        // linie care incepe cu spatiu e respinsa cu 400
        if(line.front() == ' ' || line.front() == '\t')
            return 400;

        //extragem cheie valoare din linie dupa ':'
        size_t delim_pos = line.find(':');
        
        if(delim_pos == std::string_view::npos || delim_pos == 0)
            return 400;

        std::string_view key = line.substr(0, delim_pos);
        
        // nu e voie spatiu intre nume si ':'
        if(key.back() == ' ' || key.back() == '\t')
            return 400;

        //dupa ':' apare ' ' sau '\t', le taiem si de la final
        std::string_view value = Trim(line.substr(delim_pos + 1));

        // pastram numele exact cum a venit, comparatia se face case-insensitive la cautare
        headers.emplace_back(std::string(key), std::string(value));
    
    }

    err = ParseTarget();
    if(err != 0)
        return err;

    return ParseBodyLength();
}

int HTTPRequest::ParseRequestLine(std::string_view line)
{
    // trebuie fix trei parti valide
    size_t sp1 = line.find(' ');
    if(sp1 == std::string_view::npos)
        return 400;
    size_t sp2 = line.find(' ', sp1 + 1);
    if(sp2 == std::string_view::npos)
        return 400;
    if(line.find(' ', sp2 + 1) != std::string_view::npos)
        return 400;

    _method = std::string(line.substr(0, sp1));
    _uri = std::string(line.substr(sp1 + 1, sp2 - sp1 - 1));
    _version = std::string(line.substr(sp2 + 1));
    if(_method.empty() || _uri.empty() || _version.empty())
        return 400;

    // metoda e case-sensitive ("get" != "GET")
    static const char *kMethods[] = {"GET", "HEAD", "POST", "PUT", "DELETE", "OPTIONS"};
    bool known = false;
    for(const char *m : kMethods)
        if(_method == m)
            known = true;

    // doar HTTP/1.0 si HTTP/1.1, altfel 505
    if(_version != "HTTP/1.0" && _version != "HTTP/1.1")
        return _version.rfind("HTTP/", 0) == 0 ? 505 : 400;

    return 0;
}

int HTTPRequest::ParseTarget()
{
    std::string_view uri = _uri;
    std::string host_val;
    std::string_view authority;

    // forma absoluta: http://HOST[:PORT]/PATH asa trimite browserul la proxy
    if(uri.size() >= 7 && EqualsIgnoreCase(uri.substr(0, 7), "http://"))
    {
        _absolute_form = true;
        uri.remove_prefix(7);
        size_t path_start = uri.find_first_of("/?");
        authority = uri.substr(0, path_start);
        if(path_start == std::string_view::npos)
            _path = "/";
        else if(uri[path_start] == '?')
            _path = "/" + std::string(uri.substr(path_start));
        else
            _path = std::string(uri.substr(path_start));
    }
    // forma origin: /PATH, host-ul se ia din header-ul Host
    else if(uri.front() == '/' || (uri == "*" && _method == "OPTIONS"))
    {
        _path = _uri;
        // un singur Host, altfel 400
        if(CountHeader("Host") != 1)
            return 400;
        host_val = GetHeaderValue("Host");
        authority = Trim(host_val);
    }
    else                // https, ftp, etc nu sunt tratate
        return 400;

    // la HTTP/1.1 header-ul Host e obligatoriu
    if(_version == "HTTP/1.1" && !HasHeader("Host"))
        return 400;
    if(CountHeader("Host") > 1)
        return 400;

    // separam host si port
    // port implicit 80
    size_t colon = authority.rfind(':');
    std::string_view host = authority.substr(0, colon);
    if(colon != std::string_view::npos)
    {
        std::string_view port = authority.substr(colon + 1);
        if(!port.empty())
        {
            if(!IsDigits(port) || port.size() > 5)
                return 400;
            unsigned long p = std::stoul(std::string(port));
            if(p == 0 || p > 65535)
                return 400;
            _port = static_cast<uint16_t>(p);
        }
    }
    // edge case: user:parola@host NOT GOOD
    if(host.empty() || host.find('@') != std::string_view::npos)
        return 400;

    // hostname-ul nu tine cont de majuscule, il tinem cu litere mici
    _host = std::string(host);
    // real proxies lowercase the key

    // lowercase lambda function from stackoverflow
    transform(_host.begin(), _host.end(), _host.begin(),
        [](unsigned char c){ return std::tolower(c); });

    return 0;
}

int HTTPRequest::ParseBodyLength()
{
    bool has_te = HasHeader("Transfer-Encoding");
    bool has_cl = HasHeader("Content-Length");

    // ambele => 400, posibil request smuggling
    if(has_te && has_cl)
        return 400;

    if(has_te)
    {
        // acceptam doar "chunked" ca ultima codare, restul => 501
        std::string te = GetHeaderValue("Transfer-Encoding");
        transform(te.begin(), te.end(), te.begin(),
            [](unsigned char c){ return std::tolower(c); });
        if(CountHeader("Transfer-Encoding") != 1 || Trim(te) != "chunked")
            return 501;
        _chunked = true;
        return 0;
    }

    if(has_cl)
    {
        // mai multe Content-Length diferite => 400
        std::string first;
        for(const auto &pair : headers)
        {
            if(!EqualsIgnoreCase(pair.first, "Content-Length"))
                continue;
            // doar cifre, fara semn sau spatii
            if(!IsDigits(pair.second))
                return 400;
            if(!first.empty() && first != pair.second)
                return 400;
            first = pair.second;
        }

        // verificare limita
        std::string_view digits = first;
        digits.remove_prefix(std::min(digits.find_first_not_of('0'), digits.size()));
        if(digits.size() > 9)
            return 413;
        _content_length = digits.empty() ? 0 : std::stoul(std::string(digits));
        
        if(_content_length > limits::kMaxBodySize)
            return 413;
    }

    //fara Transfer-Encoding sau Content-Length cererea nu are body
    return 0;
}

std::string HTTPRequest::GetHeaderValue(std::string_view key) const
{
    for(const auto &pair : headers)
        if(EqualsIgnoreCase(pair.first, key))
            return pair.second;
    return "";
}

bool HTTPRequest::HasHeader(std::string_view key) const
{
    return CountHeader(key) > 0;
}

size_t HTTPRequest::CountHeader(std::string_view key) const
{
    size_t count = 0;
    for(const auto &pair : headers)
        if(EqualsIgnoreCase(pair.first, key))
            count++;
    return count;
}

void HTTPRequest::SetHeader(std::string_view key, std::string_view value)
{
    bool updated = false;
    auto it = headers.begin();
    while(it != headers.end())
    {
        if(EqualsIgnoreCase(it->first, key))
        {
            if(!updated)
            {
                it->second = std::string(value);
                updated = true;
                ++it;
            }
            else
            {
                it = headers.erase(it);
            }
        }
        else
        {
            ++it;
        }
    }
    if(!updated)
        headers.emplace_back(std::string(key), std::string(value));
}

void HTTPRequest::AddHeader(std::string_view key, std::string_view value)
{
    headers.emplace_back(std::string(key), std::string(value));
}

bool HTTPRequest::RemoveHeader(std::string_view key)
{
    auto old_size = headers.size();
    headers.erase(std::remove_if(headers.begin(), headers.end(),
                                 [key](const std::pair<std::string, std::string> &h)
                                 {
                                     return EqualsIgnoreCase(h.first, key);
                                 }),
                  headers.end());
    return headers.size() != old_size;
}

std::string HTTPRequest::SerializeHeadersForEdit() const
{
    std::string out = _method + " " + _uri + " " + _version + "\n";
    for(const auto &pair : headers)
        out += pair.first + ": " + pair.second + "\n";
    return out;
}

std::string HTTPRequest::BuildForwardHeaders(bool upstream_enabled) const
{
    std::string target;
    if(upstream_enabled)
    {
        if(_absolute_form)
            target = _uri;
        else
        {
            target = "http://" + _host;
            if(_port != 80)
                target += ":" + std::to_string(_port);
            target += _path;
        }
    }
    else
    {
        target = _path.empty() ? "/" : _path;
    }

    // luam headerele declarate in plus in Connection
    std::vector<std::string_view> extra_hop;
    for(const auto &pair : headers)
    {
        if(!EqualsIgnoreCase(pair.first, "Connection"))
            continue;
        std::string_view val = pair.second;
        size_t pos = 0;
        while(pos < val.size())
        {
            size_t comma = val.find(',', pos);
            std::string_view tok = Trim(val.substr(pos, comma - pos));
            if(!tok.empty())
                extra_hop.push_back(tok);
            if(comma == std::string_view::npos)
                break;
            pos = comma + 1;
        }
    }

    auto is_hop_by_hop = [&extra_hop](std::string_view name)
    {
        static const char *const kFixedHop[] = {
            "Connection", "Keep-Alive", "Proxy-Connection",
            "TE", "Trailer", "Upgrade",
            "Proxy-Authenticate", "Proxy-Authorization"
        };
        for(const char *h : kFixedHop)
            if(EqualsIgnoreCase(name, h))
                return true;
        for(std::string_view h : extra_hop)
            if(EqualsIgnoreCase(name, h))
                return true;
        return false;
    };

    std::string out = _method + " " + target + " " + _version + "\r\n";
    bool has_host = false;
    for(const auto &pair : headers)
    {
        if(is_hop_by_hop(pair.first))
            continue;
        if(EqualsIgnoreCase(pair.first, "Host"))
            has_host = true;
        out += pair.first + ": " + pair.second + "\r\n";
    }
    if(!has_host && !_host.empty())
    {
        out += "Host: " + _host;
        if(_port != 80)
            out += ":" + std::to_string(_port);
        out += "\r\n";
    }
    out += "Connection: close\r\n\r\n";
    return out;
}

void HTTPRequest::PrintRequest() const
{
    std::cout << _method << " " << _uri << " " << _version << "\r\n";
    for(const auto& pair : headers)
        std::cout << pair.first << ": " << pair.second << "\r\n";
    
    std::cout << "\r\n";
    if(!body.empty())
        std::cout << "[body: " << body.size() << " bytes]\r\n";
}
