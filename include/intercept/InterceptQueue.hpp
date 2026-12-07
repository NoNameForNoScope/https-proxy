#ifndef INTERCEPTQUEUE_HPP
#define INTERCEPTQUEUE_HPP

#include "core/HTTPRequest.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <pthread.h>
#include <string>
#include <vector>

enum class InterceptAction
{
    Pending,
    Send,
    Drop
};

struct InterceptSummary
{
    uint64_t id = 0;
    std::string method;
    std::string host;
    uint16_t port = 80;
    std::string path;
    size_t body_bytes = 0;
};

struct InterceptItem
{
    uint64_t id = 0;
    HTTPRequest req;
    InterceptAction action = InterceptAction::Pending;
    bool cancelled = false;
    pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv = PTHREAD_COND_INITIALIZER;

    ~InterceptItem();
};

// coada thread-safe pentru cererile retinute cand Intercept este ON
// workerii pun cererea si asteapta pe condition variable pana primesc Send sau Drop
class InterceptQueue
{
private:
    std::atomic<bool> _enabled{false};
    bool _stopping = false;
    uint64_t _next_id = 1;
    std::deque<std::shared_ptr<InterceptItem>> _pending;
    pthread_mutex_t _mutex = PTHREAD_MUTEX_INITIALIZER;

    std::shared_ptr<InterceptItem> FindItem(uint64_t id);
    void RemoveItem(uint64_t id);

public:
    InterceptQueue() = default;
    ~InterceptQueue();
    InterceptQueue(const InterceptQueue &) = delete;
    InterceptQueue &operator=(const InterceptQueue &) = delete;

    void SetEnabled(bool enabled) { _enabled.store(enabled); }
    bool IsEnabled() const { return _enabled.load(); }

    // apelata de worker: pune cererea in coada si asteapta true=Send sau false=Drop/stop
    bool WaitForDecision(HTTPRequest &req);

    // apelate de UI
    std::vector<InterceptSummary> ListPending();
    bool GetRequestCopy(uint64_t id, HTTPRequest &out);
    bool CommitAndSend(uint64_t id, HTTPRequest &&edited);
    bool SendAsIs(uint64_t id);
    bool Drop(uint64_t id);

    // seateaza 'cancelled' for all pending requests when proxy is closing
    void CancelAll();
};

#endif
