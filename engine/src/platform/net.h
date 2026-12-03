#pragma once

#include "core/types.h"

#include <string>

// Minimal blocking TCP for the localhost control protocol (RPC). Not a game networking layer.
namespace vf::platform::net {

using Socket = u64;
constexpr Socket kInvalidSocket = ~0ull;

bool init(std::string* error);
void shutdown();

// Listens on 127.0.0.1 only. port 0 = OS-assigned; the bound port is returned in *bound_port.
Socket listen_localhost(u16 port, u16* bound_port, std::string* error);
Socket accept(Socket listener);
int recv(Socket s, char* buf, int len); // >0 bytes, 0 = closed, <0 = error
bool send_all(Socket s, const char* data, usize len);
void close(Socket s);

// Waits until any socket is readable or timeout. readable[i] is set per socket. Returns false on error.
bool wait_readable(const Socket* sockets, int count, bool* readable, int timeout_ms);

bool random_bytes(void* out, usize len); // cryptographically secure

} // namespace vf::platform::net
