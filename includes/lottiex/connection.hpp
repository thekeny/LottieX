#ifndef LOTTIEX_CONNECTION_HPP
#define LOTTIEX_CONNECTION_HPP

#pragma once

#include <cpp-httplib/httplib.h>

#include <sys/uio.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>
#include <mutex>
#include <syncstream>
#include <vector>

namespace lottiex {

using Clock = std::chrono::steady_clock;

inline void respond(httplib::Response& response, int status) {
    response.status = status;
    response.set_content(std::string(httplib::status_message(status)) + "\n", "text/plain; charset=utf-8");
}

class ResponseStream final : public httplib::Stream {
    httplib::Stream& stream;
    std::array<char, 256> header;
    std::size_t header_size = 0;
    bool defer_header = false;

    template<class Send>
    ssize_t send_ready(Send send) {
        while (true) {
            const auto count = send();
            if (count >= 0) return count;
            if (errno == EINTR) continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                error_ = httplib::Error::Write;
                return -1;
            }
            if (!stream.wait_writable()) {
                error_ = httplib::Error::Timeout;
                return -1;
            }
        }
    }

public:
    explicit ResponseStream(httplib::Stream& socket_stream) : stream(socket_stream) {}

    void coalesce_header() { defer_header = true; }

    ssize_t write(const char* data, std::size_t size) override {
        constexpr int flags = MSG_DONTWAIT | MSG_NOSIGNAL;
        if (defer_header) {
            defer_header = false;
            if (size <= header.size()) {
                std::memcpy(header.data(), data, size);
                header_size = size;
                return static_cast<ssize_t>(size);
            }
        }

        if (!header_size) return send_ready([&] { return send(socket(), data, size, flags); });

        std::string_view pending(header.data(), header_size);
        while (!pending.empty()) {
            iovec parts[] = {{const_cast<char*>(pending.data()), pending.size()}, {const_cast<char*>(data), size}};
            msghdr message{};
            message.msg_iov = parts;
            message.msg_iovlen = 2;

            const auto count = send_ready([&] { return sendmsg(socket(), &message, flags); });
            if (count <= 0) return -1;

            const auto sent = static_cast<std::size_t>(count);
            if (sent > pending.size()) {
                header_size = 0;
                return static_cast<ssize_t>(sent - pending.size());
            }
            pending.remove_prefix(sent);
        }

        header_size = 0;
        return send_ready([&] { return send(socket(), data, size, flags); });
    }

    ssize_t read(char* data, std::size_t size) override {
        const auto count = stream.read(data, size);
        if (count <= 0) error_ = stream.get_error();
        return count;
    }

    bool is_readable() const override { return stream.is_readable(); }
    bool wait_readable() const override { return stream.wait_readable(); }
    bool wait_writable() const override { return stream.wait_writable(); }
    bool is_peer_alive() const override { return stream.is_peer_alive(); }
    socket_t socket() const override { return stream.socket(); }
    time_t duration() const override { return stream.duration(); }
    void set_read_timeout(time_t sec, time_t usec) override { stream.set_read_timeout(sec, usec); }
    void set_max_timeout(time_t msec) override { stream.set_max_timeout(msec); }
    void set_read_interrupt(std::function<bool()> interrupted) override { stream.set_read_interrupt(std::move(interrupted)); }
    const char* buffered_data(std::size_t& size) const override { return stream.buffered_data(size); }
    void consume_buffered(std::size_t size) override { stream.consume_buffered(size); }

    void get_remote_ip_and_port(std::string& ip, int& port) const override { stream.get_remote_ip_and_port(ip, port); }
    void get_local_ip_and_port(std::string& ip, int& port) const override { stream.get_local_ip_and_port(ip, port); }
};

struct Connection {
    ResponseStream& stream;
    std::string id;
    Clock::time_point started;
    std::string method;
    std::string path;
    std::string upstream;
    int status = 0;
    std::size_t bytes = 0;
    bool proxied = false;

    void record(const httplib::Request& request, const httplib::Response& response) {
        method = request.method;
        path = request.target.substr(0, request.target.find('?'));
        status = response.status;
        if (request.method != "HEAD" && httplib::detail::body_allowed_for_status(status)) {
            bytes = response.body.size();
        }
    }

    void log() const {
        if (!status) return;

        static thread_local std::time_t timestamp_second = -1;
        static thread_local char timestamp[21]{};
        static thread_local std::string line;
        const auto now = std::time(nullptr);
        if (now != timestamp_second) {
            std::tm utc{};
            if (gmtime_r(&now, &utc)) std::strftime(timestamp, sizeof(timestamp), "%FT%TZ", &utc);
            timestamp_second = now;
        }

        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - started);
        const auto add_number = [](auto value) {
            char buffer[32];
            const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
            if (error == std::errc{}) line.append(buffer, end);
        };

        line.assign(timestamp);
        line.append(" request_id=").append(id).append(" method=").append(method).append(" path=").append(path);
        line.append(" status=");
        add_number(status);
        line.append(" duration_us=");
        add_number(elapsed.count());
        line.append(" bytes=");
        add_number(bytes);
        line.append(" upstream=").append(upstream.empty() ? std::string_view("-") : upstream).push_back('\n');
        std::fwrite(line.data(), 1, line.size(), stdout);
    }
};

class Listener : public httplib::Server {
    std::mutex sockets_mutex;
    std::vector<socket_t> sockets;
    const bool track_sockets;
    bool expired = false;
    std::function<void(httplib::Request&)> setup_request;
    std::atomic<unsigned long> next_id{1};

    static inline thread_local Connection* current_connection = nullptr;

    bool process_and_close_socket(socket_t socket) override {
        if (track_sockets && !attach(socket)) {
            httplib::detail::close_socket(socket);
            return false;
        }

        const auto result = serve_guarded([&] {
            return httplib::detail::process_server_socket(
                svr_sock_, socket, keep_alive_max_count_, keep_alive_timeout_sec_,
                read_timeout_sec_, read_timeout_usec_, write_timeout_sec_, write_timeout_usec_,
                [&](httplib::Stream& stream, bool close, bool& closed) {
                    ResponseStream response_stream(stream);
                    Connection data{response_stream, std::to_string(next_id.fetch_add(1, std::memory_order_relaxed)),
                                    Clock::now(), {}, {}, {}};
                    current_connection = &data;

                    const auto success = serve_guarded([&] {
                        return process_request(response_stream, {}, 0, {}, 0, close, closed, setup_request);
                    });

                    current_connection = nullptr;
                    data.log();
                    return success;
                });
        });

        if (track_sockets) detach(socket);
        httplib::detail::drain_and_close_socket(socket);
        return result;
    }

public:
    explicit Listener(std::size_t max_tracked) : track_sockets(max_tracked != 0) {
        sockets.reserve(max_tracked);
    }

    void set_request_setup(std::function<void(httplib::Request&)> setup) {
        setup_request = std::move(setup);
    }

    static Connection& connection() { return *current_connection; }

    bool attach(socket_t socket) {
        std::lock_guard lock(sockets_mutex);
        if (expired) return false;
        sockets.push_back(socket);
        return true;
    }

    void detach(socket_t socket) {
        std::lock_guard lock(sockets_mutex);
        const auto entry = std::find(sockets.begin(), sockets.end(), socket);
        if (entry != sockets.end()) {
            *entry = sockets.back();
            sockets.pop_back();
        }
    }

    void expire() {
        std::lock_guard lock(sockets_mutex);
        expired = true;

        for (const auto socket : sockets) {
            httplib::detail::shutdown_socket(socket);
        }
    }
};

}

#endif
