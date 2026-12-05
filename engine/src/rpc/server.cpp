#include "rpc/server.h"

#include "api/engine_api.h"
#include "app/engine.h"
#include "command/commands.h"
#include "core/json.h"
#include "core/log.h"
#include "core/profiler.h"

#include <cstdio>
#include <cstdlib>
#include <format>
#include <yyjson.h>

namespace vf::rpc {
namespace {

constexpr usize kMaxLine = 16u << 20;

int jsonrpc_code(VfResult r) {
    switch (r) {
    case VF_ERR_NOT_FOUND:
        return -32601; // method not found
    case VF_ERR_INVALID_ARG:
    case VF_ERR_VALIDATION:
        return -32602; // invalid params
    default:
        return -32000; // server error; details in data.vf_error
    }
}

std::string error_response(std::string_view id_json, int code, std::string_view message, VfResult vf_code) {
    JsonWriter w;
    w.begin_object();
    w.key("jsonrpc");
    w.string("2.0");
    w.key("id");
    w.raw(id_json);
    w.key("error");
    w.begin_object();
    w.key("code");
    w.i64(code);
    w.key("message");
    w.string(message);
    if (vf_code != VF_OK) {
        w.key("data");
        w.begin_object();
        w.key("vf_code");
        w.u64(vf_code);
        w.key("vf_error");
        w.string(api::result_name(vf_code));
        w.end_object();
    }
    w.end_object();
    w.end_object();
    return w.take();
}

std::string_view trim_cr(std::string_view line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
        line.remove_suffix(1);
    }
    return line;
}

} // namespace

bool Server::start_tcp(u16 port, std::string token, std::string* error) {
    if (!platform::net::init(error)) {
        return false;
    }
    m_net_initialized = true;
    m_listener = platform::net::listen_localhost(port, &m_port, error);
    if (m_listener == platform::net::kInvalidSocket) {
        return false;
    }
    m_token = std::move(token);
    m_started = true;
    m_thread = std::thread([this] { tcp_loop(); });
    return true;
}

bool Server::start_stdio(std::string*) {
    m_stdio = true;
    m_started = true;
    // The stdin reader blocks in fgets and cannot be woken portably: it is detached and ends
    // with the process.
    std::thread([this] { stdio_loop(); }).detach();
    return true;
}

void Server::stop() {
    if (!m_started) {
        return;
    }
    m_started = false;
    m_stop.store(true);
    if (m_thread.joinable()) {
        m_thread.join();
    }
    {
        std::lock_guard lock(m_conn_mutex);
        for (Conn& c : m_conns) {
            platform::net::close(c.sock);
        }
        m_conns.clear();
    }
    platform::net::close(m_listener);
    m_listener = platform::net::kInvalidSocket;
    if (m_net_initialized) {
        platform::net::shutdown();
        m_net_initialized = false;
    }
}

void Server::push(Request r) {
    std::lock_guard lock(m_in_mutex);
    m_in.push_back(std::move(r));
}

bool Server::pop(Request* out) {
    std::lock_guard lock(m_in_mutex);
    if (m_in.empty()) {
        return false;
    }
    *out = std::move(m_in.front());
    m_in.pop_front();
    return true;
}

void Server::send_locked(Conn& c, std::string_view line) {
    std::string data(line);
    data.push_back('\n');
    platform::net::send_all(c.sock, data.data(), data.size());
}

bool valid_client_name(std::string_view name) {
    if (name.empty() || name.size() > 32) {
        return false;
    }
    for (const char ch : name) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
                        ch == '_' || ch == '.' || ch == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

void Server::set_client(u32 conn, std::string_view name) {
    for (auto& [id, n] : m_clients) {
        if (id == conn) {
            n = name;
            return;
        }
    }
    if (m_clients.size() >= kMaxClients) {
        m_clients.erase(m_clients.begin()); // oldest connection: ids only grow
    }
    m_clients.emplace_back(conn, std::string(name));
}

std::string_view Server::client(u32 conn) const {
    for (const auto& [id, n] : m_clients) {
        if (id == conn) {
            return n;
        }
    }
    return {};
}

void Server::reply(u32 conn, std::string_view line) {
    if (m_stdio) {
        std::lock_guard lock(m_stdout_mutex);
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
        return;
    }
    std::lock_guard lock(m_conn_mutex);
    for (Conn& c : m_conns) {
        if (c.id == conn) {
            send_locked(c, line);
            return;
        }
    }
}

void Server::handle_tcp_line(Conn& c, std::string_view line) {
    if (c.authed) {
        push(Request{c.id, std::string(line)});
        return;
    }
    // Authentication happens here, before anything reaches the engine.
    yyjson_doc* doc = yyjson_read(line.data(), line.size(), 0);
    yyjson_val* root = doc ? yyjson_doc_get_root(doc) : nullptr;
    yyjson_val* method = root ? yyjson_obj_get(root, "method") : nullptr;
    yyjson_val* params = root ? yyjson_obj_get(root, "params") : nullptr;
    yyjson_val* token = params ? yyjson_obj_get(params, "token") : nullptr;
    yyjson_val* id = root ? yyjson_obj_get(root, "id") : nullptr;
    std::string id_json = "null";
    if (id) {
        usize len = 0;
        if (char* s = yyjson_val_write(id, 0, &len)) {
            id_json.assign(s, len);
            std::free(s);
        }
    }
    const bool ok = method && yyjson_equals_str(method, "rpc.auth") && token && yyjson_is_str(token) &&
                    std::string_view(yyjson_get_str(token), yyjson_get_len(token)) == m_token;
    yyjson_val* client = params ? yyjson_obj_get(params, "client") : nullptr;
    const bool client_ok =
        !client || (yyjson_is_str(client) &&
                    valid_client_name(std::string_view(yyjson_get_str(client), yyjson_get_len(client))));
    yyjson_doc_free(doc);

    if (ok && !client_ok) {
        std::lock_guard lock(m_conn_mutex);
        send_locked(c, error_response(id_json, -32602, "rpc.auth: 'client' must be 1..32 of [A-Za-z0-9_.-]",
                                      VF_ERR_INVALID_ARG));
        return;
    }
    if (ok && client) {
        push(Request{c.id, std::string(line), false, true}); // the main thread records the name
    }
    std::lock_guard lock(m_conn_mutex);
    if (ok) {
        c.authed = true;
        send_locked(c, std::format("{{\"jsonrpc\":\"2.0\",\"id\":{},\"result\":{{\"ok\":true}}}}", id_json));
    } else {
        send_locked(
            c, error_response(id_json, -32001,
                              "not authenticated: first send rpc.auth {\"token\": ...} (see .vf/rpc.json)",
                              VF_OK));
    }
}

void Server::tcp_loop() {
    VF_PROFILE_THREAD_NAME("rpc");
    std::vector<platform::net::Socket> socks;
    std::vector<u8> readable;
    char buf[64 * 1024];
    while (!m_stop.load()) {
        socks.clear();
        socks.push_back(m_listener);
        for (const Conn& c : m_conns) { // only this thread mutates m_conns
            socks.push_back(c.sock);
        }
        readable.assign(socks.size(), 0);
        if (!platform::net::wait_readable(socks.data(), static_cast<int>(socks.size()),
                                          reinterpret_cast<bool*>(readable.data()), 100)) {
            continue;
        }
        if (readable[0]) {
            const platform::net::Socket s = platform::net::accept(m_listener);
            if (s != platform::net::kInvalidSocket) {
                std::lock_guard lock(m_conn_mutex);
                m_conns.push_back(Conn{m_next_conn++, s, {}, false});
            }
        }
        for (usize i = 1; i < socks.size(); ++i) {
            if (!readable[i]) {
                continue;
            }
            Conn* c = nullptr;
            for (Conn& x : m_conns) {
                if (x.sock == socks[i]) {
                    c = &x;
                }
            }
            if (!c) {
                continue;
            }
            const int n = platform::net::recv(c->sock, buf, sizeof(buf));
            bool drop = n <= 0;
            if (!drop) {
                c->buf.append(buf, static_cast<usize>(n));
                usize start = 0;
                for (usize nl = c->buf.find('\n'); nl != std::string::npos; nl = c->buf.find('\n', start)) {
                    const std::string_view line = trim_cr(std::string_view(c->buf).substr(start, nl - start));
                    if (!line.empty()) {
                        handle_tcp_line(*c, line);
                    }
                    start = nl + 1;
                }
                c->buf.erase(0, start);
                drop = c->buf.size() > kMaxLine;
            }
            if (drop) {
                std::lock_guard lock(m_conn_mutex);
                platform::net::close(c->sock);
                std::erase_if(m_conns, [s = socks[i]](const Conn& x) { return x.sock == s; });
            }
        }
    }
}

void Server::stdio_loop() {
    std::string line;
    char chunk[4096];
    while (std::fgets(chunk, sizeof(chunk), stdin)) {
        line += chunk;
        if (!line.empty() && line.back() == '\n') {
            const std::string_view l = trim_cr(std::string_view(line).substr(0, line.size() - 1));
            if (!l.empty()) {
                push(Request{0, std::string(l)});
            }
            line.clear();
        }
    }
    push(Request{0, {}, true});
}

// ---------------------------------------------------------------------------------- dispatch

void process_requests(VfEngine& e, Server& server, usize max_requests) {
    Request req;
    for (usize n = 0; n < max_requests && server.pop(&req); ++n) {
        if (req.eof) {
            VF_INFO("rpc", "stdin closed: shutting down");
            e.quit = true;
            continue;
        }
        ZoneScopedN("rpc request");
        yyjson_doc* doc = yyjson_read(req.line.data(), req.line.size(), 0);
        yyjson_val* root = doc ? yyjson_doc_get_root(doc) : nullptr;
        if (!root || !yyjson_is_obj(root)) {
            server.reply(req.conn, error_response("null", -32700,
                                                  "parse error: expected one JSON object per line", VF_OK));
            yyjson_doc_free(doc);
            continue;
        }
        yyjson_val* id = yyjson_obj_get(root, "id");
        std::string id_json = "null";
        if (id) {
            usize len = 0;
            if (char* s = yyjson_val_write(id, 0, &len)) {
                id_json.assign(s, len);
                std::free(s);
            }
        }
        yyjson_val* method = yyjson_obj_get(root, "method");
        yyjson_val* params = yyjson_obj_get(root, "params");
        if (!method || !yyjson_is_str(method)) {
            server.reply(req.conn, error_response(id_json, -32600,
                                                  "invalid request: 'method' must be a string", VF_OK));
            yyjson_doc_free(doc);
            continue;
        }
        const std::string_view name(yyjson_get_str(method), yyjson_get_len(method));
        if (name == "rpc.auth") { // already authenticated (TCP) or not needed (stdio); may name the client
            yyjson_val* client = params ? yyjson_obj_get(params, "client") : nullptr;
            const std::string_view client_name =
                client && yyjson_is_str(client)
                    ? std::string_view(yyjson_get_str(client), yyjson_get_len(client))
                    : std::string_view{};
            const bool client_ok = !client || valid_client_name(client_name);
            if (client_ok && client) {
                server.set_client(req.conn, client_name);
                VF_INFO("rpc", "connection {} is client '{}': its commands have source ai:{}", req.conn,
                        client_name, client_name);
            }
            if (id && !req.silent) {
                server.reply(
                    req.conn,
                    client_ok
                        ? std::format("{{\"jsonrpc\":\"2.0\",\"id\":{},\"result\":{{\"ok\":true}}}}", id_json)
                        : error_response(id_json, -32602,
                                         "rpc.auth: 'client' must be 1..32 of [A-Za-z0-9_.-]",
                                         VF_ERR_INVALID_ARG));
            }
            yyjson_doc_free(doc);
            continue;
        }

        JsonWriter result;
        std::string error;
        const std::string_view client_name = server.client(req.conn);
        const std::string source =
            client_name.empty() ? std::string("rpc") : std::format("ai:{}", client_name);
        const VfResult r = execute_command(e, source, name, params, result, &error);
        if (id) { // requests without id are notifications: no response
            if (r == VF_OK) {
                JsonWriter w;
                w.begin_object();
                w.key("jsonrpc");
                w.string("2.0");
                w.key("id");
                w.raw(id_json);
                w.key("result");
                if (result.empty()) {
                    w.null();
                } else {
                    w.raw(result.str());
                }
                w.end_object();
                server.reply(req.conn, w.str());
            } else {
                server.reply(req.conn, error_response(id_json, jsonrpc_code(r), error, r));
            }
        }
        yyjson_doc_free(doc);
    }
}

} // namespace vf::rpc
