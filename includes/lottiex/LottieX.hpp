#ifndef LOTTIEX_INCLUDES
#define LOTTIEX_INCLUDES

#pragma once

namespace lottiex {

inline constexpr const char *VERSION = "0.2.1";

}

#include <lottiex/config.hpp>
#include <lottiex/http.hpp>
// The server's startup message uses VERSION, so declare it before including
// server.hpp.
#include <lottiex/server.hpp>

#endif
