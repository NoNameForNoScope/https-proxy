#include "intercept/InterceptQueue.hpp"

#include <algorithm>
#include <utility>

InterceptItem::~InterceptItem()
{
    pthread_cond_destroy(&cv);
    pthread_mutex_destroy(&mutex);
}

InterceptQueue::~InterceptQueue()
{
    CancelAll();
    pthread_mutex_destroy(&_mutex);
}

std::shared_ptr<InterceptItem> InterceptQueue::FindItem(uint64_t id)
{
    pthread_mutex_lock(&_mutex);
    std::shared_ptr<InterceptItem> found;
    for(const auto &it : _pending)
    {
        if(it->id == id)
        {
            found = it;
            break;
        }
    }
    pthread_mutex_unlock(&_mutex);
    return found;
}

void InterceptQueue::RemoveItem(uint64_t id)
{
    pthread_mutex_lock(&_mutex);
    _pending.erase(std::remove_if(_pending.begin(), _pending.end(),
                                  [id](const std::shared_ptr<InterceptItem> &it)
                                  {
                                      return it->id == id;
                                  }),
                   _pending.end());
    pthread_mutex_unlock(&_mutex);
}

bool InterceptQueue::WaitForDecision(HTTPRequest &req)
{
    auto item = std::make_shared<InterceptItem>();

    pthread_mutex_lock(&_mutex);
    if(_stopping)
    {
        pthread_mutex_unlock(&_mutex);
        return false;
    }
    item->id = _next_id++;
    item->req = std::move(req);
    _pending.push_back(item);
    pthread_mutex_unlock(&_mutex);

    pthread_mutex_lock(&item->mutex);
    while(item->action == InterceptAction::Pending && !item->cancelled)
        pthread_cond_wait(&item->cv, &item->mutex);

    bool should_send = (!item->cancelled && item->action == InterceptAction::Send);
    if(should_send)
        req = std::move(item->req);
    pthread_mutex_unlock(&item->mutex);

    RemoveItem(item->id);
    return should_send;
}

std::vector<InterceptSummary> InterceptQueue::ListPending()
{
    std::vector<std::shared_ptr<InterceptItem>> snapshot;
    pthread_mutex_lock(&_mutex);
    snapshot.assign(_pending.begin(), _pending.end());
    pthread_mutex_unlock(&_mutex);

    std::vector<InterceptSummary> out;
    out.reserve(snapshot.size());
    for(const auto &item : snapshot)
    {
        pthread_mutex_lock(&item->mutex);
        if(!item->cancelled && item->action == InterceptAction::Pending)
        {
            InterceptSummary s;
            s.id = item->id;
            s.method = item->req.GetMethod();
            s.host = item->req.GetHost();
            s.port = item->req.GetPort();
            s.path = item->req.GetPath();
            s.body_bytes = item->req.GetBody().size();
            out.push_back(std::move(s));
        }
        pthread_mutex_unlock(&item->mutex);
    }
    return out;
}

bool InterceptQueue::GetRequestCopy(uint64_t id, HTTPRequest &out)
{
    auto item = FindItem(id);
    if(!item)
        return false;

    pthread_mutex_lock(&item->mutex);
    bool ok = (!item->cancelled && item->action == InterceptAction::Pending);
    if(ok)
        out = item->req;
    pthread_mutex_unlock(&item->mutex);
    return ok;
}

bool InterceptQueue::CommitAndSend(uint64_t id, HTTPRequest &&edited)
{
    auto item = FindItem(id);
    if(!item)
        return false;

    pthread_mutex_lock(&item->mutex);
    if(item->cancelled || item->action != InterceptAction::Pending)
    {
        pthread_mutex_unlock(&item->mutex);
        return false;
    }

    // pastram body-ul original in request-ul editat
    std::vector<uint8_t> orig_body = item->req.TakeBody();
    bool had_chunked_body = item->req.IsChunked() && !orig_body.empty();
    if(!orig_body.empty())
    {
        edited.SetBody(std::move(orig_body));
        if(had_chunked_body || edited.IsChunked())
            edited.RemoveHeader("Transfer-Encoding");
        edited.SetHeader("Content-Length", std::to_string(edited.GetBody().size()));
    }

    item->req = std::move(edited);
    item->action = InterceptAction::Send;
    pthread_cond_signal(&item->cv);
    pthread_mutex_unlock(&item->mutex);

    RemoveItem(id);
    return true;
}

bool InterceptQueue::SendAsIs(uint64_t id)
{
    auto item = FindItem(id);
    if(!item)
        return false;

    pthread_mutex_lock(&item->mutex);
    if(item->cancelled || item->action != InterceptAction::Pending)
    {
        pthread_mutex_unlock(&item->mutex);
        return false;
    }
    item->action = InterceptAction::Send;
    pthread_cond_signal(&item->cv);
    pthread_mutex_unlock(&item->mutex);

    RemoveItem(id);
    return true;
}

bool InterceptQueue::Drop(uint64_t id)
{
    auto item = FindItem(id);
    if(!item)
        return false;

    pthread_mutex_lock(&item->mutex);
    if(item->cancelled || item->action != InterceptAction::Pending)
    {
        pthread_mutex_unlock(&item->mutex);
        return false;
    }
    item->action = InterceptAction::Drop;
    pthread_cond_signal(&item->cv);
    pthread_mutex_unlock(&item->mutex);

    RemoveItem(id);
    return true;
}

void InterceptQueue::CancelAll()
{
    std::vector<std::shared_ptr<InterceptItem>> snapshot;
    pthread_mutex_lock(&_mutex);
    _stopping = true;
    snapshot.assign(_pending.begin(), _pending.end());
    _pending.clear();
    pthread_mutex_unlock(&_mutex);

    for(const auto &item : snapshot)
    {
        pthread_mutex_lock(&item->mutex);
        item->cancelled = true;
        pthread_cond_broadcast(&item->cv);
        pthread_mutex_unlock(&item->mutex);
    }
}
