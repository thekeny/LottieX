#include <lottiex/LottieX.hpp>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>

constexpr std::string_view init_usage = "init [--root PATH] [--api URL] [--strip-prefix]";

void print_help() {
    std::cout << "LottieX " << lottiex::VERSION << "\nUsage: lttx <command>\n"
              << "  " << init_usage << "   Create lottiex.json\n"
              << "  run [--config PATH]   Start HTTP server\n"
              << "  check [--config PATH] Validate configuration\n"
              << "  info                  Show build and project information\n"
              << "  help                  Show help\n";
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
    // Each symbol represents one pixel of public/icon.png, without the transparent margins.
    constexpr InfoRow rows[] = {
        {" +        :",  "",           "LottieX"},
        {" + ++#+:: +", "",           "-------"},
        {"  ::+##++:",  "Version:  ", lottiex::VERSION},
        {"+ ++#@@##+ :", "Build:    ", build},
        {" ++#@@@@#+:", "Platform: ", "Linux"},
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

        if (command != "run" && command != "check") {
            throw std::runtime_error("Unknown command; use lttx help");
        }

        std::string path = "lottiex.json";
        if (argc == 4 && std::string(argv[2]) == "--config") {
            path = argv[3];
        } else if (argc != 2) {
            throw std::runtime_error("Expected: lttx " + command + " [--config PATH]");
        }

        auto config = lottiex::load_config(path);
        if (command == "check") {
            std::cout << "Configuration OK\n";
            return 0;
        }

        lottiex::Server(std::move(config)).run();
    } catch (const std::exception& error) {
        std::cerr << "lttx: " << error.what() << '\n';
        return 1;
    }
}
