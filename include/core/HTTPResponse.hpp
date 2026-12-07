#ifndef HTTPRESPONSE_HPP
#define HTTPRESPONSE_HPP

#include <cstddef>
#include <string>
#include <string_view>

struct ResponseMeta
{
    int status_code = 0;
    bool chunked = false;
    bool has_content_length = false;
    size_t content_length = 0;
};

// message pentru cod eroare
const char *ReasonPhrase(int status);

// raspuns construit de proxy: body text scurt + Content-Length + Connection: close
std::string BuildTextResponse(int status, const std::string &body);

// raspunsul de eroare, cu textul erorii in body
std::string BuildErrorResponse(int status, const std::string &detail = "");

// extrage codul de stare si lungimea bodyului din headerele raspunsului serverului
bool ParseResponseHeaders(std::string_view raw_headers, ResponseMeta &meta);

// raspunsurile la HEAD si codurile 1xx, 204, 304 nu au body
bool ResponseHasNoBody(std::string_view request_method, int status_code);

#endif
