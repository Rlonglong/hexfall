# Developing Hex Fall

[ARCHITECTURE.md](ARCHITECTURE.md) explains the design, [PROTOCOL.md](PROTOCOL.md) specifies every message, and [CLIENT.md](CLIENT.md) covers the desktop client.

## Build

`make` puts everything in `build/`: `hexfall-server`, `hexfall-client`, `hexfall-bot` and `hexfall-netprobe`. The client needs [raylib](https://www.raylib.com/) 5.5 or newer, found with `pkg-config`; without it the client is skipped and everything else still builds.

### The Windows client

It is cross-compiled on macOS or Linux with MinGW-w64 (`brew install mingw-w64`) against raylib's MinGW build ([raylib-5.5_win64_mingw-w64.zip](https://github.com/raysan5/raylib/releases/tag/5.5), unpacked anywhere):

```bash
make windows RAYLIB_WIN=path/to/raylib-5.5_win64_mingw-w64
```

That makes `build/hexfall-windows.zip` with `hexfall-client.exe`, linked statically so that nothing else has to be installed, and `play.bat`, which asks for the server's address and a name. The server is not ported to Windows.

## Test

```bash
make test
```

It runs the unit tests in C, then checks the JavaScript codec (`web/protocol.js`) against the C one; this last step needs Node.js.

| Target | What it does |
|---|---|
| `make asan` | Rebuilds with AddressSanitizer and UndefinedBehaviorSanitizer and runs the tests again, including a fuzz pass over the message decoders |
| `make tsan` | Runs the threaded tests under ThreadSanitizer |
| `make stress` | Runs a server, bots and many client network threads that stall on purpose |

## A bad network on purpose

The server and the bots disturb what they send; the client's `--inbound`, or N during play, disturbs what it receives. Give the flags to both sides to disturb both directions:

```bash
./build/hexfall-server --loss 10 --delay 40 --jitter 40
```

The network panel (Tab) shows how the client copes: round-trip time and jitter, lost snapshots, how far in the past the other players are drawn, and how often the prediction of our own bean had to be corrected. While playing, P turns prediction on and off, I changes how the other players are smoothed, and G how a late snapshot is guessed.

![The network panel during a round on a simulated bad network: 60 to 85 ms added and 3% of packets lost](img/network.jpg)

## Options

| Program | Option | What it does |
|---|---|---|
| server | `--port N` | UDP port, 8080 by default |
| server | `--min-players N` | Players needed before a round can start, 2 by default |
| server, bot | `--loss PERCENT`, `--delay MS`, `--jitter MS` | Drop and delay outgoing packets on purpose |
| client, bot | `--host H`, `--port P` | The server, 127.0.0.1:8080 by default |
| client | `--name NAME` | Your name; your system user name by default |
| client | `--interp none\|fixed\|adaptive`, `--guess keep\|let-go\|freeze`, `--predict on\|off` | Start with these techniques |
| client | `--inbound DELAY:JITTER[:LOSS%]` | Disturb incoming packets |
| client | `--panel on\|off`, `--camera chase\|overview` | Start with the network panel shown or hidden, and with this camera |
| client | `--auto-ready`, `--autopilot`, `--screenshot FILE --after SEC`, `--record DIR --from SEC --for SEC` | Unattended runs: ready by itself, play by itself, save screenshots or frames for an animation |
| bot | `-n COUNT`, `--name PREFIX`, `--duration SEC` | How many bots, what they are called, how long they stay |

## Exposing a server to the internet

Anything listening on a public port gets probed by scanners. The server drops malformed packets, caps every length it reads, and times out peers that never finish the handshake; `make asan` fuzzes the decoders. It opens a connection only once the peer has shown it receives packets at its address (an address cookie, as TCP SYN cookies do), so a forged source address can neither turn the server into an amplifier nor fill its connection slots.

What it does not protect against: packets are not encrypted, so someone who can read the traffic between a player and the server (an open Wi-Fi, say) can copy that player's session token and play as them. Session tokens (64 random bits) and cookies stop attackers who cannot see the traffic.
