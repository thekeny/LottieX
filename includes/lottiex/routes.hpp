#ifndef LOTTIEX_ROUTES_HPP
#define LOTTIEX_ROUTES_HPP

#pragma once

#include <lottiex/http.hpp>
#include <nlohmann/json.hpp>

#include <arpa/inet.h>

#include <charconv>
#include <map>
#include <optional>
#include <stdexcept>
#include <vector>

namespace lottiex {

using Json = nlohmann::json;

[[noreturn]] inline void invalid_field(std::string_view field,
                                       std::string_view expected) {
  throw std::runtime_error("Invalid configuration field: " +
                           std::string(field.empty() ? "$" : field) +
                           " (expected " + std::string(expected) + ")");
}

inline std::string config_member_path(const std::string &parent,
                                      const std::string &key) {
  if (key.empty() ||
      key.find_first_not_of(
          "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
          std::string::npos) {
    return (parent.empty() ? "$" : parent) + "[" + Json(key).dump() + "]";
  }

  return parent.empty() ? key : parent + "." + key;
}

inline void check_fields(const Json &value, const std::string &field,
                         std::initializer_list<std::string_view> allowed) {
  if (!value.is_object())
    invalid_field(field, "a JSON object");

  for (auto it = value.begin(); it != value.end(); ++it) {
    if (std::find(allowed.begin(), allowed.end(), it.key()) == allowed.end()) {
      std::string expected = "one of these field names";
      std::string_view separator = " ";
      for (const auto key : allowed) {
        expected += separator;
        expected += key;
        separator = ", ";
      }
      invalid_field(config_member_path(field, it.key()), expected);
    }
  }
}

template <class T>
T config_field(const Json &value, const char *key, const std::string &field,
               std::string_view expected) {
  const auto entry = value.find(key);
  if (entry == value.end())
    invalid_field(field, expected);

  try {
    return entry->get<T>();
  } catch (const Json::exception &) {
    invalid_field(field, expected);
  }
}

inline unsigned config_number(const Json &value, const char *key,
                              const std::string &field, unsigned minimum,
                              unsigned maximum,
                              std::optional<unsigned> fallback = {}) {
  const auto number = value.find(key);
  if (number == value.end() && fallback)
    return *fallback;
  if (number == value.end() || !number->is_number_integer() ||
      *number < minimum || *number > maximum) {
    invalid_field(field, "an integer from " + std::to_string(minimum) + " to " +
                             std::to_string(maximum));
  }

  return number->get<unsigned>();
}

inline bool numeric_ip(const std::string &host) {
  in_addr ipv4{};
  in6_addr ipv6{};

  return host.find('\0') == std::string::npos &&
         (inet_pton(AF_INET, host.c_str(), &ipv4) == 1 ||
          inet_pton(AF_INET6, host.c_str(), &ipv6) == 1);
}

struct Upstream {
  std::string host;
  unsigned port = 80;
};

struct Route {
  std::string path;
  bool exact;
  std::string upstream;
  bool strip_prefix = false;
};

inline Upstream parse_upstream(std::string_view url, const std::string &field) {
  constexpr auto origin = "an HTTP origin such as http://backend:8000";
  if (!url.starts_with("http://"))
    invalid_field(field, origin);

  url.remove_prefix(7);
  if (url.ends_with('/'))
    url.remove_suffix(1);

  const bool ipv6 = url.starts_with('[');
  const auto end = ipv6 ? url.find(']') : url.find(':');
  if (ipv6 && end == std::string_view::npos)
    invalid_field(field, "an IPv6 address in brackets");

  const auto host = ipv6 ? url.substr(1, end - 1) : url.substr(0, end);
  if (host.empty())
    invalid_field(field, origin);

  Upstream upstream{std::string(host)};
  if (ipv6) {
    if (host.find(':') == std::string_view::npos ||
        !numeric_ip(upstream.host)) {
      invalid_field(field, "an IPv6 address in brackets");
    }
  } else if (host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOP"
                                    "QRSTUVWXYZ0123456789.-") !=
             std::string_view::npos) {
    invalid_field(field, origin);
  }

  const auto suffix = end == std::string_view::npos ? std::string_view{}
                                                    : url.substr(end + ipv6);
  if (!suffix.empty()) {
    if (suffix.front() != ':')
      invalid_field(field, origin);

    const auto last = suffix.data() + suffix.size();
    const auto parsed = std::from_chars(suffix.data() + 1, last, upstream.port);
    if (parsed.ec != std::errc{} || parsed.ptr != last || upstream.port < 1 ||
        upstream.port > 65535) {
      invalid_field(field, "an HTTP origin with a port from 1 to 65535");
    }
  }

  return upstream;
}

inline std::vector<Route>
load_routes(const Json &json,
            const std::map<std::string, Upstream> &upstreams) {
  std::vector<Route> routes;
  if (!json.contains("routes"))
    return routes;

  const auto &entries = json.at("routes");
  if (!entries.is_array())
    invalid_field("routes", "a JSON array of route objects");

  for (std::size_t i = 0; i < entries.size(); ++i) {
    const auto &entry = entries[i];
    const auto field = "routes[" + std::to_string(i) + "]";
    check_fields(entry, field,
                 {"path", "match", "action", "upstream", "strip_prefix"});

    constexpr auto match_values = "the string 'exact' or 'prefix'";
    constexpr auto action_values = "the string 'static' or 'proxy'";
    const auto path = config_field<std::string>(entry, "path", field + ".path",
                                                "a JSON string");
    const auto match = config_field<std::string>(
        entry, "match", field + ".match", match_values);
    const auto action = config_field<std::string>(
        entry, "action", field + ".action", action_values);

    if (match != "exact" && match != "prefix")
      invalid_field(field + ".match", match_values);
    if (action != "static" && action != "proxy")
      invalid_field(field + ".action", action_values);

    std::string decoded;
    if (!decode_path(path, decoded) ||
        path.find_first_of("?# ") != std::string::npos) {
      invalid_field(field + ".path", "a valid escaped URL path starting with "
                                     "'/' without a query or fragment");
    }
    if (match == "prefix" && path.size() > 1 && path.ends_with('/')) {
      invalid_field(field + ".path",
                    "'/' or a prefix path without a trailing slash");
    }

    Route route{path, match == "exact", {}};

    if (action == "proxy") {
      constexpr auto upstream_name =
          "the string name of an entry in 'upstreams'";
      route.upstream = config_field<std::string>(
          entry, "upstream", field + ".upstream", upstream_name);
      if (!upstreams.contains(route.upstream))
        invalid_field(field + ".upstream", upstream_name);

      if (entry.contains("strip_prefix")) {
        route.strip_prefix = config_field<bool>(
            entry, "strip_prefix", field + ".strip_prefix", "a JSON boolean");
        if (route.strip_prefix && (route.exact || path == "/")) {
          invalid_field(field + ".strip_prefix",
                        "false unless the route is a prefix other than '/'");
        }
      }
    } else if (entry.contains("upstream") || entry.contains("strip_prefix")) {
      invalid_field(
          field + (entry.contains("upstream") ? ".upstream" : ".strip_prefix"),
          "the field to be omitted for action 'static'");
    }

    for (const auto &existing : routes) {
      if (existing.exact == route.exact && existing.path == path) {
        invalid_field(field + ".path", "a unique path for this match type");
      }
    }

    routes.push_back(std::move(route));
  }

  std::stable_sort(routes.begin(), routes.end(),
                   [](const Route &a, const Route &b) {
                     if (a.exact != b.exact)
                       return a.exact;
                     return a.path.size() > b.path.size();
                   });

  return routes;
}

inline const Route *match_route(const std::vector<Route> &routes,
                                std::string_view target) {
  const auto path = target.substr(0, target.find('?'));
  for (const auto &route : routes) {
    if (path == route.path)
      return &route;
    if (!route.exact &&
        (route.path == "/" ||
         (path.starts_with(route.path) && path[route.path.size()] == '/'))) {
      return &route;
    }
  }

  return nullptr;
}

inline bool is_proxy_route(const Route *route) {
  return route && !route->upstream.empty();
}

inline bool allows_method(std::string_view method, bool proxy) {
  return method == "GET" || method == "HEAD" ||
         (proxy && (method == "POST" || method == "PUT" || method == "PATCH" ||
                    method == "DELETE" || method == "OPTIONS"));
}

} // namespace lottiex

#endif
