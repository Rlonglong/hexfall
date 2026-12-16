# Hex Fall

<p align="center">
  <img src="docs/img/play.gif" width="640" alt="A round of Hex Fall: beans run across hexagonal floors that fall away behind them, dropping to the floor below">
</p>

A real-time multiplayer knockout game. Players run across three stacked floors of hexagonal tiles; every tile you step on falls away a moment later, and the last player standing wins.

The project is a study in game networking on plain sockets, with no networking libraries:

- **An authoritative server in C.** Clients only send their inputs; the server runs the simulation and decides who is where, which tile fell and who is out.
- **UDP with a hand-rolled reliability layer:** per-packet sequence numbers, a 32-bit acknowledgement history, and a retransmission timeout estimated the way TCP does it.
- **One message format for every transport.** Desktop clients use UDP; browser clients will connect through a hand-written WebSocket server. Both speak exactly the same message bytes, and the test suite checks the C and JavaScript codecs against each other.

Built as the final project for the Network Programming course at NYCU.

| The lobby | The podium |
|---|---|
| ![The lobby with 40 players: 32 play the next round and 8 wait for the one after](docs/img/lobby.jpg) | ![After a round: the top three on a podium, hopping now and then; everybody else listed beside it](docs/img/podium.gif) |
| A room takes up to 64 players. A round takes 32; whoever sits one out plays the next. | The top three on the podium; it stays up until you click. |

![The network panel during a round on a simulated bad network: 60 to 85 ms added and 3% of packets lost](docs/img/network.jpg)

*The network panel (Tab) on a simulated bad network: round-trip time and jitter, lost snapshots, how far in the past the other players are drawn, and how often the prediction of our own bean had to be corrected.*

## Status

- [x] Server: UDP transport, reliability layer, room state machine, shared simulation
- [x] Rooms of up to 64 players that take turns, 32 a round
- [x] Headless bot client, which doubles as a load generator
- [x] Fault injection (packet loss, delay, jitter) for testing and demos
- [x] Client network thread with NTP-style clock sync, stress-tested and checked with ThreadSanitizer
- [x] Desktop client (raylib), steps 1 to 3: plays a full round; other players are drawn between snapshots (no, a fixed or an adaptive delay), our own is predicted and reconciled with the server
- [x] Desktop client: network panel, lobby, podium
- [x] Windows desktop client: cross-compiled with MinGW-w64; a ready-made zip is on the [Releases](https://github.com/Rlonglong/hexfall/releases) page
- [ ] Browser client over a hand-written WebSocket server

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) explains the design; [docs/PROTOCOL.md](docs/PROTOCOL.md) specifies every message; [docs/CLIENT.md](docs/CLIENT.md) covers the desktop client.

## Install

One machine runs the server; every player runs a client. The server runs on macOS or Linux; the client on macOS, Linux and Windows. A client and a server must be built from the same version of the protocol: they refuse each other otherwise and say so.

### Windows: download

Download `hexfall-windows.zip` from the newest release on the [Releases](https://github.com/Rlonglong/hexfall/releases) page and unzip it anywhere. It holds `hexfall-client.exe`, linked statically so that nothing else has to be installed, and `play.bat`. Windows may warn about an unrecognised app the first time: choose *More info*, then *Run anyway*, and allow it through the firewall when asked.

### macOS: build

You need the Xcode command line tools (`xcode-select --install`) and [Homebrew](https://brew.sh/):

```bash
brew install raylib pkgconf
```

```bash
git clone https://github.com/Rlonglong/hexfall.git
```

```bash
cd hexfall && make
```

### Linux: build

You need a C compiler, make and pkg-config (on Debian or Ubuntu, `sudo apt install build-essential pkg-config`), and [raylib](https://www.raylib.com/) 5.5 or newer for the client: install it from your distribution if it is new enough, or build it from source as the [raylib wiki](https://github.com/raysan5/raylib/wiki/Working-on-GNU-Linux) describes. Then clone and run `make` as on macOS.

`make` puts everything in `build/`: `hexfall-server`, `hexfall-client`, `hexfall-bot` and `hexfall-netprobe`. Without raylib (found with `pkg-config`) the client is skipped and everything else still builds.

### Windows: build the zip yourself

The Windows client is cross-compiled on macOS or Linux with MinGW-w64 (`brew install mingw-w64`) against raylib's MinGW build ([raylib-5.5_win64_mingw-w64.zip](https://github.com/raysan5/raylib/releases/tag/5.5), unpacked anywhere):

```bash
make windows RAYLIB_WIN=path/to/raylib-5.5_win64_mingw-w64
```

That makes `build/hexfall-windows.zip`.

## Usage

### Start a server

```bash
./build/hexfall-server --port 8080 --min-players 2
```

It listens on UDP port 8080 and prints the addresses other machines can use to reach it. A round starts once at least `--min-players` players are connected and all who will play it are ready. On macOS, allow incoming connections when the firewall asks; elsewhere, allow UDP port 8080 through the firewall.

### Join

On the server's own machine:

```bash
./build/hexfall-client --port 8080 --name alice
```

From another machine on the same network, give one of the addresses the server printed:

```bash
./build/hexfall-client --host 192.168.0.10 --port 8080 --name bob
```

On Windows, double-click `play.bat` and type the address, the port (Enter for 8080) and your name.

In the lobby, press Enter when you are ready. The countdown starts once everybody who will play the next round is ready. When the room holds more than 32 players, the lobby marks who sits the next round out with WAIT; they need not be ready, and they watch that round and play the one after.

### Controls

| Key | Action |
|---|---|
| W A S D or the arrow keys | Move, relative to the camera |
| W twice, then hold | Sprint, from 8 to 11 units per second |
| Space | Jump; a jump keeps the speed it took off with |
| F, or left click once the mouse is held | Shove whoever is in front of you |
| Shift, or right click | Dive forward; it also steers a jump in the air |
| Click into the window, then move the mouse | Turn the camera; Esc lets the mouse go, Q and E turn without it |
| C | Switch between following your bean and watching the whole floor |
| Enter | Ready (in the lobby); with Space or a click, closes the standings after a round |
| Tab (or F1) | Network panel |
| P, I, G | Prediction on or off; how the other players are smoothed; how a late snapshot is guessed |
| N | Cycle through simulated bad networks, to watch the game cope |

### Bots and a bad network

Fill the room with ten bots, which play a reasonable game:

```bash
./build/hexfall-bot --port 8080 -n 10
```

Disturb the traffic on purpose. The server and the bot accept the same flags; the client's `--inbound` (or N during play) disturbs what it receives:

```bash
./build/hexfall-server --port 8080 --loss 10 --delay 40 --jitter 40
```

### Options

| Program | Option | What it does |
|---|---|---|
| server | `--port N` | UDP port, 8080 by default |
| server | `--min-players N` | Players needed before a round can start, 2 by default |
| server, bot | `--loss PERCENT`, `--delay MS`, `--jitter MS` | Drop and delay outgoing packets on purpose |
| client, bot | `--host H`, `--port P` | The server, 127.0.0.1:8080 by default |
| client | `--name NAME` | Your name; your system user name by default |
| client | `--interp none\|fixed\|adaptive`, `--guess keep\|let-go\|freeze`, `--predict on\|off` | Start with these techniques (I, G and P change them during play) |
| client | `--inbound DELAY:JITTER[:LOSS%]` | Disturb incoming packets |
| client | `--panel on\|off`, `--camera chase\|overview` | Start with the network panel shown or hidden, and with this camera |
| client | `--auto-ready`, `--autopilot`, `--screenshot FILE --after SEC`, `--record DIR --from SEC --for SEC` | Unattended runs: ready by itself, play by itself, save screenshots or frames for an animation |
| bot | `-n COUNT`, `--name PREFIX`, `--duration SEC` | How many bots, what they are called, how long they stay |

## Test

```bash
make test
```

It runs the unit tests in C, then checks the JavaScript codec against the C one (this last step needs Node.js). `make asan` rebuilds everything with AddressSanitizer and UndefinedBehaviorSanitizer and runs the tests again, including a fuzz pass over the message decoders. `make stress` runs a server, bots and many client network threads that stall on purpose; `make tsan` runs the threaded tests under ThreadSanitizer.

## Hosting a public server

1. Run the server on a machine with a public IP address, or behind a router you control.
2. On the router, forward **UDP** port 8080 to that machine. The browser client will additionally need a TCP port.
3. Allow the port through the host's firewall.
4. Optionally, point a DNS `A` record at the public address so clients can use a name.

Anything listening on a public port gets probed by scanners. The server drops malformed packets, caps every length it reads, and times out peers that never finish the handshake; `make asan` fuzzes the decoders. It opens a connection only once the peer has shown it receives packets at its address (an address cookie, as TCP SYN cookies do), so a forged source address can neither turn the server into an amplifier nor fill its connection slots.

What it does not protect against: packets are not encrypted, so someone who can read the traffic between a player and the server (an open Wi-Fi, say) can copy that player's session token and play as them. Session tokens (64 random bits) and cookies stop attackers who cannot see the traffic.
