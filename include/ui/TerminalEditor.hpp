#ifndef TERMINALEDITOR_HPP
#define TERMINALEDITOR_HPP

#include "intercept/InterceptQueue.hpp"

#include <pthread.h>
#include <string>

// thread separat pentru interactive CLI
// momentan bash
// help, list, send, drop, show, edit
// TODO: mini GUI, at least open /bin/bash unde apare totul live, cum este watch in bash
// sau daca nu deschidem cu vim

class TerminalEditor
{
private:
    InterceptQueue &_queue;
    pthread_t _thread{};
    bool _started = false;
    int _stop_pipe[2]{-1, -1};

    static void *ThreadMain(void *arg);
    void RunLoop();
    void HandleCommand(const std::string &line);
    void EditInNano(uint64_t id);
    void PrintHelp() const;

public:
    explicit TerminalEditor(InterceptQueue &queue) : _queue(queue) {}
    ~TerminalEditor();
    TerminalEditor(const TerminalEditor &) = delete;
    TerminalEditor &operator=(const TerminalEditor &) = delete;

    bool Start();
    void Stop();
};

#endif
