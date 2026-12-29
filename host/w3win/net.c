// Winsock (ws2_32) over the host's sockets, kept to this computer: a socket is bound to 127.0.0.1 also
// when the game asks for every address, and an address outside is unreachable. The network thread of the
// engine needs real ones: it sleeps in select on a UDP socket of 127.0.0.1, and without it select would
// fail at once and the loop take a whole core.
//
// A SOCKET is the host's descriptor. The constants of options and ioctls are those of BSD on both sides;
// the families, addresses, fd_set and error numbers are translated.
#include "w3win.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

enum { WSAEINVAL = 10022, WSAEFAULT = 10014, WSAEWOULDBLOCK = 10035, WSAENOTSOCK = 10038, WSAENOPROTOOPT = 10042, WSAEOPNOTSUPP = 10045,
       WSAEAFNOSUPPORT = 10047, WSAENETUNREACH = 10051, WSAVERNOTSUPPORTED = 10092, WSANOTINITIALISED = 10093, WSAHOST_NOT_FOUND = 11001 };

static s32 started;  // WSAStartup calls not yet matched by WSACleanup

// WSADATA on Win64: wVersion, wHighVersion, iMaxSockets, iMaxUdpDg (u16 each), lpVendorInfo,
// szDescription[257], szSystemStatus[129]: 408 bytes.
s32 w3_WSAStartup(u16 version, void *data) {
    u8 major = version & 0xff, minor = version >> 8;
    if (major == 0) return WSAVERNOTSUPPORTED;  // Winsock 2 serves 1.0 up to 2.2
    if (data) {
        u8 *d = data;
        memset(d, 0, 408);
        u16 use = major > 2 || (major == 2 && minor > 2) ? 0x0202 : version;
        memcpy(d, &use, 2);
        memcpy(d + 2, &(u16){0x0202}, 2);
        strcpy((char *)d + 16, "WinSock 2.0");
        strcpy((char *)d + 16 + 257, "Running");
    }
    __atomic_add_fetch(&started, 1, __ATOMIC_RELAXED);
    return 0;
}

s32 w3_WSACleanup(void) {
    if (__atomic_sub_fetch(&started, 1, __ATOMIC_RELAXED) < 0) {
        __atomic_store_n(&started, 0, __ATOMIC_RELAXED);
        w3_SetLastError(WSANOTINITIALISED);
        return -1;
    }
    return 0;
}

// WSAGetLastError is the thread's last error, as GetLastError reads it (ws2_32 forwards to it)
s32 w3_WSAGetLastError(void) { return (s32)w3_GetLastError(); }

// ---- errors
static s32 wsa(u32 e) { w3_SetLastError(e); return -1; }  // SOCKET_ERROR
static u32 error_of(int e) {
    switch (e) {
        case EINTR: return 10004; case EBADF: return WSAENOTSOCK; case EACCES: return 10013; case EFAULT: return WSAEFAULT;
        case EINVAL: return WSAEINVAL; case EMFILE: return 10024; case EWOULDBLOCK: return WSAEWOULDBLOCK; case EINPROGRESS: return WSAEWOULDBLOCK;
        case EALREADY: return 10037; case ENOTSOCK: return WSAENOTSOCK; case EDESTADDRREQ: return 10039; case EMSGSIZE: return 10040;
        case EPROTOTYPE: return 10041; case ENOPROTOOPT: return WSAENOPROTOOPT; case EPROTONOSUPPORT: return 10043; case EOPNOTSUPP: return WSAEOPNOTSUPP;
        case EAFNOSUPPORT: return WSAEAFNOSUPPORT; case EADDRINUSE: return 10048; case EADDRNOTAVAIL: return 10049; case ENETDOWN: return 10050;
        case ENETUNREACH: return WSAENETUNREACH; case ECONNABORTED: return 10053; case ECONNRESET: case EPIPE: return 10054; case ENOBUFS: return 10055;
        case EISCONN: return 10056; case ENOTCONN: return 10057; case ETIMEDOUT: return 10060; case ECONNREFUSED: return 10061; case EHOSTUNREACH: return 10065;
        default: w3win_red("socket error: errno %d", e); return WSAEINVAL;
    }
}
static s32 result(ssize_t r) { return r < 0 ? wsa(error_of(errno)) : (s32)r; }

// ---- addresses: Windows has a 16-bit family where BSD has a length and an 8-bit family; AF_INET6 is 23
#define WIN_INET6 23
static int family_of(s32 af) { return af == WIN_INET6 ? AF_INET6 : af; }

// The host's form of a Windows address: its length, or 0 with the error set. An address outside this
// computer is refused; here != 0 takes "any address" for the loopback one.
static socklen_t from_win(struct sockaddr_storage *out, const void *in, s32 n, int here) {
    if (!in || n < 16) { wsa(WSAEFAULT); return 0; }
    u16 af = P16((u64)in);
    memset(out, 0, sizeof *out);
    if (af == AF_INET) {
        struct sockaddr_in *a = (struct sockaddr_in *)out;
        memcpy(a, in, 16);
        a->sin_len = sizeof *a;
        a->sin_family = AF_INET;
        if (here && a->sin_addr.s_addr == INADDR_ANY) a->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (ntohl(a->sin_addr.s_addr) >> 24 != 127) { wsa(WSAENETUNREACH); return 0; }
        return sizeof *a;
    }
    if (af == WIN_INET6 && n >= 28) {
        struct sockaddr_in6 *a = (struct sockaddr_in6 *)out;
        memcpy(a, in, 28);
        a->sin6_len = sizeof *a;
        a->sin6_family = AF_INET6;
        if (here && IN6_IS_ADDR_UNSPECIFIED(&a->sin6_addr)) a->sin6_addr = in6addr_loopback;
        if (!IN6_IS_ADDR_LOOPBACK(&a->sin6_addr)) { wsa(WSAENETUNREACH); return 0; }
        return sizeof *a;
    }
    wsa(WSAEAFNOSUPPORT);
    return 0;
}

static void to_win(void *out, s32 *n, const struct sockaddr_storage *in) {
    if (!out || !n) return;
    u8 a[28];
    s32 k = in->ss_family == AF_INET6 ? 28 : 16;
    memcpy(a, in, (size_t)k);
    memcpy(a, &(u16){in->ss_family == AF_INET6 ? WIN_INET6 : in->ss_family}, 2);
    memcpy(out, a, (size_t)(*n < k ? *n : k));
    *n = k;
}

// ---- sockets
u64 w3_socket(s32 af, s32 type, s32 protocol) {
    int fd = socket(family_of(af), type, protocol);
    if (fd < 0) { wsa(error_of(errno)); return ~0ull; }  // INVALID_SOCKET
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &(int){1}, sizeof(int));
    return (u64)fd;
}
u64 w3_WSASocketW(s32 af, s32 type, s32 protocol, void *info, u32 group, u32 flags) {
    (void)group; (void)flags;
    if (info) { w3win_red("WSASocketW with a WSAPROTOCOL_INFO"); wsa(WSAEINVAL); return ~0ull; }
    return w3_socket(af, type, protocol);
}
s32 w3_closesocket(SOCKET s) { return result(close((int)s)); }
s32 w3_bind(SOCKET s, const void *addr, s32 n) {
    struct sockaddr_storage a;
    socklen_t k = from_win(&a, addr, n, 1);
    return k ? result(bind((int)s, (struct sockaddr *)&a, k)) : -1;
}
s32 w3_connect(SOCKET s, const void *addr, s32 n) {
    struct sockaddr_storage a;
    socklen_t k = from_win(&a, addr, n, 0);
    return k ? result(connect((int)s, (struct sockaddr *)&a, k)) : -1;
}
// listen and sendto bind an unbound socket themselves, to every address: binds it to the loopback one first
static int keep_here(SOCKET s) {
    struct sockaddr_storage a;
    socklen_t k = sizeof a;
    if (getsockname((int)s, (struct sockaddr *)&a, &k)) return -1;
    struct sockaddr_in *v4 = (struct sockaddr_in *)&a;
    struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)&a;
    if (a.ss_family == AF_INET && v4->sin_addr.s_addr == INADDR_ANY) v4->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    else if (a.ss_family == AF_INET6 && IN6_IS_ADDR_UNSPECIFIED(&v6->sin6_addr)) v6->sin6_addr = in6addr_loopback;
    else return 0;
    return bind((int)s, (struct sockaddr *)&a, k);
}
s32 w3_listen(SOCKET s, s32 backlog) {
    if (keep_here(s)) return result(-1);
    return result(listen((int)s, backlog == 0x7FFFFFFF ? SOMAXCONN : backlog));
}
u64 w3_accept(SOCKET s, void *addr, s32 *n) {
    struct sockaddr_storage a;
    socklen_t k = sizeof a;
    int fd = accept((int)s, (struct sockaddr *)&a, &k);
    if (fd < 0) { wsa(error_of(errno)); return ~0ull; }
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &(int){1}, sizeof(int));
    to_win(addr, n, &a);
    return (u64)fd;
}
static s32 name_of(int (*get)(int, struct sockaddr *restrict, socklen_t *restrict), SOCKET s, void *addr, s32 *n) {
    struct sockaddr_storage a;
    socklen_t k = sizeof a;
    if (get((int)s, (struct sockaddr *)&a, &k)) return result(-1);
    to_win(addr, n, &a);
    return 0;
}
s32 w3_getsockname(SOCKET s, void *addr, s32 *n) { return name_of(getsockname, s, addr, n); }
s32 w3_getpeername(SOCKET s, void *addr, s32 *n) { return name_of(getpeername, s, addr, n); }

// MSG_OOB, MSG_PEEK and MSG_DONTROUTE are the same bits; MSG_WAITALL is 8 on Windows
static int flags_of(s32 f) { return (f & 7) | (f & 8 ? MSG_WAITALL : 0); }
s32 w3_send(SOCKET s, const void *b, s32 n, s32 f) { return result(send((int)s, b, (size_t)n, flags_of(f))); }
s32 w3_recv(SOCKET s, void *b, s32 n, s32 f) { return result(recv((int)s, b, (size_t)n, flags_of(f))); }
s32 w3_sendto(SOCKET s, const void *b, s32 n, s32 f, const void *addr, s32 an) {
    if (!addr) return w3_send(s, b, n, f);
    struct sockaddr_storage a;
    socklen_t k = from_win(&a, addr, an, 0);
    if (k && keep_here(s)) return result(-1);
    return k ? result(sendto((int)s, b, (size_t)n, flags_of(f), (struct sockaddr *)&a, k)) : -1;
}
s32 w3_recvfrom(SOCKET s, void *b, s32 n, s32 f, void *addr, s32 *an) {
    struct sockaddr_storage a = {0};
    socklen_t k = sizeof a;
    // a longer datagram fails with WSAEMSGSIZE on Windows, after the part that fits
    struct iovec v = {b, (size_t)n};
    struct msghdr m = {.msg_name = &a, .msg_namelen = k, .msg_iov = &v, .msg_iovlen = 1};
    ssize_t r = recvmsg((int)s, &m, flags_of(f));
    if (r < 0) return result(r);
    if (m.msg_namelen) to_win(addr, an, &a);
    return m.msg_flags & MSG_TRUNC ? wsa(10040) : (s32)r;
}
s32 w3_WSASend(SOCKET s, const void *buffers, u32 n, u32 *sent, u32 flags, void *overlapped, void *routine) {
    (void)s; (void)buffers; (void)n; (void)sent; (void)flags; (void)overlapped; (void)routine;
    w3win_red("WSASend");
    return wsa(WSAEOPNOTSUPP);
}
s32 w3_WSARecv(SOCKET s, const void *buffers, u32 n, u32 *got, u32 *flags, void *overlapped, void *routine) {
    (void)s; (void)buffers; (void)n; (void)got; (void)flags; (void)overlapped; (void)routine;
    w3win_red("WSARecv");
    return wsa(WSAEOPNOTSUPP);
}

s32 w3_setsockopt(SOCKET s, s32 level, s32 name, const void *value, s32 n) {
    int v = 0;
    memcpy(&v, value, n < 4 ? (size_t)(n > 0 ? n : 0) : 4);
    if (level == SOL_SOCKET && (name == SO_SNDTIMEO || name == SO_RCVTIMEO)) {  // milliseconds
        struct timeval t = {v / 1000, v % 1000 * 1000};
        return result(setsockopt((int)s, level, name, &t, sizeof t));
    }
    if (level == SOL_SOCKET && name == SO_LINGER) {                             // two 16-bit numbers
        struct linger l = {v & 0xFFFF, (int)((u32)v >> 16)};
        return result(setsockopt((int)s, level, SO_LINGER_SEC, &l, sizeof l));  // SO_LINGER of macOS counts ticks, 100 a second
    }
    if (level == SOL_SOCKET ? name == SO_REUSEADDR || name == SO_KEEPALIVE || name == SO_BROADCAST || name == SO_SNDBUF || name == SO_RCVBUF
                            : level == IPPROTO_TCP && name == TCP_NODELAY)
        return result(setsockopt((int)s, level, name, &v, sizeof v));
    w3win_red("setsockopt: level 0x%x, option 0x%x", level, name);
    return wsa(WSAENOPROTOOPT);
}
s32 w3_ioctlsocket(SOCKET s, s32 cmd, u32 *arg) {
    if ((u32)cmd != FIONBIO && (u32)cmd != FIONREAD) { w3win_red("ioctlsocket: 0x%x", (u32)cmd); return wsa(WSAEINVAL); }
    int v = (int)*arg;
    s32 r = result(ioctl((int)s, (unsigned long)(u32)cmd, &v));
    if (!r && (u32)cmd == FIONREAD) *arg = (u32)v;
    return r;
}

// ---- select: a Windows fd_set is a count and up to 64 sockets (or more, with FD_SETSIZE)
typedef struct { u32 count; SOCKET s[]; } Set;
s32 w3___WSAFDIsSet(SOCKET s, const Set *set) {
    for (u32 i = 0; i < set->count; i++) if (set->s[i] == s) return TRUE;
    return FALSE;
}
s32 w3_select(s32 ignored, Set *r, Set *w, Set *e, const s32 *timeout) {
    (void)ignored;
    Set *const sets[3] = {r, w, e};
    static const short want[3] = {POLLIN, POLLOUT, POLLPRI};
    u32 n = 0;
    for (int k = 0; k < 3; k++) n += sets[k] ? sets[k]->count : 0;
    if (!n) return wsa(WSAEINVAL);
    struct pollfd few[64], *p = n <= 64 ? few : malloc(n * sizeof *p);
    u32 i = 0;
    for (int k = 0; k < 3; k++)
        for (u32 j = 0; sets[k] && j < sets[k]->count; j++) p[i++] = (struct pollfd){.fd = (int)sets[k]->s[j], .events = want[k]};
    int ms = !timeout ? -1 : (int)(timeout[0] * 1000LL + (timeout[1] + 999) / 1000 > 0x7FFFFFFF ? 0x7FFFFFFF : timeout[0] * 1000LL + (timeout[1] + 999) / 1000);
    int got;
    do got = poll(p, n, ms); while (got < 0 && errno == EINTR);
    s32 ready = 0, bad = got < 0;
    for (i = 0; i < n; i++) bad |= p[i].revents & POLLNVAL;
    if (!bad) {
        i = 0;
        for (int k = 0; k < 3; k++) {
            if (!sets[k]) continue;
            u32 m = 0, count = sets[k]->count;
            for (u32 j = 0; j < count; j++, i++) {
                short v = p[i].revents;
                // a failed connect is told in the exception set, a closed peer in the read set
                int hit = k == 0 ? v & (POLLIN | POLLHUP | POLLERR) : k == 1 ? v & POLLOUT && !(v & (POLLERR | POLLHUP)) : v & (POLLPRI | POLLERR);
                if (hit) sets[k]->s[m++] = sets[k]->s[j];
            }
            sets[k]->count = m;
            ready += (s32)m;
        }
    }
    if (p != few) free(p);
    return bad ? wsa(WSAENOTSOCK) : ready;
}

// ---- byte order
u32 w3_htonl(u32 v) { return __builtin_bswap32(v); }
u32 w3_ntohl(u32 v) { return __builtin_bswap32(v); }
u16 w3_htons(u16 v) { return __builtin_bswap16(v); }
u16 w3_ntohs(u16 v) { return __builtin_bswap16(v); }

// ---- names: this computer only
s32 w3_gethostname(char *out, s32 n) {
    if (n < 7) return wsa(WSAEFAULT);
    strcpy(out, "w3-mac");  // nothing of the Mac's user, as GetComputerName
    return 0;
}
s32 w3_inet_pton(s32 af, const char *s, void *out) {
    int r = inet_pton(family_of(af), s, out);
    return r < 0 ? wsa(WSAEAFNOSUPPORT) : r;
}

// ADDRINFOA: the same fields in the same order as the host's, but a 64-bit length
typedef struct Info { s32 flags, family, type, protocol; u64 len; char *name; void *addr; struct Info *next; } Info;
_Static_assert(sizeof(Info) == 48, "Win64 ADDRINFOA");
s32 w3_getaddrinfo(const char *node, const char *service, const Info *hints, Info **out) {
    *out = 0;
    int af = hints ? hints->family : 0;
    u32 ip = INADDR_LOOPBACK;
    struct in_addr a;
    if (node && *node && strcasecmp(node, "localhost") && strcasecmp(node, "w3-mac")) {
        if (inet_pton(AF_INET, node, &a) != 1 || ntohl(a.s_addr) >> 24 != 127) { w3_SetLastError(WSAHOST_NOT_FOUND); return WSAHOST_NOT_FOUND; }
        ip = ntohl(a.s_addr);
    }
    if (af && af != AF_INET) { w3_SetLastError(WSAHOST_NOT_FOUND); return WSAHOST_NOT_FOUND; }
    char *end = 0;
    long port = service && *service ? strtol(service, &end, 10) : 0;
    if (end && *end) { w3win_red("getaddrinfo: service %s", service); return 10109; }  // WSATYPE_NOT_FOUND
    // one entry, in one block: freeaddrinfo will be a free (the game does not import it)
    struct { Info i; u8 addr[16]; } *r = calloc(1, sizeof *r);
    r->i = (Info){.flags = 0, .family = AF_INET, .type = hints && hints->type ? hints->type : 1, .protocol = hints ? hints->protocol : 0, .len = 16, .addr = r->addr};
    u64 p = (u64)r->addr;
    Q16(p, AF_INET); Q16(p + 2, htons((u16)port)); Q32(p + 4, htonl(ip));
    *out = &r->i;
    return 0;
}
s32 w3_getnameinfo(const void *addr, s32 n, char *host, u32 hn, char *service, u32 sn, s32 flags) {
    (void)flags;
    if (!addr || n < 16 || P16((u64)addr) != AF_INET) return WSAEAFNOSUPPORT;
    if (host && hn && !inet_ntop(AF_INET, (const u8 *)addr + 4, host, hn)) return WSAEFAULT;
    if (service && sn) snprintf(service, sn, "%u", ntohs(P16((u64)addr + 2)));
    return 0;
}
