# Build:  make        Test:  make test        Stress the network thread:  make stress
# Sanitizers:  make asan (memory)  /  make tsan (threads)
CC      ?= cc
CFLAGS  ?= -std=gnu11 -O2 -g -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes
CPPFLAGS += -Icommon -Iclient
LDLIBS  += -lm -lpthread

COMMON  := common/protocol.c common/reliable.c common/sim.c common/util.c common/netsim.c common/input_queue.c \
           common/siphash.c common/cookie.c common/sock.c
NETCLI  := client/net_client.c
NETTHR  := client/net_thread.c client/msg_queue.c client/clock_sync.c $(NETCLI)
WORLD   := client/world.c client/interp.c client/predict.c
SERVER  := server/main.c server/udp.c server/room.c
HEADERS := $(wildcard common/*.h server/*.h client/*.h)
TESTS   := build/test_protocol build/test_cookie build/test_reliable build/test_msg_queue build/test_clock_sync build/test_world build/test_interp build/test_predict build/golden

# The desktop client needs raylib (brew install raylib / apt install libraylib-dev);
# everything else builds without it.
ifeq ($(shell pkg-config --exists raylib 2>/dev/null && echo yes),yes)
CLIENT  := build/hexfall-client
RAYLIB_CFLAGS := $(shell pkg-config --cflags raylib)
RAYLIB_LIBS   := $(shell pkg-config --libs raylib)
endif

all: build/hexfall-server build/hexfall-bot build/hexfall-netprobe $(CLIENT)

build:
	mkdir -p build

build/hexfall-server: $(SERVER) $(COMMON) $(HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(SERVER) $(COMMON) $(LDLIBS)

build/hexfall-bot: client/bot.c $(NETCLI) $(COMMON) $(HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ client/bot.c $(NETCLI) $(COMMON) $(LDLIBS)

build/hexfall-netprobe: client/netprobe.c $(NETTHR) $(COMMON) $(HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ client/netprobe.c $(NETTHR) $(COMMON) $(LDLIBS)

build/hexfall-client: client/game.c client/render.c $(WORLD) $(NETTHR) $(COMMON) $(HEADERS) | build
	$(CC) $(CPPFLAGS) $(RAYLIB_CFLAGS) $(CFLAGS) -o $@ client/game.c client/render.c $(WORLD) $(NETTHR) $(COMMON) $(RAYLIB_LIBS) $(LDLIBS)

# The Windows client, cross-compiled with MinGW-w64 (brew install mingw-w64)
# against raylib's MinGW release, unpacked anywhere:
#   make windows RAYLIB_WIN=path/to/raylib-5.5_win64_mingw-w64
# It links everything statically, so the zip needs nothing else installed.
WIN_CC  ?= x86_64-w64-mingw32-gcc
WIN_DIR := build/windows

windows: build/hexfall-windows.zip

$(WIN_DIR)/hexfall-client.exe: client/game.c client/render.c $(WORLD) $(NETTHR) $(COMMON) $(HEADERS)
	@test -f "$(RAYLIB_WIN)/lib/libraylib.a" || { echo "RAYLIB_WIN must point at the unpacked raylib-5.5_win64_mingw-w64"; exit 1; }
	mkdir -p $(WIN_DIR)
	$(WIN_CC) $(CPPFLAGS) -I"$(RAYLIB_WIN)/include" $(CFLAGS) -s -o $@ client/game.c client/render.c $(WORLD) $(NETTHR) \
	    $(COMMON) -L"$(RAYLIB_WIN)/lib" -lraylib -lopengl32 -lgdi32 -lwinmm -lws2_32 -lbcrypt -lshell32 -static -pthread -lm

$(WIN_DIR)/play.bat: client/play.bat
	mkdir -p $(WIN_DIR)
	cp $< $@

build/hexfall-windows.zip: $(WIN_DIR)/hexfall-client.exe $(WIN_DIR)/play.bat
	rm -f $@
	cd build && zip -q -r hexfall-windows.zip windows

build/test_%: tests/test_%.c $(WORLD) $(NETTHR) $(COMMON) $(HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $< $(WORLD) $(NETTHR) $(COMMON) $(LDLIBS)

build/golden: tests/golden.c $(COMMON) $(HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ tests/golden.c $(COMMON) $(LDLIBS)

# The last step checks that the browser's decoder (web/protocol.js) reads
# exactly what the C encoder writes.
test: $(TESTS)
	./build/test_protocol
	./build/test_cookie
	./build/test_reliable
	./build/test_msg_queue
	./build/test_clock_sync
	./build/test_world
	./build/test_interp
	./build/test_predict
	./build/golden build/golden.bin
	node tests/test_protocol_js.mjs build/golden.bin

# A server, bots, and network-thread probes that stall to force resyncs.
stress: all
	sh tests/stress_net.sh

asan:
	$(MAKE) clean
	$(MAKE) CFLAGS="-std=gnu11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra" all test

tsan:
	$(MAKE) clean
	$(MAKE) CFLAGS="-std=gnu11 -O1 -g -fsanitize=thread -Wall -Wextra" all build/test_msg_queue
	./build/test_msg_queue
	sh tests/stress_net.sh

clean:
	rm -rf build

.PHONY: all test stress asan tsan clean windows
