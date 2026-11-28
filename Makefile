CXX ?= g++
MODE ?= release
CPPFLAGS += -Iincludes
CXXFLAGS += -std=c++20 -Wall -Wextra -Wpedantic -pthread

ifeq ($(MODE),debug)
	CXXFLAGS += -O0 -g
else
	CXXFLAGS += -O2 -DNDEBUG
endif

.PHONY: all release debug website serve-website clean FORCE

all: release

release:
	$(MAKE) MODE=release build/lttx

debug:
	$(MAKE) MODE=debug build/lttx

website:
	npm --prefix website run build
	install -m 644 scripts/install.sh website/dist/install.sh

serve-website: website release
	exec ./build/lttx run --config website/lottiex.json

build/lttx: build/$(MODE)/main.o FORCE
	$(CXX) $(CXXFLAGS) $< -o $@

build/$(MODE)/main.o: src/main.cpp
	@test -f includes/cpp-httplib/httplib.h -a -f includes/nlohmann/json.hpp || (echo 'Missing bundled headers under includes/. Restore them from the LottieX repository.' >&2; exit 1)
	mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

-include build/$(MODE)/main.d

clean:
	rm -rf build/release build/debug build/lttx

