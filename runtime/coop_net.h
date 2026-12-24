// What the co-op needs of the system: TCP sockets that never block, one lock, one thread call, clocks and a few file calls.
// The room (coop_relay.c) runs in a hosting game and in the server program, which has nothing of the runtime, so all of it is
// here, for Windows (Winsock 2) and POSIX.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <direct.h>
#include <io.h>
#undef near    // words of 16-bit Windows that the co-op code uses as names
#undef far
#undef ERROR
typedef SOCKET coop_sock;
typedef int coop_ssize;
typedef WSAPOLLFD CoopWait;
typedef SRWLOCK coop_mutex;
#define COOP_SOCK_BAD INVALID_SOCKET
#define COOP_MUTEX_INIT SRWLOCK_INIT
#define COOP_WAIT_IN POLLRDNORM
#define COOP_WAIT_OUT POLLWRNORM
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
typedef int coop_sock;
typedef ssize_t coop_ssize;
typedef struct pollfd CoopWait;
typedef pthread_mutex_t coop_mutex;
#define COOP_SOCK_BAD (-1)
#define COOP_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER
#define COOP_WAIT_IN POLLIN
#define COOP_WAIT_OUT POLLOUT
#endif

// ---- sockets
static inline int coop_net_init(void) {   // before the first socket; again does nothing
#ifdef _WIN32
    static volatile LONG ready;
    WSADATA about;
    if (!ready && WSAStartup(MAKEWORD(2, 2), &about)) return 0;
    ready = 1;
#endif
    return 1;
}
static inline int coop_sock_ok(coop_sock s) { return s != COOP_SOCK_BAD; }
static inline void coop_sock_close(coop_sock s) {
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}
static inline void coop_sock_finish(coop_sock s) {   // nothing more to send; the other side reads what is on the way, then an end
#ifdef _WIN32
    shutdown(s, SD_SEND);
#else
    shutdown(s, SHUT_WR);
#endif
}
static inline void coop_nonblocking(coop_sock s) {
#ifdef _WIN32
    u_long yes = 1;
    ioctlsocket(s, FIONBIO, &yes);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
#endif
}
static inline int coop_would_block(void) {   // the last call failed only because it would have had to wait
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}
static inline void coop_sockopt_int(coop_sock s, int level, int name, int v) { setsockopt(s, level, name, (const char *)&v, sizeof v); }
static inline coop_ssize coop_send(coop_sock s, const char *b, size_t n) {
#ifdef _WIN32
    return send(s, b, n > INT32_MAX ? INT32_MAX : (int)n, 0);
#else
    return send(s, b, n, MSG_NOSIGNAL);
#endif
}
static inline coop_ssize coop_recv(coop_sock s, char *b, size_t n) {
#ifdef _WIN32
    return recv(s, b, n > INT32_MAX ? INT32_MAX : (int)n, 0);
#else
    return recv(s, b, n, 0);
#endif
}

// Waits until one of the n sockets has something (w[i].revents, coop_can_read, coop_can_write) or the time is up.
static inline int coop_wait(CoopWait *w, int n, int ms) {
#ifdef _WIN32
    if (!n) { Sleep((DWORD)ms); return 0; }   // WSAPoll refuses an empty list
    return WSAPoll(w, (ULONG)n, ms);
#else
    return poll(w, (nfds_t)n, ms);
#endif
}
static inline CoopWait coop_wait_for(coop_sock s, int also_write) {
    return (CoopWait){.fd = s, .events = (short)(COOP_WAIT_IN | (also_write ? COOP_WAIT_OUT : 0))};
}
static inline int coop_can_read(const CoopWait *w) { return (w->revents & ~COOP_WAIT_OUT) != 0; }   // also: closed or broken
static inline int coop_can_write(const CoopWait *w) { return (w->revents & COOP_WAIT_OUT) != 0; }
static inline int coop_poll_rw(coop_sock s, int want_write, int ms) {   // one socket; bit 0: read, bit 1: write
    CoopWait w = coop_wait_for(s, want_write);
    if (coop_wait(&w, 1, ms) <= 0) return 0;
    return coop_can_read(&w) | coop_can_write(&w) << 1;
}

// A player's connection. The system holds only a little of what is sent, so on a slow connection the newest positions are
// chosen late instead of queueing behind old ones. Winsock takes a whole send, however large, whenever its buffer has any
// room: hence the small pieces.
enum { COOP_SEND_CHUNK = 8192, COOP_SEND_BUFFER = 32768 };
static inline void coop_sock_session(coop_sock s) {
    coop_sockopt_int(s, IPPROTO_TCP, TCP_NODELAY, 1);
    coop_sockopt_int(s, SOL_SOCKET, SO_SNDBUF, COOP_SEND_BUFFER);
    coop_nonblocking(s);
}
// Sends what fits of b[*at..n) now; 0 when the connection is gone.
static inline int coop_send_some(coop_sock s, const char *b, size_t n, size_t *at) {
    while (*at < n) {
        size_t left = n - *at;
        coop_ssize k = coop_send(s, b + *at, left > COOP_SEND_CHUNK ? COOP_SEND_CHUNK : left);
        if (k <= 0) return k < 0 && coop_would_block();
        *at += (size_t)k;
    }
    return 1;
}

static inline struct sockaddr_in coop_ipv4(uint32_t ip, int port) {
    struct sockaddr_in a = {.sin_family = AF_INET};
    a.sin_addr.s_addr = htonl(ip), a.sin_port = htons((uint16_t)port);
    return a;
}
// Listens on port, for this computer only or for everyone; COOP_SOCK_BAD when it cannot. Accepting does not block.
static inline coop_sock coop_listen_tcp(int port, int this_computer_only) {
    struct sockaddr_in a = coop_ipv4(this_computer_only ? INADDR_LOOPBACK : INADDR_ANY, port);
    coop_sock s = coop_net_init() ? socket(AF_INET, SOCK_STREAM, 0) : COOP_SOCK_BAD;
    if (!coop_sock_ok(s)) return s;
#ifndef _WIN32   // a server started again gets its port at once; on Windows the option would let two programs share it
    coop_sockopt_int(s, SOL_SOCKET, SO_REUSEADDR, 1);
#endif
    if (!bind(s, (struct sockaddr *)&a, sizeof a) && !listen(s, 8)) {
        coop_nonblocking(s);
        return s;
    }
    coop_sock_close(s);
    return COOP_SOCK_BAD;
}
// Connects to an IPv4 address or a host name; COOP_SOCK_BAD when that fails now. *hopeless: it never will (no such name).
static inline coop_sock coop_connect_tcp(const char *host, int port, int *hopeless) {
    struct addrinfo want = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *found = NULL;
    char service[12];
    snprintf(service, sizeof service, "%d", port);
    int why = getaddrinfo(host, service, &want, &found);
    *hopeless = why && why != EAI_AGAIN;   // EAI_AGAIN: no answer now, as with no network yet
    if (why) return COOP_SOCK_BAD;
    coop_sock s = COOP_SOCK_BAD;
    for (struct addrinfo *a = found; a && !coop_sock_ok(s); a = a->ai_next) {
        s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (coop_sock_ok(s) && connect(s, a->ai_addr, (socklen_t)a->ai_addrlen)) coop_sock_close(s), s = COOP_SOCK_BAD;
    }
    freeaddrinfo(found);
    return s;
}
static inline void coop_peer_name(coop_sock s, char *out, size_t cap) {   // the other side's address
    struct sockaddr_in a = {0};
    socklen_t n = sizeof a;
    if (getpeername(s, (struct sockaddr *)&a, &n) || !inet_ntop(AF_INET, &a.sin_addr, out, (socklen_t)cap)) snprintf(out, cap, "?");
}

// What the system knows about a connection: the network's own round trip (without this program's queues) and how much was
// sent again because it was lost or late. 0 when the system does not say.
typedef struct { unsigned rtt_ms, resent_kb; } CoopTcp;
static inline int coop_tcp_info(coop_sock s, CoopTcp *out) {
#ifdef _WIN32
    struct {   // TCP_INFO_v0 of mstcpip.h, which needs a newer NTDDI_VERSION than the server is built with
        int state; ULONG mss; ULONG64 ms; BOOLEAN stamps;
        ULONG rtt_us, min_rtt_us, in_flight, cwnd, snd_wnd, rcv_wnd, rcv_buf;
        ULONG64 bytes_out, bytes_in;
        ULONG reordered, resent, fast, dup, timeouts;
        UCHAR syn;
    } v = {0};
    DWORD version = 0, got = 0;
    if (WSAIoctl(s, _WSAIORW(IOC_VENDOR, 39), &version, sizeof version, &v, sizeof v, &got, NULL, NULL) || got < sizeof v) return 0;
    *out = (CoopTcp){v.rtt_us / 1000, v.resent / 1024};
#else
    struct tcp_info v = {0};
    socklen_t n = sizeof v;
    if (getsockopt(s, IPPROTO_TCP, TCP_INFO, &v, &n)) return 0;
    *out = (CoopTcp){v.tcpi_rtt / 1000, (unsigned)((uint64_t)v.tcpi_total_retrans * v.tcpi_snd_mss / 1024)};
#endif
    return 1;
}

// One connection's traffic since it began, for the connection details (coop_link.c).
typedef struct CoopFlow_ { uint64_t sent, received; unsigned waiting, replaced, voice; CoopTcp tcp; } CoopFlow;

// Takes the complete ping lines ("?" or "=" and 8 hex digits) out of b[0..*n), so they are answered before the lines around
// them: those may wait for the game. Each goes to probe[] with a 0 at its end; returns how many.
enum { COOP_PROBES = 8 };
static inline int coop_take_probes(char *b, size_t *n, char probe[COOP_PROBES][16]) {
    int k = 0;
    char *w = b, *s = b, *e = b + *n, *nl;
    for (; s < e && (nl = (char *)memchr(s, '\n', (size_t)(e - s))); s = nl + 1) {
        size_t len = (size_t)(nl - s);
        if (len == 9 && (*s == '?' || *s == '=') && k < COOP_PROBES) {
            int hex = 1;
            for (int i = 1; i < 9; i++) hex &= (s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f');
            if (hex) { memcpy(probe[k], s, 9), probe[k++][9] = 0; continue; }
        }
        if (w != s) memmove(w, s, len + 1);
        w += len + 1;
    }
    if (w != s) memmove(w, s, (size_t)(e - s));
    *n = (size_t)(w - b) + (size_t)(e - s);
    b[*n] = 0;
    return k;
}

// ---- a lock, a thread, the clocks
static inline void coop_mutex_lock(coop_mutex *m) {
#ifdef _WIN32
    AcquireSRWLockExclusive(m);
#else
    pthread_mutex_lock(m);
#endif
}
static inline void coop_mutex_unlock(coop_mutex *m) {
#ifdef _WIN32
    ReleaseSRWLockExclusive(m);
#else
    pthread_mutex_unlock(m);
#endif
}
#ifdef _WIN32
typedef DWORD CoopThreadEnd;
#define COOP_THREAD CoopThreadEnd WINAPI
#else
typedef void *CoopThreadEnd;
#define COOP_THREAD CoopThreadEnd
#endif
// Starts "static COOP_THREAD fn(void *arg)" on its own; 0 when it cannot.
static inline int coop_thread_start(CoopThreadEnd (*
#ifdef _WIN32
                                                  WINAPI
#endif
                                                  fn)(void *), void *arg) {
#ifdef _WIN32
    HANDLE t = CreateThread(NULL, 0, fn, arg, 0, NULL);
    if (t) CloseHandle(t);
    return t != NULL;
#else
    pthread_t t;
    return !pthread_create(&t, NULL, fn, arg) && !pthread_detach(t);
#endif
}
static inline double coop_mono_s(void) {   // seconds that never jump
#ifdef _WIN32
    LARGE_INTEGER now, rate;
    QueryPerformanceFrequency(&rate), QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)rate.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec * 1e-9;
#endif
}
// The local date and time as "20261222-084500.123", so names that begin with it sort by age.
static inline void coop_stamp(char out[24]) {
    struct timespec t;
    struct tm day = {0};
    timespec_get(&t, TIME_UTC);
#ifdef _WIN32
    localtime_s(&day, &t.tv_sec);
#else
    localtime_r(&t.tv_sec, &day);
#endif
    size_t n = strftime(out, 24, "%Y%m%d-%H%M%S", &day);
    snprintf(out + n, 24 - n, ".%03d", (int)(t.tv_nsec / 1000000 % 1000));
}

// ---- files
static inline void coop_mkdir(const char *path) {
#ifdef _WIN32
    _mkdir(path);
#else
    mkdir(path, 0700);
#endif
}
static inline int coop_rename_over(const char *from, const char *to) {   // also when to exists; 0 when done
#ifdef _WIN32
    return !MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
    return rename(from, to);
#endif
}
static inline uint32_t coop_random_id(void) {   // never 0
    uint32_t id = 0;
#ifdef _WIN32
    if (BCryptGenRandom(NULL, (PUCHAR)&id, sizeof id, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) id = GetTickCount() * 2654435761u;
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(&id, sizeof id, 1, f) != 1) id = (uint32_t)time(NULL) * 2654435761u;
    if (f) fclose(f);
#endif
    return id ? id : 1;
}
