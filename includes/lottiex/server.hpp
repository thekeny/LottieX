#ifndef LOTTIEX_SERVER_HPP
#define LOTTIEX_SERVER_HPP

#pragma once

#include <lottiex/LottieX.hpp>
#include <lottiex/config.hpp>
#include <lottiex/proxy.hpp>
#include <lottiex/static.hpp>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <pthread.h>
#include <syncstream>
#include <thread>
#include <vector>

namespace lottiex {

class Server {
    ServerConfig config;
    std::mutex requests_mutex;
    std::atomic<std::size_t> pending_requests = 0;
    bool draining = false;
    Listener server;
    class RequestQueue : public httplib::TaskQueue {
        Server& owner;
        std::vector<std::function<void()>> jobs;
        std::vector<std::jthread> workers;
        std::condition_variable ready;
        std::size_t head = 0;
        std::size_t queued = 0;
        bool closed = false;

        void work() {
            while (true) {
                std::function<void()> job;
                {
                    std::unique_lock lock(owner.requests_mutex);
                    ready.wait(lock, [this] { return queued || closed; });
                    if (!queued) return;

                    job = std::move(jobs[head]);
                    head = (head + 1) % jobs.size();
                    --queued;
                }

                struct Completion {
                    Server& owner;

                    ~Completion() { --owner.pending_requests; }
                } completion{owner};

                job();
            }
        }

    public:
        explicit RequestQueue(Server& server) : owner(server), jobs(server.config.queue) {
            workers.reserve(server.config.workers);
            try {
                for (unsigned i = 0; i < server.config.workers; ++i) {
                    workers.emplace_back([this] { work(); });
                }
            } catch (...) {
                shutdown();
                throw;
            }
        }

        ~RequestQueue() override { shutdown(); }

        bool enqueue(std::function<void()> job) override {
            {
                std::lock_guard lock(owner.requests_mutex);
                if (owner.draining || closed || queued == jobs.size()) return false;

                jobs[(head + queued) % jobs.size()] = std::move(job);
                ++queued;
                ++owner.pending_requests;
            }

            ready.notify_one();
            return true;
        }

        void shutdown() override {
            {
                std::lock_guard lock(owner.requests_mutex);
                if (closed) return;
                closed = true;
            }

            ready.notify_all();
            workers.clear();
        }
    };

    void handle(const httplib::Request& request, httplib::Response& response) {
        auto& connection = Listener::connection();
        response.set_header("X-Request-Id", connection.id);

        if (request.version != "HTTP/1.1" || request.get_header_value_count("Host") != 1 ||
            request.get_header_value_count("Content-Length") > 1 ||
            (request.has_header("Transfer-Encoding") && request.has_header("Content-Length"))) {
            return respond(response, 400);
        }

        if (request.target.size() > config.max_target_bytes) return respond(response, 414);

        std::size_t header_bytes = 0;
        for (const auto& [name, value] : request.headers) {
            header_bytes += name.size() + value.size() + 4;
        }

        if (header_bytes > config.max_header_bytes) return respond(response, 431);

        const auto target = std::string_view(request.target).substr(0, request.target.find('?'));
        const auto* route = match_route(config.routes, target);
        const bool proxy = route && !route->upstream.empty();

        if (!proxy && (request.has_header("Transfer-Encoding") ||
            (request.has_header("Content-Length") && request.get_header_value("Content-Length") != "0"))) {
            return respond(response, 400);
        }

        const bool read = request.method == "GET" || request.method == "HEAD";
        const bool api_method = request.method == "POST" || request.method == "PUT" ||
            request.method == "PATCH" || request.method == "DELETE" || request.method == "OPTIONS";

        if (!read && !(proxy && api_method)) {
            response.set_header("Allow", proxy ? "GET, HEAD, POST, PUT, PATCH, DELETE, OPTIONS" : "GET, HEAD");
            return respond(response, 405);
        }

        std::string decoded;
        if (!decode_path(request.target, decoded)) return respond(response, 400);

        if (proxy) return proxy_request(server, config, *route, request, response, connection);

        serve_static(config, decoded, request, response, connection);
    }

public:
    explicit Server(ServerConfig settings) : config(std::move(settings)),
        server(config.upstreams.empty() ? 0 : 2 * config.workers) {
        server.new_task_queue = [this] { return new RequestQueue(*this); };

        server.set_socket_options([](socket_t socket) {
            httplib::set_socket_opt(socket, SOL_SOCKET, SO_REUSEADDR, 1);
            httplib::set_socket_opt(socket, IPPROTO_TCP, TCP_DEFER_ACCEPT, 1);
        });

        server.set_address_family(config.host.find(':') == std::string::npos ? AF_INET : AF_INET6);
        server.set_default_headers({{"Server", "LottieX"}});

        server.set_read_timeout(config.client_read_seconds);
        server.set_write_timeout(config.client_write_seconds);
        server.set_keep_alive_max_count(1);

        server.set_request_setup([this](httplib::Request& request) {
            if (request.ranges.empty()) return;

            const auto target = std::string_view(request.target).substr(0, request.target.find('?'));
            const auto* route = match_route(config.routes, target);
            if (route && !route->upstream.empty()) request.ranges.clear();
        });

        server.set_pre_routing_handler([this](const httplib::Request& request, httplib::Response& response) {
            handle(request, response);
            if (response.status < 400) Listener::connection().record(request, response);
            return httplib::Server::HandlerResponse::Handled;
        });

        server.set_error_handler([](const httplib::Request& request, httplib::Response& response) {
            auto& connection = Listener::connection();
            if (!response.has_header("X-Request-Id")) response.set_header("X-Request-Id", connection.id);
            if (!connection.proxied && response.body.empty()) respond(response, response.status);
            connection.record(request, response);
        });

        server.set_exception_handler([](const httplib::Request&, httplib::Response& response, std::exception_ptr) {
            std::osyncstream(std::cerr) << "request_id=" << Listener::connection().id << " request handler failed\n";
            respond(response, 500);
        });
    }

    void run() {
        sigset_t signals, previous;
        sigemptyset(&signals);
        sigaddset(&signals, SIGINT);
        sigaddset(&signals, SIGTERM);

        if (pthread_sigmask(SIG_BLOCK, &signals, &previous) != 0) {
            throw std::runtime_error("Cannot block termination signals");
        }

        struct RestoreMask {
            sigset_t previous;

            ~RestoreMask() { pthread_sigmask(SIG_SETMASK, &previous, nullptr); }
        } restore{previous};

        if (!server.bind_to_port(config.host, config.port)) {
            throw std::runtime_error("Cannot listen on " + config.host + ':' + std::to_string(config.port));
        }

        std::atomic<bool> stopping = false;
        std::jthread signal_thread;

        try {
            signal_thread = std::jthread([this, signals, &stopping](std::stop_token token) {
                auto deadline = Clock::time_point::max();

                while (!token.stop_requested()) {
                    const timespec timeout{0, 100000000};
                    const int signal = sigtimedwait(&signals, nullptr, &timeout);

                    if (signal == SIGINT || signal == SIGTERM) {
                        if (!stopping && !config.upstreams.empty()) {
                            deadline = Clock::now() + std::chrono::seconds(config.drain_seconds);
                        }

                        stopping = true;
                        std::lock_guard lock(requests_mutex);
                        draining = true;
                    } else if (signal < 0 && errno != EAGAIN && errno != EINTR) {
                        std::osyncstream(std::cerr) << "Signal wait failed\n";
                        server.stop();
                        return;
                    }

                    if (stopping) {
                        std::lock_guard lock(requests_mutex);
                        if (pending_requests == 0) {
                            server.stop();
                            return;
                        }

                        if (Clock::now() >= deadline) {
                            server.expire();
                            deadline = Clock::time_point::max();
                        }
                    }
                }
            });

            std::cout << "LottieX " << VERSION << " listening on " << config.host << ':' << config.port << std::endl;
            const bool success = server.listen_after_bind();

            if (!success && !stopping) throw std::runtime_error("HTTP server failed");
        } catch (...) {
            server.stop();
            throw;
        }
    }
};

}

#endif
