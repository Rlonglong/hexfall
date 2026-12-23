# Hex Fall

<p align="center">
  <img src="docs/img/play.gif" width="640" alt="A round of Hex Fall: beans run across hexagonal floors that fall away behind them, dropping to the floor below">
</p>

A knockout party game for you and your friends, each on your own computer. Everybody runs across three stacked floors of hexagonal tiles; every tile you step on falls away a moment later. Run, sprint, jump, dive and shove. The last one standing wins.

Up to 64 players fit in a room, and 32 play at a time.

| The lobby | The podium |
|---|---|
| ![The lobby with 40 players: 32 play the next round and 8 wait for the one after](docs/img/lobby.jpg) | ![After a round: the top three on a podium, hopping now and then; everybody else listed beside it](docs/img/podium.gif) |

## What you need

- **One computer to host,** a Mac or a Linux machine. It can play too.
- **A computer for every player:** Windows, macOS or Linux.
- **The same network,** such as one home Wi-Fi. No internet connection is needed once the game is installed.

## Download

### Windows

1. Download **[hexfall-windows.zip](https://github.com/Rlonglong/hexfall/releases/latest/download/hexfall-windows.zip)**.
2. Right-click it, choose *Extract All*, and open the `windows` folder inside.

There is nothing to install. Windows can join a game but not host one.

### macOS

Install [Homebrew](https://brew.sh/) if you do not have it, then paste these into Terminal one at a time:

```bash
brew install raylib pkgconf
```

```bash
git clone https://github.com/Rlonglong/hexfall.git
```

```bash
cd hexfall && make
```

### Linux

You need git, a C compiler, make, pkg-config and [raylib](https://www.raylib.com/) 5.5 or newer. On Debian or Ubuntu the first four come with:

```bash
sudo apt install git build-essential pkg-config
```

If your distribution's raylib is older, [build it from source](https://github.com/raysan5/raylib/wiki/Working-on-GNU-Linux). Then run the `git clone` and `make` steps above.

## Play

### 1. Host a game

On the Mac or Linux machine, inside the `hexfall` folder:

```bash
./build/hexfall-server
```

Leave it running. It prints the address the other players need, for example `--host 192.168.0.10 --port 8080`. If the system asks whether to allow incoming connections, allow them. Press Ctrl-C to stop hosting.

### 2. Join

**On Windows,** double-click `play.bat`, then type the host's address (`192.168.0.10` in the example), press Enter for the port, and type your name. The first time, Windows may warn about an unrecognised app: choose *More info*, then *Run anyway*.

**On macOS or Linux,** open another Terminal window in the `hexfall` folder. On the hosting machine itself:

```bash
./build/hexfall-client --name alice
```

On any other machine, add the host's address:

```bash
./build/hexfall-client --host 192.168.0.10 --name bob
```

### 3. Get ready

Press **Enter** in the lobby. The round starts when at least two players are in and everybody who plays it is ready. With more than 32 in the room, the lobby marks who sits the next round out with WAIT; they watch it and play the one after.

For the first two seconds the floor holds, so find your feet. After a round, click or press Enter to leave the podium and get ready for the next one.

### Controls

| Key | What it does |
|---|---|
| W A S D or the arrow keys | Run |
| W twice, then hold | Sprint |
| Space | Jump |
| Shift, or right click | Dive forward, also in mid-air |
| F, or left click | Shove whoever is in front of you |
| Click into the window, then move the mouse | Look around; Esc gives the mouse back |
| Q and E | Look around without the mouse |
| C | Watch the whole floor, or follow yourself |
| Enter | Ready |
| Tab | Show or hide the network panel |

The mouse buttons shove and dive once you have clicked into the window. If W A S D do nothing on Windows, switch the keyboard from Chinese or another input method to English.

### Playing with bots

Not enough friends around? Add ten computer players from the hosting machine:

```bash
./build/hexfall-bot -n 10
```

## If you cannot connect

| What you see | What to do |
|---|---|
| "Connecting..." and nothing else | Check that the server is running and that you typed the address it printed. Both computers must be on the same network: two routers can hand out addresses that look alike, so compare the Wi-Fi names. Guest networks often keep computers apart. |
| Still "Connecting..." | Allow the server through the host's firewall (UDP port 8080), and turn off any VPN. |
| "Server: room is full" | All 64 places are taken. The game keeps trying and lets you in when one frees up. |
| "The server runs version … please update" | You and the host have different versions. Get the newest one on both computers. |
| "Connection lost, reconnecting..." | Wait a moment. Your place is kept for 15 seconds. |

### Playing over the internet

Forward UDP port 8080 on the host's router to the hosting machine, and give your friends your public address. The game's traffic is not encrypted, so host for people and networks you trust.

## More

- [How to build, test and tune it](docs/DEVELOPING.md): every command-line option, the test suite, building the Windows version.
- How it works: [architecture](docs/ARCHITECTURE.md), [network protocol](docs/PROTOCOL.md) and [desktop client](docs/CLIENT.md).

Hex Fall is written in C on plain UDP sockets, without a networking library. It was made for the Network Programming course at NYCU.
