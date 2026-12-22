#pragma once

#include "core/types.h"
#include "platform/net.h"

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

struct VfEngine;

// JSON-RPC 2.0 control server (docs/architecture/09-ai-integration.md). Transport: one JSON
// message per line, over TCP on 127.0.0.1 (token-authenticated) or over stdin/stdout.
// The network thread only moves bytes; every request executes on the main thread between ticks.
namespace vf::rpc {

struct Request {
    u32 conn = 0;
    std::string line;
    bool eof = false;    // stdio transport closed: the controlling process is gone
    bool silent = false; // rpc.auth already answered by the network thread: only apply its "client"
};

// A client name given in rpc.auth {"client": ...}: 1..32 of [A-Za-z0-9_.-]. Commands of a named
// client run with source "ai:<name>" (journal, model history); without a name the source is "rpc".
bool valid_client_name(std::string_view name);

class Server {
  public:
    Server() = default;
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    ~Server() { stop(); }

    bool start_tcp(u16 port, std::string token, std::string* error);
    bool start_stdio(std::string* error);
    void stop();

    u16 port() const { return m_port; }
    bool is_stdio() const { return m_stdio; }

    bool pop(Request* out);                      // main thread
    void reply(u32 conn, std::string_view line); // main thread; appends '\n'

    // Client names per connection (main thread). Connection ids are never reused; the list keeps the
    // last kMaxClients names.
    void set_client(u32 conn, std::string_view name);
    std::string_view client(u32 conn) const;
    static constexpr usize kMaxClients = 64;

  private:
    struct Conn {
        u32 id = 0;
        platform::net::Socket sock = platform::net::kInvalidSocket;
        std::string buf;
        bool authed = false;
    };

    void tcp_loop();
    void stdio_loop();
    void handle_tcp_line(Conn& c, std::string_view line);
    void push(Request r);
    void send_locked(Conn& c, std::string_view line);

    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    bool m_started = false;
    bool m_stdio = false;
    bool m_net_initialized = false;
    u16 m_port = 0;
    std::string m_token;
    platform::net::Socket m_listener = platform::net::kInvalidSocket;

    std::mutex m_in_mutex;
    std::deque<Request> m_in;

    std::mutex m_conn_mutex; // guards m_conns structure and socket writes
    std::vector<Conn> m_conns;
    u32 m_next_conn = 1;
    std::mutex m_stdout_mutex;

    std::vector<std::pair<u32, std::string>> m_clients; // main thread only
};

// Executes all pending requests (main thread, between ticks).
void process_requests(VfEngine& e, Server& server, usize max_requests);

} // namespace vf::rpc
