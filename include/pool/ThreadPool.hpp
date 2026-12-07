#ifndef THREADPOOL_HPP
#define THREADPOOL_HPP

#include <deque>
#include <functional>
#include <pthread.h>
#include <vector>

// coada de conexiuni + numar fix de workeri
// primeste fd-uri si apeleaza client handlerul
class ThreadPool
{
public:
    // handlerul primeste fd-ul clientului
    // poolul il inchide dupa ce handlerul se termina
    // asa stim mereu ce fd-uri sunt inca deschise ca sa le inchidem dupa grace_sec = 5 seconds
    using Handler = std::function<void(int)>;

    ThreadPool(int workers, size_t queue_capacity, Handler handler);
    ~ThreadPool();
    ThreadPool(const ThreadPool &) = delete;
    ThreadPool &operator=(const ThreadPool &) = delete;

    // workerii se creeaza o singura data la pornire
    bool Start();

    // false daca coada e plina (sau pool-ul se opreste)
    bool TrySubmit(int fd);

    // workerii au cel mult grace_sec(graceful termination) secunde sa rezolve requestul,
    // apoi conexiunile lor se inchid fortat; fd-urile ramase in coada se inchid
    // pthread_join pe toti workerii
    void Shutdown(int grace_sec = 5);

private:
    static void *WorkerMain(void *arg);
    void WorkerLoop();

    int _worker_count;
    size_t _capacity;
    Handler _handler;

    std::deque<int> _queue;
    std::vector<int> _active;   // fd-urile provided acum de workeri
    std::vector<pthread_t> _threads;
    bool _stopping = false;

    // coada se acceseaza doar sub mutex, workerii dorm pe condition variable
    pthread_mutex_t _mutex = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t _not_empty = PTHREAD_COND_INITIALIZER;
    // semnalat cand un worker termina o conexiune (folosit la oprire)
    pthread_cond_t _conn_done = PTHREAD_COND_INITIALIZER;
};

#endif
