# Architecture

## Principles

1. **The server is the authority.** Where everybody is, which tile fell and who is out is decided by the server alone. Clients send inputs and draw what they are told.
2. **One message format.** Desktop clients use UDP and browser clients will use WebSocket, but every message is the same bytes either way. Only the outer envelope differs.
3. **Transports are interchangeable.** The game logic (`server/room.c`) only ever calls `conn_send()` and does not know whether a connection is UDP or WebSocket.

## Layers

```
 desktop client / bot (C)                  browser client (JS, planned)
          │                                          │
 ┌────────┴──────────────┐              ┌────────────┴────────────┐
 │ UDP envelope (12 B)    │              │ WebSocket frames (TCP)   │
 │ reliability layer      │              │ hand-written, no library │
 └────────┬──────────────┘              └────────────┬────────────┘
          └────────── same messages: type | length | payload ──────────┘
                                     │
               conn_send() ── room.c (game, state machine) ── sim.c (physics)
```

## Reliable and unreliable messages

| Class | Messages | Over UDP | Over WebSocket |
|---|---|---|---|
| Reliable, ordered | HELLO, READY, BYE, WELCOME, ROOM, TILES, TILE_EVENTS, ELIMINATED, ERROR | Reliability layer: resent until acknowledged, delivered in order | Sent as is; TCP already guarantees delivery and order |
| Unreliable, newest wins | INPUT, PING, PONG, SNAPSHOT | Sent once; a lost one is simply replaced by the next | Sent as is; when the connection backs up, stale snapshots are dropped instead of queued |

The class is a property of the message type (`hf_msg_is_reliable()`), shared by both transports.

## The UDP reliability layer (`common/reliable.c`)

- **Every packet carries a sequence number,** plus the newest sequence number received from the peer and a 32-bit history of the packets before it. One packet can therefore acknowledge up to 33 of the peer's packets, and a lost acknowledgement costs nothing as long as a later packet gets through.
- **Reliable messages** ride in packets and are resent after a timeout until a packet carrying them is acknowledged. The timeout is computed like TCP's: `RTO = SRTT + 4 × RTTVAR`.
- **Every packet has its own send time,** even when it carries resent messages, so RTT samples are never ambiguous (the problem Karn's algorithm solves for TCP).
- **The receiver orders reliable messages** in a 128-message window before handing them over, and discards duplicates.
- **Unreliable messages (snapshots, inputs) are never resent.** A new snapshot arrives 33 ms later, so resending an old one would only add delay. This is how a game avoids TCP's head-of-line blocking, where one lost packet holds up everything behind it.

`tests/test_reliable.c` runs two endpoints over a simulated link with 30% loss, 20–120 ms of delay (which reorders packets) and 5% duplication; 1,900 reliable messages must all arrive exactly once and in order.

## Connections and reconnecting

- **Handshake.** A client's first packets carry session 0 and a HELLO. The server matches them by source address, replies with WELCOME carrying a random 64-bit token, and from then on the client puts the token in every packet.
- **Changing networks.** The server recognises clients by token, not by address. When a phone moves from Wi-Fi to cellular, or a NAT picks a new external port, the server sees the right token from a new address and simply updates the address.
- **Losing a connection.** After 4 seconds without a packet the connection is considered lost. The player's slot is kept for 15 seconds; a HELLO carrying the latest token within that time reclaims the same player.
- **Shutting down.** On Ctrl-C the server sends BYE to every client and waits up to a second for the acknowledgements, resending as usual. Clients learn at once that the server is gone, instead of after the 4 s timeout, and keep trying to connect until it is back.
- **Every connection gets a fresh token,** even one that reclaims a player. Packets still in flight from the old connection then carry a token nobody owns and are dropped as stale, instead of mixing their sequence numbers and acknowledgements into the new connection's reliability state.
- **Heartbeats.** The server sends every client a packet each tick (33 ms), and a playing client sends an INPUT each tick. When a client has nothing to send, for instance while its window is being dragged, it still sends a packet every 66 ms carrying acknowledgements. So no separate heartbeat message is needed, and the client's NAT mapping stays alive.

## The server loop (`server/main.c`)

One thread, one loop:

```
loop:
    poll(UDP socket, until the next tick is due)
    packets → udp_receive(): envelope → reliability layer → room_on_message()
    tick due → room_tick(): simulate one tick → udp_flush(): one packet per connection
    udp_maintain(): timeouts, closing connections
```

The game runs 30 ticks per second (`SIM_TICK_HZ`). If the loop falls far behind, it skips ticks instead of trying to catch up forever.

## Room state machine (`server/room.c`)

```
LOBBY ──enough players, the round's all ready──> COUNTDOWN ──3 s──> PLAYING ──one left──> RESULT ──5 s──> LOBBY
  ^                                                 │
  └────────────someone left or un-readied───────────┘
```

Each player is connected, disconnected but within the grace period, or removed. During a round a player is either still on the board or eliminated with a finishing place.

For the first 2 s of a round the floor holds: nothing that is stepped on starts to fall, so everybody can find their feet. While PLAYING, the ROOM message's `phase_end_tick` is the tick the floor starts to give way. Back in the lobby the board is whole again, so the lobby and the countdown already show the next round's.

## State × message tables

The server is a set of handlers: every packet, message and timer runs one to completion and nothing waits on a client. What a handler does depends on two states: the connection's (`server/udp.c`) and the room's phase (`server/room.c`).

Per connection, for every packet that arrives and every timeout:

| Connection | Packet without a valid cookie or token | Packet with a valid cookie | HELLO | READY, INPUT, PING | BYE | Timeouts |
|---|---|---|---|---|---|---|
| None | Reply with a cookie and keep nothing; an unknown token is dropped as stale | Create a connection → handshaking | — | — | — | — |
| Handshaking | Reply with a cookie | The same connection | New player, or the player its token reclaims → WELCOME and TILES → connected | Ignored | Ignored | No HELLO within 5 s, or 4 s of silence: dropped |
| Connected | — | — | Ignored: it already has a player | To the room (table below) | Slot freed at once, no grace → closing | 4 s of silence: dropped, the player kept 15 s for a reconnect |
| Closing | — | — | Ignored | Ignored | Ignored | 0.3 s, enough to acknowledge the BYE: removed |

A packet from a connected client that comes from a new address moves the connection there: the token, not the address, says who it is. On Ctrl-C every connection gets a BYE, and new cookies are no longer answered.

Per room phase, for the messages of a connected client and for the clock:

| Phase | HELLO | READY | INPUT | PING | BYE / connection lost | Tick |
|---|---|---|---|---|---|---|
| LOBBY | Joins, not ready | Ready or not; ROOM to all | Held, not simulated | PONG at once | Leaves the room / slot kept 15 s, not ready | Enough players, and all who play the next round ready → COUNTDOWN (who sits it out need not be) |
| COUNTDOWN | Joins, not ready → LOBBY if they play the round | Not ready → LOBBY if they play the round | Held, not simulated | PONG at once | Too few left → LOBBY | 3 s → PLAYING: the first 32 connected players in line are on the board, the rest watch |
| PLAYING | Joins and watches until the next round; a reconnect takes its bean back | Recorded, no effect | One per tick moves the bean | PONG at once | Falls out / bean stands still, stays on the board | Simulate; falls → ELIMINATED; one left → RESULT |
| RESULT | Joins for the next round | Cleared when the lobby returns | Ignored | PONG at once | Leaves the room / slot kept 15 s | 5 s → LOBBY: board whole, nobody ready |

A HELLO of another protocol version gets ERROR 1 in any phase, and one that finds all 64 slots taken gets ERROR 2.

The room holds 64 players and a round 32, so everybody stands in one line. A round takes the connected players at the front of it, and they go to the back once it starts: whoever sat a round out plays the next one, and whoever joins goes to the back. ROOM marks the players who sit out with the waiting flag.

## Inputs and prediction

- A client sends one INPUT per tick. Every input sample has a sequence number, and each INPUT repeats the newest four samples, so losing a packet loses no input.
- The server queues samples and consumes exactly one per tick (`common/input_queue.c`). When none is waiting, the stick and a held sprint stay as they were but a button press (jump, dive, shove) is not repeated. When a burst arrives after a stall, it skips the oldest samples but keeps any button press.
- Every snapshot tells the client which input sequence number its player was last simulated with (`ack_input`). The desktop client predicts its own player with the same queue rules and physics, and replays its inputs from that point when a snapshot arrives (see [CLIENT.md](CLIENT.md)).
- **Shoves are judged at the server's present, with no rewinding.** A shove hits whoever is in front of the shover at the tick the server uses the input. Shooters usually rewind the world to what the shooter saw, because the shooter sees everybody in the past. Here the client draws the players near its own at its own present (predicted), which is exactly that tick, so there is nothing to rewind to, and a player is never shoved from a spot they had already left on their own screen. The cost is the guess: someone who turned away within the last round trip is missed, though they looked hit.

## Moves

- **Sprint:** a held button (on the desktop, W tapped twice and held): at full tilt it goes from 8 to 11 units per second in about a third of a second; letting go, turning or a bump ends it.
- **Jump:** keeps the speed it took off with; the stick does nothing in the air.
- **Dive:** throws the bean forward at 12 units per second, on the floor the way the stick points, in the air the way it faces (once per jump, the only way to change a jump in flight). It lands on its belly, slides, and lies there for 0.5 s, stick and buttons dead, while the tiles under it start to fall.
- **Shove:** everybody within 3 units and 70 degrees either side of the way it points goes away at least 10 units per second and off their feet, so they cannot steer until they land; once a second.

The snapshot carries whether a bean is diving, lying down (with the ticks left) or shoving, since predicting anybody needs it; the cooldowns are not, as only the player's own prediction needs those and it has them from its own inputs.

## Who is who, and what an attacker can do

- **Identity is the session token**, 64 random bits from the operating system (`getentropy`), fresh for every connection and checked against the ones in use. It travels in every UDP packet, so the server recognises a player whose address changes (a phone moving from Wi-Fi to mobile data, a NAT that rebinds its port). If no secure random source is available, the server refuses connections rather than make guessable tokens. Player numbers (#1, #2, …) are labels for drawing, never accepted as identification.
- **No player learns another's address.** All traffic goes through the server, and no message carries an address.
- **Forged source addresses get nothing.** Before a connection exists the server answers only with an address cookie, the same size as the request, and keeps no state (see PROTOCOL.md). Without the cookie a connection cannot be opened, so nobody can make the server send a stream of packets to a third party, or fill its slots, without receiving at the address they claim.
- **Not covered: reading the traffic.** Nothing is encrypted. Someone on the path between a player and the server can copy the token and act as that player. Stopping that needs a key exchange and authenticated packets (as DTLS or QUIC do), which is out of scope here.

## Tiles

- When a tile is stepped on, the server broadcasts once that this tile on this floor was touched at this tick (TILE_EVENTS).
- A touched tile falls exactly 24 ticks later (0.8 s). Every client can work that out, so the whole board never needs to be sent every tick.
- New clients, and ticks where too many tiles were touched for one event message, get the whole board instead (TILES: one bit per tile, 82 bytes for all 651 tiles).

## Files

| File | Contents |
|---|---|
| `common/wire.h` | Big-endian readers and writers; running past a buffer sets a flag and never reads or writes out of bounds |
| `common/protocol.[ch]` | Message definitions, encoders, decoders |
| `common/reliable.[ch]` | The UDP reliability layer |
| `common/sim.[ch]` | Arena and physics, shared by server and clients: moving, the sprint, jumps, dives and shoves (see Moves), tiles. The velocity is all the state a sprint has |
| `common/input_queue.[ch]` | One player's inputs on the server, one per tick; shared so clients predict by the same rules |
| `common/netsim.[ch]` | Fault injection: drop and delay outgoing packets |
| `common/siphash.[ch]` | SipHash-2-4, written from the paper and checked against its test vectors |
| `common/cookie.[ch]` | Address cookies: a connection is opened only for an address that has shown it receives packets |
| `server/udp.c` | UDP transport: socket, connection table, handshake, timeouts |
| `server/room.c` | The game: lobby, rounds, eliminations |
| `client/net_client.[ch]` | Desktop networking core, shared by bots and the desktop client |
| `client/bot.c` | Headless bots, also a load generator. They shove whoever is close in front and dive when a jump falls short, and start a new session when the server goes quiet, so they survive a server restart |
| `web/protocol.js` | Browser codec, byte-for-byte compatible with the C one |

## Adding the WebSocket transport

1. `server/ws.c`: a TCP listening socket in the same `poll()` loop.
2. Per-connection receive and send buffers: TCP is a byte stream, so one `recv()` may return half a frame or several frames.
3. A minimal HTTP/1.1 handler for two requests only: `GET` for the page and its scripts, and the WebSocket upgrade handshake (`Sec-WebSocket-Accept` needs SHA-1 and Base64).
4. WebSocket framing: the three payload-length encodings, unmasking client frames, ping, pong and close.
5. A `TRANSPORT_WEBSOCKET` branch in `conn_send()`: each message becomes one binary frame; when the send buffer backs up, unreliable messages are dropped.
6. No message changes and no change to `room.c`.

## Next steps

- [x] Client network thread, channels and clock synchronisation (see [CLIENT.md](CLIENT.md))
- [x] Desktop client (raylib) on top of the network thread, drawing snapshots as they arrive
- [x] Client-side prediction of the local player, reconciled with `ack_input` (see [CLIENT.md](CLIENT.md))
- [x] Interpolation of remote players: none, fixed delay, adaptive delay (see [CLIENT.md](CLIENT.md))
- [ ] Lag compensation for jumps
- [ ] Reconnect testing with bots (HELLO with a resume token)
- [ ] Monitoring panel: RTT, resends and loss per connection
