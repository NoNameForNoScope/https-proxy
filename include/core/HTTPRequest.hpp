#ifndef HTTPREQUEST_HPP
#define HTTPREQUEST_HPP

#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <cstdint>


class HTTPRequest
{
private:
    std::string _method;
    std::string _uri;
    std::string _version;
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<uint8_t> body;

    // targetul cererii, extrasa din uri sau din Host
    std::string _host;
    uint16_t _port = 80;
    std::string _path;
    bool _absolute_form = false;

    size_t _content_length = 0;
    bool _chunked = false;

    int ParseRequestLine(std::string_view line);
    int ParseTarget();
    int ParseBodyLength();

public:
    // cu string_view nu se mai copiaza header-ele, doar ne uitam in buffer
    int ParseRequest(std::string_view raw_request);
    void PrintRequest() const;

    //getters
    std::string GetMethod() const { return _method; }
    std::string GetUri() const { return _uri; }
    std::string GetVersion() const { return _version; }
    std::string GetHost() const { return _host; }
    uint16_t GetPort() const { return _port; }
    std::string GetPath() const { return _path; }
    bool IsAbsoluteForm() const { return _absolute_form; }
    size_t GetContentLength() const { return _content_length; }
    bool IsChunked() const { return _chunked; }
    const std::vector<std::pair<std::string, std::string>>& GetHeaders() const { return headers; }
    const std::vector<uint8_t>& GetBody() const { return body; }


    //cand accesam headers[key]
    //daca in headers exista intrarea key, returneaza value
    //dar daca in headers NU exista intrarea key, se va crea o intrare a carei valoare va fi ""
    //de aceea cautam printr-un iterator mai intai, ca sa nu modificam headers
    
    std::string GetHeaderValue(std::string_view key) const;
    bool HasHeader(std::string_view key) const;
    size_t CountHeader(std::string_view key) const;

    
    // body-ul il citeste RequestReader de pe socket, dupa ParseRequest
    void SetBody(std::vector<uint8_t> &&new_body) { body = std::move(new_body); }
    std::vector<uint8_t> TakeBody() { return std::move(body); }

    // editare headere inainte de trimitere
    void SetHeader(std::string_view key, std::string_view value);
    void AddHeader(std::string_view key, std::string_view value);
    bool RemoveHeader(std::string_view key);

    // serializare pentru editor (nano momentan) si pentru trimiterea spre server
    std::string SerializeHeadersForEdit() const;
    std::string BuildForwardHeaders(bool upstream_enabled) const;
};


#endif
