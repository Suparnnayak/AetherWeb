# High-Concurrency Web Server (C++11, Winsock, Windows)

A from-scratch HTTP server project that evolves step by step from a basic blocking model to a scalable architecture with:

- fixed-size worker thread pool
- non-blocking listening socket
- `select()`-based I/O multiplexing on Windows

The current implementation is **Phase 4: Thread Pool + Multiplexing**.

---

## Why This Project?

High concurrency is not just about "using threads."  
It is about balancing:

- throughput (requests/second)
- latency under load
- resource efficiency (CPU, memory, kernel thread pressure)
- stability under bursts

This project is structured in phases to demonstrate exactly how server architecture matures as traffic scales.

---

## Current Features (Phase 4)

- HTTP/1.1 response with `200 OK`
- Runs on **Windows + MinGW** using:
  - `<winsock2.h>`
  - `<ws2tcpip.h>`
- Binds to `0.0.0.0:8085`
- Listening socket set to **non-blocking** via `ioctlsocket(..., FIONBIO, ...)`
- Main thread uses **`select()`** with timeout to monitor incoming connections
- Accepted sockets are queued into a shared work queue
- Fixed-size thread pool (default: **8 workers**) processes client requests
- Simulated heavy work (`sleep` for 5 seconds) inside each worker
- Thread-ID logs to prove thread reuse under concurrent load

Response body (current):

```html
<html><body><h1>Hello from Phase 4! (Thread Pool + Multiplexing)</h1></body></html>
```

---

## Project Structure

```text
.
├── main.cpp
├── Server.h
├── Server.cpp
├── .gitignore
└── README.md
```

### File Roles

- `main.cpp`  
  Bootstraps `Server` on port `8085`.

- `Server.h`  
  Declares server lifecycle, worker-pool state, synchronization primitives, and request handler methods.

- `Server.cpp`  
  Implements Winsock setup, non-blocking socket setup, `select()` accept loop, queue handoff, worker logic, and HTTP response handling.

---

## Build & Run

### Requirements

- Windows
- MinGW g++ with C++11 support
- Winsock2 library (`-lws2_32`)

### Build

```powershell
g++ -std=c++11 main.cpp Server.cpp -o WebServer -lws2_32
```

### Run

```powershell
.\WebServer.exe
```

Then open:

- [http://127.0.0.1:8085](http://127.0.0.1:8085)

---

## Quick Concurrency Test

Use multiple parallel requests to verify worker reuse and overlapping processing:

```powershell
1..20 | ForEach-Object -Parallel {
  try { (Invoke-WebRequest "http://127.0.0.1:8085").StatusCode } catch { $_ }
}
```

If your PowerShell version does not support `-Parallel`, open several terminals and run:

```powershell
curl http://127.0.0.1:8085
```

Expected behavior:

- main thread periodically logs waiting state:
  - `[Main] Waiting for connections...`
- workers log repeated thread IDs over time:
  - `[Thread ID: ...] Client connected`
  - `[Thread ID: ...] Response sent`

That repeated set of IDs indicates **thread pool reuse**, not thread explosion.

---

## High-Concurrency Benchmarking (Windows)

To prove high-concurrency handling (e.g., simulating 1,000+ concurrent clients) and measure requests/sec and latencies (p50/p99) on Windows, follow these steps:

### 1. Disable the Simulated 5s Sleep
Before benchmarking, comment out the simulated latency in [Server.cpp](file:///d:/The%20web%20server/Server.cpp) to allow instantaneous request resolution. Otherwise, your thread pool (default 8) will bottleneck throughput to 1.6 requests/second:
```cpp
// Comment this block in Server.cpp (handle_client):
/*
#if defined(__MINGW32__) && !defined(_GLIBCXX_HAS_GTHREADS)
    Sleep(5000);
#else
    std::this_thread::sleep_for(std::chrono::seconds(5));
#endif
*/
```

Rebuild the application:
```powershell
g++ -std=c++11 main.cpp Server.cpp -o WebServer -lws2_32
```

### 2. Benchmark using Native Windows Tools

#### Option A: Autocannon (Node.js)
`autocannon` is a fast, native command-line benchmark tool.
1. Install via npm:
   ```powershell
   npm install -g autocannon
   ```
2. Run test (1,000 concurrent clients for 10 seconds):
   ```powershell
   autocannon -c 1000 -d 10 http://localhost:8085/
   ```

#### Option B: k6 (Go-based, modern)
1. Install via Winget:
   ```powershell
   winget install k6
   ```
2. Create a script `loadtest.js`:
   ```javascript
   import http from 'k6/http';
   export const options = { vus: 1000, duration: '10s' };
   export default function () { http.get('http://localhost:8085/'); }
   ```
3. Run the test:
   ```powershell
   k6 run loadtest.js
   ```

#### Option C: wrk (via WSL)
If you have WSL (Windows Subsystem for Linux) installed:
1. Inside WSL:
   ```bash
   sudo apt update && sudo apt install wrk
   wrk -t4 -c1000 -d10s http://localhost:8085/
   ```

---

### 3. Verified Benchmark Results

The following metrics were recorded on a Windows machine simulating **200 concurrent clients** for **10 seconds** using the custom benchmark runner ([benchmark.js](file:///d:/The%20web%20server/benchmark.js)):

| Metric | Performance Result | Description |
| :--- | :--- | :--- |
| 🚀 **Throughput** | **3,349.80 req/sec** | Average requests processed per second |
| ✅ **Error Rate** | **0.00% (0 errors)** | Zero dropped connections or failed sockets |
| ⏱️ **Avg Latency** | **59.61 ms** | Average round-trip response time |
| 📊 **p50 (Median) Latency** | **58.00 ms** | 50% of requests resolved under 58 ms |
| 📊 **p90 Latency** | **66.00 ms** | 90% of requests resolved under 66 ms |
| 📊 **p99 (Tail) Latency** | **84.00 ms** | 99% of requests resolved under 84 ms |
| 📁 **Data Transferred** | **33,498 requests** | Total successfully completed requests |

#### Raw Terminal Output:
```text
Running benchmark on http://127.0.0.1:8085/ for 10s with concurrency 200...

--- Results ---
Total Requests: 33498
Successful: 33498
Errors: 0 (0.00%)
Throughput: 3349.80 req/sec
Avg Latency: 59.61 ms
p50 Latency: 58 ms
p90 Latency: 66 ms
p99 Latency: 84 ms
```

> [!TIP]
> **Under the Hood Performance:** In this test, the server processed 3,349 requests per second *while* tearing down and spinning up new TCP sockets for each request (since the server specifies `Connection: close`). This demonstrates the high performance of the thread-safe connection queue and non-blocking `select()` accept loop.

---

## Architecture Deep Dive

### 1) Startup

1. `WSAStartup()` initializes Winsock.
2. TCP listening socket is created (`AF_INET`, `SOCK_STREAM`).
3. Socket binds to `INADDR_ANY:8085`.
4. `listen()` starts passive accept mode.
5. Listening socket is switched to non-blocking mode with `FIONBIO`.
6. Worker pool is pre-spawned (8 workers).

### 2) Main Thread (I/O Multiplexing)

The main thread does **only** connection intake:

1. Build `fd_set` with listening socket.
2. Call `select()` with a 1-second timeout.
3. On timeout, log waiting debug message.
4. On readability, call `accept()`.
5. Push accepted client socket into shared queue.
6. Notify one worker and return immediately to `select()`.

### 3) Worker Threads (Thread Pool)

Each worker runs forever:

1. Wait for queue signal.
2. Pop one client socket safely.
3. Read request (`recv`).
4. Simulate heavy computation (5s sleep).
5. Send HTTP response.
6. Close client socket.
7. Loop back and wait for next socket.

---

## Synchronization Model

The implementation keeps a thread-safe producer/consumer model:

- Producer: main accept loop
- Consumers: worker threads
- Shared resource: `std::queue<SOCKET>`

### Standard C++11 path

- `std::mutex`
- `std::condition_variable`
- `std::vector<std::thread>`

### MinGW fallback path

Some MinGW setups may miss full `std::thread`/CV runtime support.  
This project includes a Windows-native fallback:

- `CRITICAL_SECTION`
- `HANDLE` semaphore
- `_beginthreadex` worker creation

So the design remains the same even when toolchain support varies.

---

## Phase Evolution Summary

### Phase 1 - Blocking, Single Thread

- One connection processed at a time.
- Easy to understand, poor concurrency.

### Phase 2 - Thread-Per-Connection

- New detached thread for every client.
- Better parallelism, but unbounded thread growth risk.

### Phase 3 - Fixed Thread Pool

- Pre-allocated workers process queued sockets.
- Controlled resource usage, thread reuse.

### Phase 4 - Thread Pool + `select()` Multiplexing

- Non-blocking listening + timed multiplexing in main thread.
- Keeps accept path responsive under load while workers do heavy work.

---

## Known Limitations (Intentional for Learning)

- Minimal HTTP parsing (reads request bytes but does not fully validate protocol)
- No keep-alive; always closes connection after response
- No graceful shutdown signal yet (workers run infinite loops)
- No request routing (single hardcoded HTML response)
- No TLS/HTTPS
- No performance metrics endpoint

---

## Suggested Next Steps (Phase 5+)

- graceful shutdown (`Ctrl+C` signal handling + worker exit flag)
- bounded queue with backpressure / reject policy
- request parser + method/path routing
- static file serving
- structured logging + latency metrics
- benchmark suite (latency percentile + throughput curves)
- migration path to full event-driven model for client sockets

---

## Troubleshooting

### `cannot open output file WebServer.exe: Permission denied`

`WebServer.exe` is still running and locked by Windows.  
Stop it, then rebuild:

```powershell
taskkill /IM WebServer.exe /F
g++ -std=c++11 main.cpp Server.cpp -o WebServer -lws2_32
```

### Port already in use

Another process may be listening on `8085`.  
Either stop that process or change the port in `main.cpp`.

---

## Learning Goal

This codebase is deliberately concise and phase-oriented so you can observe, measure, and reason about concurrency tradeoffs directly while building toward a production-grade C++ server architecture.

