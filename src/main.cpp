#include <lottiex/LottieX.hpp>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <sys/utsname.h>
#include <unistd.h>

constexpr std::string_view init_usage = "init [--root PATH] [--api URL] [--strip-prefix]";
constexpr std::string_view explain_usage = "explain 'METHOD /path?query' [--config PATH]";

void print_help() {
    std::cout << "LottieX " << lottiex::VERSION << "\nUsage: lttx <command>\n"
              << "  " << init_usage << "   Create lottiex.json\n"
              << "  run [--config PATH]   Start HTTP server\n"
              << "  check [--config PATH] Validate configuration\n"
              << "  " << explain_usage << "   Explain request routing\n"
              << "  info                  Show build and project information\n"
              << "  help                  Show help\n";
}

static std::string parse_os_release_value(std::string_view value) {
    const auto end = value.find_last_not_of(" \t\r");
    if (end == std::string_view::npos) return {};
    value = value.substr(0, end + 1);

    const char quote = value.front();
    if (quote == '\'' || quote == '"') {
        if (value.size() < 2 || value.back() != quote) return {};
        value.remove_prefix(1);
        value.remove_suffix(1);
    }

    std::string result;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\\' && i + 1 < value.size() && quote != '\'' &&
            (quote != '"' || std::string_view{"\\\"$`"}.find(value[i + 1]) != std::string_view::npos)) {
            ++i;
        }
        result += value[i];
    }
    return result;
}

static std::string platform_name() {
    std::ifstream release("/etc/os-release");
    if (!release) release.open("/usr/lib/os-release");

    std::string name;
    std::string version_id;
    std::string version;
    std::string pretty_name;
    for (std::string line; std::getline(release, line);) {
        const std::string_view entry = line;
        const auto separator = entry.find('=');
        if (separator == std::string_view::npos) continue;

        const auto key = entry.substr(0, separator);
        const auto value = entry.substr(separator + 1);
        if (key == "NAME") name = parse_os_release_value(value);
        if (key == "VERSION_ID") version_id = parse_os_release_value(value);
        if (key == "VERSION") version = parse_os_release_value(value);
        if (key == "PRETTY_NAME") pretty_name = parse_os_release_value(value);
    }

    if (!name.empty() && !version_id.empty()) return name + ' ' + version_id;
    if (!pretty_name.empty()) return pretty_name;
    if (!name.empty() && !version.empty()) return name + ' ' + version;
    return name.empty() ? "Linux" : name;
}

void print_info() {
#ifdef NDEBUG
    constexpr std::string_view build = "Release";
#else
    constexpr std::string_view build = "Debug";
#endif

    struct InfoRow {
        std::string_view logo;
        std::string_view label;
        std::string_view value;
    };

    auto platform = platform_name();
    struct utsname system_info {};
    if (uname(&system_info) == 0) {
        platform += " (kernel ";
        platform += system_info.release;
        platform += ')';
    }

    // Each symbol represents one pixel of public/icon.png, without the transparent margins.
    const InfoRow rows[] = {
        {" +        :",  "",           "LottieX"},
        {" + ++#+:: +", "",           "-------"},
        {"  ::+##++:",  "Version:  ", lottiex::VERSION},
        {"+ ++#@@##+ :", "Build:    ", build},
        {" ++#@@@@#+:", "Platform: ", platform},
        {": o#*OOo#O +", "License:  ", "MIT"},
        {"  :+###+++",  "Website:  ", "https://lottiex.ru"},
        {" + :+++:: +", "GitHub:   ", "https://github.com/thekeny/LottieX"},
    };
    constexpr std::size_t logo_width = 12;
    constexpr std::string_view shades = "*Oo:+#@";
    constexpr std::string_view pixel_colors[] = {
        "0;66;50", "1;97;63", "5;127;70",
        "184;189;190", "218;222;223", "240;241;242", "255;255;255",
    };

    const char* term = std::getenv("TERM");
    const char* no_color = std::getenv("NO_COLOR");
    const bool use_color = isatty(STDOUT_FILENO) && term && *term &&
                           std::string_view(term) != "dumb" && (!no_color || !*no_color);

    for (std::size_t index = 0; index < std::size(rows); ++index) {
        const auto& row = rows[index];
        for (const char pixel : row.logo) {
            if (const auto shade = shades.find(pixel); use_color && shade != std::string_view::npos) {
                std::cout << "\033[48;2;" << pixel_colors[shade] << "m  \033[0m";
            } else {
                std::cout << pixel << pixel;
            }
        }

        for (std::size_t column = row.logo.size(); column < logo_width; ++column) {
            std::cout << "  ";
        }

        std::cout << "   ";
        const bool title = index == 0 && use_color;
        if (title) std::cout << "\033[1;32m";
        std::cout << row.label << row.value;
        if (title) std::cout << "\033[0m";
        std::cout << '\n';
    }
}

void init_config(int argc, char* argv[]) {
    std::string_view root;
    std::string_view api;
    bool strip_prefix = false;

    for (int i = 2; i < argc; ++i) {
        const std::string_view option = argv[i];
        if (option == "--strip-prefix" && !strip_prefix) {
            strip_prefix = true;
            continue;
        }

        if (option == "--root" || option == "--api") {
            auto& value = option == "--root" ? root : api;
            if (value.empty() && i + 1 < argc) {
                value = argv[++i];
                if (!value.empty() && !value.starts_with("--")) continue;
            }
        }

        throw std::runtime_error("Expected: lttx " + std::string(init_usage));
    }

    if (strip_prefix && api.empty()) {
        throw std::runtime_error("--strip-prefix requires --api URL");
    }

    lottiex::Json config = {
        {"server", {{"host", "127.0.0.1"}, {"port", 8080}}},
        {"static", {{"enabled", true}, {"root", root.empty() ? "./public" : root}, {"index", "index.html"}}}
    };
    if (!api.empty()) {
        lottiex::parse_upstream(api, "upstreams.api");
        config["upstreams"] = {{"api", api}};
        config["routes"] = lottiex::Json::array({{
            {"path", "/api"}, {"match", "prefix"}, {"action", "proxy"},
            {"upstream", "api"}, {"strip_prefix", strip_prefix}
        }});
    }

    const auto contents = config.dump(4) + '\n';
    constexpr auto path = "lottiex.json";
    auto* file = std::fopen(path, "wx");
    if (!file) {
        const int error = errno;
        if (error == EEXIST) throw std::runtime_error("lottiex.json already exists");
        throw std::system_error(error, std::generic_category(), "Cannot create lottiex.json");
    }

    const auto written = std::fwrite(contents.data(), 1, contents.size(), file);
    const int closed = std::fclose(file);
    if (written != contents.size() || closed != 0) {
        std::remove(path);
        throw std::runtime_error("Cannot write lottiex.json");
    }

    std::cout << "Created lottiex.json\n";
}

void explain_request(const lottiex::ServerConfig& config, std::string_view request) {
    const auto separator = request.find(' ');
    if (separator == 0 || separator == std::string_view::npos || separator + 1 == request.size()) {
        throw std::runtime_error("Expected: lttx " + std::string(explain_usage));
    }

    const auto method = request.substr(0, separator);
    const std::string target(request.substr(separator + 1));
    if (!httplib::detail::fields::is_request_target(target) || target.find('#') != std::string::npos ||
        (!lottiex::allows_method(method, true) && method != "CONNECT" && method != "TRACE" && method != "PRI")) {
        std::cout << "400 Bad Request: invalid method or request target\n";
        return;
    }

    if (target.size() > config.max_target_bytes) {
        std::cout << "414 URI Too Long: request target exceeds server.max_target_bytes\n";
        return;
    }

    const auto* route = lottiex::match_route(config.routes, target);
    const bool proxy = lottiex::is_proxy_route(route);
    if (route) {
        std::cout << "Rule: " << (route->exact ? "exact " : "prefix ") << route->path
                  << " -> " << (proxy ? "proxy" : "static") << '\n';
    } else {
        std::cout << "Rule: default static\n";
    }

    if (!lottiex::allows_method(method, proxy)) {
        std::cout << "405 Method Not Allowed: method is not allowed for this route\n";
        return;
    }

    std::string decoded;
    if (!lottiex::decode_path(target, decoded)) {
        std::cout << "400 Bad Request: invalid request path\n";
        return;
    }

    if (proxy) {
        const auto& upstream = config.upstreams.at(route->upstream);
        std::string origin = "http://";
        origin += upstream.host.find(':') == std::string::npos ? upstream.host : "[" + upstream.host + "]";
        if (upstream.port != 80) origin += ':' + std::to_string(upstream.port);

        std::cout << "Upstream: " << route->upstream << " (" << origin << ")\n"
                  << "URL: " << origin << lottiex::upstream_target(*route, target) << '\n';
        return;
    }

    const auto result = lottiex::resolve_static(config, decoded);
    if (const auto* failure = std::get_if<lottiex::StaticFailure>(&result)) {
        std::cout << failure->status << ' ' << httplib::status_message(failure->status)
                  << ": " << failure->reason << '\n';
    } else {
        std::cout << "File: " << std::get<lottiex::ResolvedStaticFile>(result).path.string() << '\n';
    }
}

int main(int argc, char* argv[]) {
    try {
        const std::string command = argc > 1 ? argv[1] : "help";
        if (command == "help" && argc <= 2) {
            print_help();
            return 0;
        }

        if (command == "info" && argc == 2) {
            print_info();
            return 0;
        }

        if (command == "init") {
            init_config(argc, argv);
            return 0;
        }

        const bool explain = command == "explain";
        if (command != "run" && command != "check" && !explain) {
            throw std::runtime_error("Unknown command; use lttx help");
        }

        std::string path = "lottiex.json";
        const int config_option = explain ? 3 : 2;
        if (argc == config_option + 2 && std::string_view(argv[config_option]) == "--config") {
            path = argv[config_option + 1];
        } else if (argc != config_option) {
            const std::string usage = explain ? std::string(explain_usage) : command + " [--config PATH]";
            throw std::runtime_error("Expected: lttx " + usage);
        }

        auto config = lottiex::load_config(path);
        if (command == "check") {
            std::cout << "Configuration OK\n";
            return 0;
        }

        if (explain) {
            explain_request(config, argv[2]);
            return 0;
        }

        lottiex::Server(std::move(config)).run();
    } catch (const std::exception& error) {
        std::cerr << "lttx: " << error.what() << '\n';
        return 1;
    }
}
