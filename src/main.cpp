#include <lottiex/LottieX.hpp>

#include <cstdlib>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <unistd.h>

void print_help() {
    std::cout << "LottieX " << lottiex::VERSION << "\nUsage: lttx <command>\n"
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
