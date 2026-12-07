#ifndef SOCKETIO_HPP
#define SOCKETIO_HPP

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// rezultatul unei citiri de pe socket
enum class ReadStatus
{
    Ok,
    Closed,     // recv() a intors 0, celalalt capat a inchis
    Timeout,    // SO_RCVTIMEO a expirat (EAGAIN / EWOULDBLOCK)
    TooLarge,   // s-a depasit limita (431 / 413)
    BadFormat,  // chunked invalid => 400
    Error       // alta eroare de socket sau sink-ul a refuzat datele
};

// primeste body-ul bucata cu bucata (max 8 KB odata)
// intoarce false ca sa opreasca citirea
// sink-ul va trimite fiecare bucata direct la server
using BodySink = std::function<bool(const char *data, size_t len)>;

//fullwrite
bool SendAll(int fd, const char *data, size_t len);
bool SendAll(int fd, const std::string &data);
bool SendChunk(int fd, const char *data, size_t len);

// seteaza SO_RCVTIMEO si SO_SNDTIMEO pe un socket
bool SetSocketTimeouts(int fd, int seconds);

// rezolva hostul (hostname -> IP) si face connect()
int ConnectToTarget(const std::string &host, uint16_t port, int timeout_sec, bool &timed_out);

// componenta care citeste requesturile de pe socketul clientului
class RequestReader
{
private:
    int _fd;
    // octetii primiti dar nefolositi raman pentru body sau cererea urmatoare
    std::string _buffer;

    ReadStatus Fill();
    ReadStatus ReadLine(std::string &line, size_t max_len);

public:
    explicit RequestReader(int fd) : _fd(fd) {}

    // citeste pana la \r\n\r\n, pune request line + headerele in out_headers
    // TooLarge daca headerele trec de 16 KB
    ReadStatus ReadHeaders(std::string &out_headers);

    // exact length octeti dupa Content-Length, dati la sink in blocuri de 8 KB
    // memoria per conexiune ramane mica, oricat de mare e bodyul
    ReadStatus StreamBody(size_t length, const BodySink &sink);

    // chunk-uri pana la cel de dimensiune 0, datele decodate merg la sink
    ReadStatus StreamChunkedBody(size_t max_size, const BodySink &sink);

    // raspuns fara Content-Length si fara chunked => citim pana recv == 0
    ReadStatus StreamUntilClose(const BodySink &sink);

    // pentru Intercept ON
    // cererea e retinuta, deci bodyul se tine in out
    ReadStatus ReadBody(size_t length, std::vector<uint8_t> &out);
    ReadStatus ReadChunkedBody(size_t max_size, std::vector<uint8_t> &out);

    // true daca s-a primit ceva din cererea curenta
    bool HasPendingData() const { return !_buffer.empty(); }
};

#endif
