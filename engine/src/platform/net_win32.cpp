#include "platform/net.h"

// Win32 headers need this order: winsock2.h first, bcrypt.h after the Windows types.
// clang-format off
#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
// clang-format on

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace vf::platform::net {
namespace {

SOCKET to_os(Socket s) {
    return static_cast<SOCKET>(s);
}

std::string wsa_error(const char* what) {
    return std::string(what) + " failed (WSA " + std::to_string(WSAGetLastError()) + ")";
}

} // namespace

bool init(std::string* error) {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        *error = wsa_error("WSAStartup");
        return false;
    }
    return true;
}

void shutdown() {
    WSACleanup();
}

Socket listen_localhost(u16 port, u16* bound_port, std::string* error) {
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        *error = wsa_error("socket");
        return kInvalidSocket;
    }
    BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive),
               sizeof(exclusive));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // never reachable from other machines
    if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(s, 8) != 0) {
        *error = wsa_error("bind/listen on 127.0.0.1");
        closesocket(s);
        return kInvalidSocket;
    }
    int len = sizeof(addr);
    getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len);
    *bound_port = ntohs(addr.sin_port);
    return static_cast<Socket>(s);
}

Socket accept(Socket listener) {
    SOCKET c = ::accept(to_os(listener), nullptr, nullptr);
    if (c == INVALID_SOCKET) {
        return kInvalidSocket;
    }
    BOOL nodelay = TRUE;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
    return static_cast<Socket>(c);
}

int recv(Socket s, char* buf, int len) {
    return ::recv(to_os(s), buf, len, 0);
}

bool send_all(Socket s, const char* data, usize len) {
    while (len > 0) {
        const int chunk = len > 1 << 20 ? 1 << 20 : static_cast<int>(len);
        const int n = ::send(to_os(s), data, chunk, 0);
        if (n <= 0) {
            return false;
        }
        data += n;
        len -= static_cast<usize>(n);
    }
    return true;
}

void close(Socket s) {
    if (s != kInvalidSocket) {
        closesocket(to_os(s));
    }
}

bool wait_readable(const Socket* sockets, int count, bool* readable, int timeout_ms) {
    fd_set set;
    FD_ZERO(&set);
    for (int i = 0; i < count && i < FD_SETSIZE; ++i) {
        FD_SET(to_os(sockets[i]), &set);
    }
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    const int n = ::select(0, &set, nullptr, nullptr, &tv);
    for (int i = 0; i < count; ++i) {
        readable[i] = n > 0 && FD_ISSET(to_os(sockets[i]), &set);
    }
    return n >= 0;
}

bool random_bytes(void* out, usize len) {
    return BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(len),
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}

} // namespace vf::platform::net
