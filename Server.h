#ifndef SERVER_H
#define SERVER_H

#include <queue>
#include <vector>

#if !defined(__MINGW32__) || defined(_GLIBCXX_HAS_GTHREADS)
#include <condition_variable>
#include <mutex>
#include <thread>
#else
#include <process.h>
#endif

#include <winsock2.h>
#include <ws2tcpip.h>

class Server {
public:
    explicit Server(int port = 8080);
    ~Server();

    bool start();

private:
    bool initializeWinsock();
    bool setupListenSocket();
    bool startWorkerPool();
    void serveForever();
    void worker_loop();
    void handle_client(SOCKET client_socket);
#if defined(__MINGW32__) && !defined(_GLIBCXX_HAS_GTHREADS)
    static unsigned __stdcall worker_entry(void* arg);
#endif

    int port_;
    int worker_count_;
    SOCKET listen_socket_;
    std::queue<SOCKET> client_queue_;

#if !defined(__MINGW32__) || defined(_GLIBCXX_HAS_GTHREADS)
    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::vector<std::thread> worker_threads_;
#else
    CRITICAL_SECTION queue_lock_;
    HANDLE queue_semaphore_;
    std::vector<HANDLE> worker_threads_;
#endif
};

#endif  // SERVER_H
