#include "pool/ThreadPool.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

ThreadPool::ThreadPool(int workers, size_t queue_capacity, Handler handler)
    : _worker_count(workers), _capacity(queue_capacity), _handler(std::move(handler))
{
}

ThreadPool::~ThreadPool()
{
    Shutdown();
    pthread_cond_destroy(&_not_empty);
    pthread_cond_destroy(&_conn_done);
    pthread_mutex_destroy(&_mutex);
}

bool ThreadPool::Start()
{
    // blocam SIGINT/SIGTERM in workeri, ca semnalul sa ajunga la threadul principal (signal(7))
    // threadurile noi mostenesc masca de semnale a celui care le creeaza
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &block, &old);

    bool ok = true;
    for(int i = 0; i < _worker_count; i++)
    {
        pthread_t tid;
        int err = pthread_create(&tid, nullptr, &ThreadPool::WorkerMain, this);
        if(err != 0)
        {
            // pthread_create nu seteaza errno, intoarce codul de eroare
            fprintf(stderr, "pthread_create worker %d: %s\n", i, strerror(err));
            ok = false;
            break;
        }
        _threads.push_back(tid);
    }

    // threadul principal primeste din nou semnalele
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    return ok;
}

bool ThreadPool::TrySubmit(int fd)
{
    pthread_mutex_lock(&_mutex);
    if(_stopping || _queue.size() >= _capacity)
    {
        pthread_mutex_unlock(&_mutex);
        return false;
    }
    _queue.push_back(fd);
    // trezim un singur worker, e un singur fd nou
    pthread_cond_signal(&_not_empty);
    pthread_mutex_unlock(&_mutex);
    return true;
}

void ThreadPool::Shutdown(int grace_sec)
{
    pthread_mutex_lock(&_mutex);
    _stopping = true;
    // trezim toti workerii ca sa vada _stopping
    pthread_cond_broadcast(&_not_empty);

    // asteptam cel mult grace_sec secunde sa se termine conexiunile in curs
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += grace_sec;
    while(!_active.empty())
    {
        // while + verificare: si aici pot exista spurious wakeups
        if(pthread_cond_timedwait(&_conn_done, &_mutex, &deadline) == ETIMEDOUT)
            break;
    }
    // dupa termen: shutdown() pe socket face ca recv()/send() din worker faca return imediat
    // fd-ul ramane deschis pana il inchide workerul
    for(int fd : _active)
        shutdown(fd, SHUT_RDWR);
    pthread_mutex_unlock(&_mutex);

    for(pthread_t tid : _threads)
        pthread_join(tid, nullptr);
    _threads.clear();

    // conexiunile care n-au apucat sa fie preluate se inchid
    pthread_mutex_lock(&_mutex);
    for(int fd : _queue)
        close(fd);
    _queue.clear();
    pthread_mutex_unlock(&_mutex);
}

void *ThreadPool::WorkerMain(void *arg)
{
    static_cast<ThreadPool *>(arg)->WorkerLoop();
    return nullptr;
}

void ThreadPool::WorkerLoop()
{
    while(true)
    {
        pthread_mutex_lock(&_mutex);
        while(_queue.empty() && !_stopping)
            pthread_cond_wait(&_not_empty, &_mutex);

        if(_stopping)
        {
            pthread_mutex_unlock(&_mutex);
            return;
        }

        int fd = _queue.front();
        _queue.pop_front();
        _active.push_back(fd);
        pthread_mutex_unlock(&_mutex);

        // conexiunea se serveste fara mutex, ca ceilalti workeri sa poata lua din coada
        _handler(fd);

        // scoatem fd-ul din lista si il inchidem sub mutex
        // ca Shutdown sa nu il vada inchis pe jumatate
        pthread_mutex_lock(&_mutex);
        _active.erase(std::find(_active.begin(), _active.end(), fd));
        close(fd);
        pthread_cond_signal(&_conn_done);
        pthread_mutex_unlock(&_mutex);
    }
}
