#ifndef LOTTIEX_STATIC_HPP
#define LOTTIEX_STATIC_HPP

#pragma once

#include <lottiex/config.hpp>
#include <lottiex/connection.hpp>

#include <fcntl.h>
#include <sys/stat.h>

#include <array>
#include <cerrno>
#include <limits>
#include <memory>

namespace lottiex {

inline bool inside_root(const std::filesystem::path& root, const std::filesystem::path& path,
                        bool visible = false) {
    auto part = path.begin();

    for (const auto& root_part : root) {
        if (part == path.end() || *part++ != root_part) return false;
    }

    if (visible) {
        for (; part != path.end(); ++part) {
            if (part->native().starts_with('.')) return false;
        }
    }

    return true;
}

struct StaticFile {
    int fd = -1;

    ~StaticFile() { if (fd >= 0) close(fd); }
};

inline std::filesystem::path canonical_file_path(const std::filesystem::path& path) {
    std::error_code error;
    auto result = std::filesystem::canonical(path, error);
    if (error == std::errc::no_such_file_or_directory || error == std::errc::not_a_directory) return {};
    if (error) throw std::filesystem::filesystem_error("canonical", path, error);
    return result;
}

inline void serve_static(const ServerConfig& config, std::string_view decoded, const httplib::Request& request,
                         httplib::Response& response, Connection& connection) {
    if (!config.static_enabled) return respond(response, 404);

    try {
        const std::filesystem::path relative(decoded.substr(1));

        for (const auto& part : relative) {
            if (part != "." && part.native().starts_with('.')) return respond(response, 404);
        }

        auto path = canonical_file_path(config.root / relative);
        if (path.empty() || !inside_root(config.root, path)) return respond(response, 404);

        auto status = std::filesystem::status(path);
        if (std::filesystem::is_directory(status)) {
            path = canonical_file_path(path / config.index);
            if (path.empty() || !inside_root(config.root, path)) return respond(response, 404);

            status = std::filesystem::status(path);
        }

        if (path == config.source || !std::filesystem::is_regular_file(status) ||
            !inside_root(config.root, path, true)) {
            return respond(response, 404);
        }

        auto file = std::make_shared<StaticFile>();
        file->fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (file->fd < 0) return respond(response, 500);

        struct stat opened{};
        if (fstat(file->fd, &opened) != 0 || opened.st_size < 0 ||
            static_cast<std::uintmax_t>(opened.st_size) > std::numeric_limits<std::size_t>::max()) {
            return respond(response, 500);
        }
        if (!S_ISREG(opened.st_mode)) return respond(response, 404);

        response.status = 200;
        response.set_content_provider(static_cast<std::size_t>(opened.st_size), mime_type(path.extension().string()),
            [file, &connection](std::size_t offset, std::size_t length, httplib::DataSink& sink) {
                std::array<char, 65536> chunk;
                const auto limit = std::min(length, chunk.size());
                ssize_t count;

                do {
                    count = pread(file->fd, chunk.data(), limit, static_cast<off_t>(offset));
                } while (count < 0 && errno == EINTR);

                if (count <= 0) return false;
                if (!sink.write(chunk.data(), static_cast<std::size_t>(count))) return false;

                connection.bytes += static_cast<std::size_t>(count);
                return true;
            });

        if (opened.st_size > 0 && request.method == "GET" && request.ranges.empty()) {
            connection.stream.coalesce_header();
        }
    } catch (const std::filesystem::filesystem_error& error) {
        std::osyncstream(std::cerr) << "request_id=" << connection.id << " static file error: "
                                    << error.code().message() << '\n';
        respond(response, 500);
    }
}

}

#endif
