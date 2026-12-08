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
#include <variant>

namespace lottiex {

inline bool inside_root(const std::filesystem::path &root,
                        const std::filesystem::path &path,
                        bool visible = false) {
  auto part = path.begin();

  for (const auto &root_part : root) {
    if (part == path.end() || *part++ != root_part)
      return false;
  }

  if (visible) {
    for (; part != path.end(); ++part) {
      if (part->native().starts_with('.'))
        return false;
    }
  }

  return true;
}

struct StaticFile {
  int fd = -1;

  ~StaticFile() {
    if (fd >= 0)
      close(fd);
  }
};

struct ResolvedStaticFile {
  std::filesystem::path path;
  std::shared_ptr<StaticFile> file;
  std::size_t size;
};

struct StaticFailure {
  int status;
  std::string_view reason;
};

inline std::filesystem::path
canonical_file_path(const std::filesystem::path &path) {
  std::error_code error;
  auto result = std::filesystem::canonical(path, error);
  if (error == std::errc::no_such_file_or_directory ||
      error == std::errc::not_a_directory)
    return {};
  if (error)
    throw std::filesystem::filesystem_error("canonical", path, error);
  return result;
}

inline std::variant<ResolvedStaticFile, StaticFailure>
resolve_static(const ServerConfig &config, std::string_view decoded) {
  if (!config.static_enabled)
    return StaticFailure{404, "static serving is disabled"};

  const std::filesystem::path relative(decoded.substr(1));

  for (const auto &part : relative) {
    if (part != "." && part.native().starts_with('.')) {
      return StaticFailure{
          404, "path contains a hidden component or parent traversal"};
    }
  }

  auto path = canonical_file_path(config.root / relative);
  if (path.empty())
    return StaticFailure{404, "path does not exist"};
  if (!inside_root(config.root, path))
    return StaticFailure{404, "path is outside the static root"};

  auto status = std::filesystem::status(path);
  if (std::filesystem::is_directory(status)) {
    path = canonical_file_path(path / config.index);
    if (path.empty())
      return StaticFailure{404, "directory index does not exist"};
    if (!inside_root(config.root, path))
      return StaticFailure{404, "directory index is outside the static root"};

    status = std::filesystem::status(path);
  }

  if (path == config.source)
    return StaticFailure{404, "path is the active configuration file"};
  if (!inside_root(config.root, path, true))
    return StaticFailure{404, "resolved path contains a hidden component"};
  if (!std::filesystem::is_regular_file(status))
    return StaticFailure{404, "path is not a regular file"};

  auto file = std::make_shared<StaticFile>();
  file->fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (file->fd < 0)
    return StaticFailure{500, "cannot open the static file"};

  struct stat opened{};
  if (fstat(file->fd, &opened) != 0 || opened.st_size < 0 ||
      static_cast<std::uintmax_t>(opened.st_size) >
          std::numeric_limits<std::size_t>::max()) {
    return StaticFailure{500, "cannot determine the static file size"};
  }
  if (!S_ISREG(opened.st_mode))
    return StaticFailure{404, "path is not a regular file"};

  return ResolvedStaticFile{std::move(path), std::move(file),
                            static_cast<std::size_t>(opened.st_size)};
}

inline void serve_static(const ServerConfig &config, std::string_view decoded,
                         const httplib::Request &request,
                         httplib::Response &response, Connection &connection) {
  try {
    const auto result = resolve_static(config, decoded);
    if (const auto *failure = std::get_if<StaticFailure>(&result)) {
      return respond(response, failure->status);
    }

    const auto &[path, file, size] = std::get<ResolvedStaticFile>(result);
    response.status = request.ranges.empty() || size == 0 ? 200 : 206;
    response.set_content_provider(
        size, mime_type(path.extension().string()),
        [file, &connection](std::size_t offset, std::size_t length,
                            httplib::DataSink &sink) {
          std::array<char, 65536> chunk;
          const auto limit = std::min(length, chunk.size());
          ssize_t count;

          do {
            count = pread(file->fd, chunk.data(), limit,
                          static_cast<off_t>(offset));
          } while (count < 0 && errno == EINTR);

          if (count <= 0)
            return false;
          if (!sink.write(chunk.data(), static_cast<std::size_t>(count)))
            return false;

          connection.bytes += static_cast<std::size_t>(count);
          return true;
        });

    if (size > 0 && request.method == "GET" && request.ranges.empty()) {
      connection.stream.coalesce_header();
    }
  } catch (const std::filesystem::filesystem_error &error) {
    std::osyncstream(std::cerr)
        << "request_id=" << connection.id
        << " static file error: " << error.code().message() << '\n';
    respond(response, 500);
  }
}

} // namespace lottiex

#endif
