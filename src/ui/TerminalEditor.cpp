#include "ui/TerminalEditor.hpp"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <poll.h>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>




namespace
{
    bool WriteAllFd(int fd, const std::string &data)
    {
        size_t written = 0;
        while(written < data.size())
        {
            ssize_t n = write(fd, data.data() + written, data.size() - written);
            if(n < 0 && errno == EINTR)
                continue;
            if(n <= 0)
                return false;
            written += static_cast<size_t>(n);
        }
        return true;
    }

    bool ReadWholeFile(const char *path, std::string &out)
    {
        FILE *f = std::fopen(path, "rb");
        if(!f)
            return false;
        out.clear();
        char buf[4096];
        while(true)
        {
            size_t n = std::fread(buf, 1, sizeof(buf), f);
            if(n > 0)
                out.append(buf, n);
            if(n < sizeof(buf))
                break;
        }
        bool ok = !std::ferror(f);
        std::fclose(f);
        return ok;
    }
}

TerminalEditor::~TerminalEditor()
{
    Stop();
}

bool TerminalEditor::Start()
{
    if(pipe(_stop_pipe) != 0)
    {
        perror("pipe ui");
        return false;
    }

    // blocam SIGINT/SIGTERM in threadul UI, la fel ca in ThreadPool
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &block, &old);

    int err = pthread_create(&_thread, nullptr, &TerminalEditor::ThreadMain, this);
    pthread_sigmask(SIG_SETMASK, &old, nullptr);

    if(err != 0)
    {
        std::fprintf(stderr, "pthread_create ui: %s\n", std::strerror(err));
        close(_stop_pipe[0]);
        close(_stop_pipe[1]);
        _stop_pipe[0] = -1;
        _stop_pipe[1] = -1;
        return false;
    }

    _started = true;
    return true;
}

void TerminalEditor::Stop()
{
    if(_stop_pipe[1] >= 0)
    {
        char b = 1;
        ssize_t r = write(_stop_pipe[1], &b, 1);
        close(_stop_pipe[1]);
        _stop_pipe[1] = -1;
    }
    if(_started)
    {
        pthread_join(_thread, nullptr);
        _started = false;
    }
    if(_stop_pipe[0] >= 0)
    {
        close(_stop_pipe[0]);
        _stop_pipe[0] = -1;
    }
}

void *TerminalEditor::ThreadMain(void *arg)
{
    static_cast<TerminalEditor *>(arg)->RunLoop();
    return nullptr;
}

void TerminalEditor::PrintHelp() const
{
    std::cout << "Comenzi Intercept:\n"
              << "  on | off       - activeaza/dezactiveaza interceptarea\n"
              << "  list           - afiseaza cererile puse pe pauza\n"
              << "  show [id]      - afiseaza cererea din coada\n"
              << "  edit [id]      - deschide header-ele in nano; la inchidere trimite cererea\n"
              << "  send [id]      - trimite cererea nemodificata\n"
              << "  drop [id]      - anuleaza cererea\n"
              << "  help           - afiseaza aceasta lista\n"
              << std::flush;
}

void TerminalEditor::RunLoop()
{
    if(!isatty(STDIN_FILENO))
        return;

    PrintHelp();
    std::cout << "proxy> " << std::flush;

    while(true)
    {
        struct pollfd fds[2];
        fds[0].fd = STDIN_FILENO;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        fds[1].fd = _stop_pipe[0];
        fds[1].events = POLLIN;
        fds[1].revents = 0;

        int pr = poll(fds, 2, -1);
        if(pr < 0)
        {
            if(errno == EINTR)
                continue;
            break;
        }
        if(fds[1].revents & (POLLIN | POLLHUP | POLLERR))
            break;

        if(fds[0].revents & (POLLIN | POLLHUP))
        {
            std::string line;
            if(!std::getline(std::cin, line))
                break;
            HandleCommand(line);
            std::cout << "proxy> " << std::flush;
        }
    }
}

void TerminalEditor::HandleCommand(const std::string &line)
{
    std::istringstream iss(line);
    std::string cmd;
    if(!(iss >> cmd))
        return;

    if(cmd == "help" || cmd == "h" || cmd == "?")
    {
        PrintHelp();
        return;
    }
    if(cmd == "on")
    {
        _queue.SetEnabled(true);
        std::cout << "Intercept ON\n";
        return;
    }
    if(cmd == "off")
    {
        _queue.SetEnabled(false);
        std::cout << "Intercept OFF\n";
        return;
    }
    if(cmd == "list" || cmd == "l")
    {
        auto items = _queue.ListPending();
        if(items.empty())
        {
            std::cout << "(nicio cerere in asteptare)\n";
            return;
        }
        for(const auto &it : items)
        {
            std::cout << "  #" << it.id << " " << it.method << " " << it.host << ":" << it.port
                      << " " << it.path << " [body: " << it.body_bytes << " bytes]\n";
        }
        return;
    }

    uint64_t id = 0;
    std::string tok;
    if(iss >> tok)
    {
        if(tok[0] == '#')
            tok.erase(0, 1);

        char *end = nullptr;
        errno = 0;
        unsigned long long v = std::strtoull(tok.c_str(), &end, 10);
        if(tok.empty() || *end != '\0' || errno != 0)
        {
            std::cout << "Id invalid: '" << tok << "'.\n";
            return;
        }
        id = static_cast<uint64_t>(v);
    }
    else
    {
        // fara id: default doar pentru comenzi inofensive
        bool safe_default = (cmd == "show");

        auto items = _queue.ListPending();
        if(items.empty())
        {
            std::cout << "Nicio cerere in asteptare.\n";
            return;
        }

        // if theres only one request in queue you can type just drop/send/edit
        // si se ia automat prima
        // la mai multe nu merge
        if(items.size() > 1 && !safe_default)
        {
            std::cout << "Sunt " << items.size() << " cereri in asteptare; "
                      << "specifica id-ul: '" << cmd << " <id>' (vezi 'list').\n";
            return;
        }
        id = items.front().id;
    }

    if(cmd == "show")
    {
        HTTPRequest copy;
        if(!_queue.GetRequestCopy(id, copy))
            std::cout << "Cererea #" << id << " nu exista.\n";
        else
            copy.PrintRequest();
    }
    else if(cmd == "edit" || cmd == "e")
    {
        EditInNano(id);
    }
    else if(cmd == "send" || cmd == "s")
    {
        if(_queue.SendAsIs(id))
            std::cout << "Cererea #" << id << " trimisa.\n";
        else
            std::cout << "Cererea #" << id << " nu exista.\n";
    }
    else if(cmd == "drop" || cmd == "d")
    {
        if(_queue.Drop(id))
            std::cout << "Cererea #" << id << " oprita (drop).\n";
        else
            std::cout << "Cererea #" << id << " nu exista.\n";
    }
    else
    {
        std::cout << "Comanda necunoscuta: '" << cmd << "'. Scrie 'help'.\n";
    }
}

void TerminalEditor::EditInNano(uint64_t id)
{
    HTTPRequest copy;
    if(!_queue.GetRequestCopy(id, copy))
    {
        std::cout << "Cererea #" << id << " nu exista.\n";
        return;
    }

    char tmp_path[] = "/tmp/proxy_edit_XXXXXX";
    int fd = mkstemp(tmp_path);
    if(fd < 0)
    {
        perror("mkstemp");
        return;
    }

    std::string raw_before = copy.SerializeHeadersForEdit();
    bool wrote = WriteAllFd(fd, raw_before);
    close(fd);
    if(!wrote)
    {
        unlink(tmp_path);
        std::cout << "Eroare la scrierea fisierului temporar.\n";
        return;
    }

    pid_t pid = fork();
    if(pid < 0)
    {
        perror("fork");
        unlink(tmp_path);
        return;
    }
    if(pid == 0)
    {
        execlp("nano", "nano", tmp_path, nullptr);
        _exit(127);
    }

    int status = 0;
    while(waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

    std::string raw_after;
    bool read_ok = ReadWholeFile(tmp_path, raw_after);
    unlink(tmp_path);

    if(!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        std::cout << "nano s-a inchis cu eroare; cererea #" << id << " a ramas in coada.\n";
        return;
    }
    if(!read_ok || raw_after.empty())
    {
        std::cout << "Fisier gol sau ilizibil; cererea #" << id << " a ramas in coada.\n";
        return;
    }

    HTTPRequest edited;
    int err = edited.ParseRequest(raw_after);
    if(err != 0)
    {
        std::cout << "Cerere invalida dupa editare (cod HTTP " << err
                  << "); modificarea nu a fost aplicata. Poti da 'edit " << id
                  << "' sau 'drop " << id << "'.\n";
        return;
    }

    if(_queue.CommitAndSend(id, std::move(edited)))
        std::cout << "Cererea #" << id << " actualizata si trimisa.\n";
    else
        std::cout << "Cererea #" << id << " nu mai este in asteptare.\n";
}
