#include "Server.h"

#include <cstdio>
#include <cstring>
#include <iostream>
#include <chrono>

namespace {
const char kHttpResponseBody[] =
    "<html><body><h1>Hello from Phase 4! (Thread Pool + Multiplexing)</h1></body></html>";

const char kHttpResponseTemplate[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: text/html; charset=UTF-8\r\n"
    "Content-Length: %d\r\n"
    "Connection: close\r\n"
    "\r\n"
    "%s";
}  // namespace

Server::Server(int port)
    : port_(port), worker_count_(64), listen_socket_(INVALID_SOCKET) {
#if defined(__MINGW32__) && !defined(_GLIBCXX_HAS_GTHREADS)
    InitializeCriticalSection(&queue_lock_);
    queue_semaphore_ = CreateSemaphore(nullptr, 0, 0x7fffffff, nullptr);
#endif
}

Server::~Server() {
#if defined(__MINGW32__) && !defined(_GLIBCXX_HAS_GTHREADS)
    for (size_t i = 0; i < worker_threads_.size(); ++i) {
        CloseHandle(worker_threads_[i]);
    }
    if (queue_semaphore_ != nullptr) {
        CloseHandle(queue_semaphore_);
        queue_semaphore_ = nullptr;
    }
    DeleteCriticalSection(&queue_lock_);
#endif

    if (listen_socket_ != INVALID_SOCKET) {
        closesocket(listen_socket_);
        listen_socket_ = INVALID_SOCKET;
    }
    WSACleanup();
}

bool Server::start() {
    if (!initializeWinsock()) {
        return false;
    }
    if (!setupListenSocket()) {
        return false;
    }
    if (!startWorkerPool()) {
        return false;
    }

    std::cout << "Server started on port " << port_
              << " with thread pool size " << worker_count_ << std::endl;
    serveForever();
    return true;
}

bool Server::initializeWinsock() {
    WSADATA wsa_data;
    const int result = WSAStartup(MAKEWORD(2, 2), &wsa_data);
    if (result != 0) {
        std::cerr << "WSAStartup failed with error: " << result << std::endl;
        return false;
    }
    return true;
}

bool Server::setupListenSocket() {
    listen_socket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen_socket_ == INVALID_SOCKET) {
        std::cerr << "socket() failed with error: " << WSAGetLastError()
                  << std::endl;
        return false;
    }

    sockaddr_in server_addr;
    std::memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    server_addr.sin_port = htons(static_cast<u_short>(port_));

    if (bind(listen_socket_, reinterpret_cast<sockaddr*>(&server_addr),
             sizeof(server_addr)) == SOCKET_ERROR) {
        std::cerr << "bind() failed with error: " << WSAGetLastError()
                  << std::endl;
        return false;
    }

    if (listen(listen_socket_, SOMAXCONN) == SOCKET_ERROR) {
        std::cerr << "listen() failed with error: " << WSAGetLastError()
                  << std::endl;
        return false;
    }

    u_long non_blocking_mode = 1;
    if (ioctlsocket(listen_socket_, FIONBIO, &non_blocking_mode) ==
        SOCKET_ERROR) {
        std::cerr << "ioctlsocket(FIONBIO) failed with error: "
                  << WSAGetLastError() << std::endl;
        return false;
    }

    return true;
}

bool Server::startWorkerPool() {
#if defined(__MINGW32__) && !defined(_GLIBCXX_HAS_GTHREADS)
    if (queue_semaphore_ == nullptr) {
        std::cerr << "CreateSemaphore() failed with error: "
                  << GetLastError() << std::endl;
        return false;
    }
#endif

    for (int i = 0; i < worker_count_; ++i) {
#if defined(__MINGW32__) && !defined(_GLIBCXX_HAS_GTHREADS)
        uintptr_t thread_handle =
            _beginthreadex(nullptr, 0, &Server::worker_entry, this, 0, nullptr);
        if (thread_handle == 0) {
            std::cerr << "_beginthreadex() failed while creating worker thread."
                      << std::endl;
            return false;
        }
        worker_threads_.push_back(reinterpret_cast<HANDLE>(thread_handle));
#else
        worker_threads_.emplace_back(&Server::worker_loop, this);
#endif
    }
    return true;
}

void Server::serveForever() {
    while (true) {
        fd_set read_fds;
        FD_ZERO(&read_fds);
        FD_SET(listen_socket_, &read_fds);

        timeval timeout;
        timeout.tv_sec = 1;
        timeout.tv_usec = 0;

        const int select_result = select(0, &read_fds, nullptr, nullptr, &timeout);
        if (select_result == SOCKET_ERROR) {
            std::cerr << "select() failed with error: " << WSAGetLastError()
                      << std::endl;
            continue;
        }
        if (select_result == 0) {
            std::cout << "[Main] Waiting for connections..." << std::endl;
            continue;
        }

        while (true) {
            SOCKET client_socket = accept(listen_socket_, nullptr, nullptr);

            if (client_socket == INVALID_SOCKET) {
                const int accept_error = WSAGetLastError();
                if (accept_error != WSAEWOULDBLOCK) {
                    std::cerr << "accept() failed with error: " << accept_error
                              << std::endl;
                }
                break;
            }

            // Set accepted socket to blocking mode (Windows inherits non-blocking by default)
            u_long non_blocking_mode = 0;
            ioctlsocket(client_socket, FIONBIO, &non_blocking_mode);

#if defined(__MINGW32__) && !defined(_GLIBCXX_HAS_GTHREADS)
            EnterCriticalSection(&queue_lock_);
            client_queue_.push(client_socket);
            LeaveCriticalSection(&queue_lock_);
            ReleaseSemaphore(queue_semaphore_, 1, nullptr);
#else
            {
                std::lock_guard<std::mutex> lock(queue_mutex_);
                client_queue_.push(client_socket);
            }
            queue_cv_.notify_one();
#endif
        }
    }
}

void Server::worker_loop() {
    while (true) {
        SOCKET client_socket = INVALID_SOCKET;

#if defined(__MINGW32__) && !defined(_GLIBCXX_HAS_GTHREADS)
        DWORD wait_result = WaitForSingleObject(queue_semaphore_, INFINITE);
        if (wait_result != WAIT_OBJECT_0) {
            continue;
        }
        EnterCriticalSection(&queue_lock_);
        if (!client_queue_.empty()) {
            client_socket = client_queue_.front();
            client_queue_.pop();
        }
        LeaveCriticalSection(&queue_lock_);
#else
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            queue_cv_.wait(lock, [this]() { return !client_queue_.empty(); });
            client_socket = client_queue_.front();
            client_queue_.pop();
        }
#endif

        if (client_socket != INVALID_SOCKET) {
            handle_client(client_socket);
        }
    }
}

void Server::handle_client(SOCKET client_socket) {
    char request_buffer[4096];
    char response_buffer[8192];

    // std::cout << "[Thread ID: " << GetCurrentThreadId() << "] Client connected"
    //           << std::endl;

    const int bytes_received =
        recv(client_socket, request_buffer, sizeof(request_buffer) - 1, 0);
    if (bytes_received > 0) {
        request_buffer[bytes_received] = '\0';

        const int body_length = static_cast<int>(std::strlen(kHttpResponseBody));
        const int response_length =
            std::snprintf(response_buffer, sizeof(response_buffer),
                          kHttpResponseTemplate, body_length, kHttpResponseBody);

        if (response_length > 0) {
            send(client_socket, response_buffer, response_length, 0);
        }
    } else if (bytes_received < 0) {
        const int error_code = WSAGetLastError();
        // Ignore normal connection aborts/resets by peer to avoid cluttering stdout,
        // but print other errors.
        if (error_code != WSAECONNRESET && error_code != WSAECONNABORTED) {
            std::cerr << "recv() failed with error: " << error_code << std::endl;
        }
    }

    closesocket(client_socket);
}

#if defined(__MINGW32__) && !defined(_GLIBCXX_HAS_GTHREADS)
unsigned __stdcall Server::worker_entry(void* arg) {
    Server* server = static_cast<Server*>(arg);
    server->worker_loop();
    return 0;
}
#endif
