# Protocol (version 4)

The C implementation is in `common/protocol.[ch]` and the browser one in `web/protocol.js`. `make test` checks that they agree byte for byte: the C side writes every message type, the JavaScript side decodes them field by field, and the client-to-server messages are re-encoded in JavaScript and compared byte by byte.

## Conventions

- Every multi-byte field is **big-endian** (network byte order). JavaScript's `DataView` reads big-endian by default.
- No floating point on the wire. Positions and velocities are `int16` in hundredths of a unit (`HF_POS_SCALE`); facing is a `u16` where 65536 is a full turn; stick axes are `int8` from -127 to 127.
- Strings are a `u8` byte length followed by UTF-8 bytes. Player names are at most 24 bytes; the server strips control characters and any character cut in half by the limit.
- Decoders ignore trailing bytes after the fields they know, so a later version can append fields to a message and older clients still read it.

## Messages

```
u8 type | u16 payload length | payload
```

The same message can travel in a UDP packet or a WebSocket binary frame. A packet or frame may carry several messages back to back.

## UDP envelope (UDP only)

```
u16 magic 0x4846 ("HF") | u8 protocol version | u8 flags | u64 session
```

`flags` bit 0 (`HF_UDP_COOKIE`): the session field holds an address cookie, not a session token. Every packet before WELCOME has it set; every packet after has `flags` 0 and the session token from WELCOME.

`flags` bit 1 (`HF_UDP_VERSION`): "the version in this envelope is the one I speak, not yours". The first four bytes (magic, version, flags) mean the same in every version, so a server that receives a whole envelope of another version answers with an envelope alone (12 bytes, never more than it received) of its own version with this bit set. The client tells its player that the server runs another version and that the game needs updating; a bot says so and stops.

followed by the reliability header (10 bytes):

```
u16 seq | u8 flags (bit 0: the ack fields are valid) | u16 ack | u32 ack_bits | u8 reliable count n
n × ( u16 reliable message id | message )
unreliable messages up to the end of the packet
```

- `ack` is the newest packet received; bit `i` of `ack_bits` means packet `ack - 1 - i` was received too.
- Packets are at most 1200 bytes (`HF_MAX_PACKET`) to stay below common path MTUs and avoid IP fragmentation.
- WebSocket connections skip this layer: TCP already guarantees delivery and order.

## UDP handshake: an address cookie first

A UDP source address can be forged. So the server keeps nothing for an address, and sends it no more than it received, until the address has shown that it receives packets:

1. Client → server: an envelope alone, `flags` = cookie, session 0 (12 bytes).
2. Server → client: an envelope alone, `flags` = cookie, the cookie in the session field (12 bytes). The server stores nothing.
3. Client → server: packets with `flags` = cookie and the cookie, carrying the reliability header and HELLO. Only now, for a cookie it can verify, does the server open a connection. A missing, stale or wrong cookie gets a fresh one instead (12 bytes again), which the client then uses.
4. Server → client: WELCOME with the session token, the board, and so on. From here on `flags` is 0 and the session field holds the token.

The cookie is `u16 time slot | top 48 bits of SipHash-2-4(key, address ‖ port ‖ time slot)`, with 10 s time slots, the address as 16 bytes (IPv4 as `::ffff:a.b.c.d`), and a random 128-bit key the server makes whenever it starts. A cookie is good in its own slot and the next one, 10 to 20 s; the server works it out again rather than remembering it, as TCP SYN cookies do. A forged source address therefore gets at most one 12-byte packet per 12-byte packet sent in its name, and cannot take a connection slot. Packets with neither a cookie nor a session token are dropped without an answer.

## Client → server

| Type | Name | Channel | Payload |
|---|---|---|---|
| 1 | HELLO | reliable | `u16 version`, `u8 kind` (0 desktop, 1 phone, 2 bot), `u64 resume_token` (0 for a new player, the old token to reclaim a slot), `str name` |
| 2 | READY | reliable | `u8 ready` |
| 3 | INPUT | unreliable | `u8 n` (at most 4, newest first), each: `u16 seq`, `i8 mx`, `i8 mz`, `u8 buttons` (pressed since the previous sample: 1 jump, 2 dive, 4 shove; held: 8 sprint) |
| 4 | PING | unreliable | `u32 client_ms` |
| 5 | BYE | reliable | `u8 reason` (0 leaving, 1 the server is shutting down) |

Names are unique in a room: if `alice` is taken, the server calls the next one `alice 2`, and ROOM carries the name it chose.

`mx` and `mz` are a direction in world space. A client converts "stick up" to "the way the camera faces" before sending.

BYE goes both ways. A client says it when the player quits; in a round, that counts as falling out, and the slot is freed at once instead of being kept for a reconnect. The server says it, with reason 1, to every client when it shuts down, and waits up to a second for the acknowledgements. Clients then find out at once rather than after the 4 s timeout, and keep trying to connect until the server is back.

## Server → client

| Type | Name | Channel | Payload |
|---|---|---|---|
| 64 | WELCOME | reliable | `u64 token` (this connection's session id; send the latest one in HELLO to reclaim the player), `u16 player_id`, `u8 color`, `u8 tick_hz`, `u32 server_ms`, `u32 tick` |
| 65 | PONG | unreliable | `u32 client_ms` (echoed), `u32 server_ms` |
| 66 | ROOM | reliable | `u8 phase`, `u32 tick`, `u32 phase_end_tick`, `u8 total`, `u8 first`, `u8 n`, each player: `u16 id`, `u8 color`, `u8 flags` (1 ready, 2 alive, 4 connected, 8 waiting: sits this round out, or in the lobby the next one), `u8 place` (1 is the winner, 0 still playing or not placed), `str name` |
| 67 | SNAPSHOT | unreliable | `u32 tick`, `u16 ack_input`, `u8 n`, each player: `u16 id`, `i16 x, y, z, vx, vy, vz`, `u16 facing`, `u8 flags` (1 grounded, 2 alive, 4 diving, 8 lying down after a dive, 16 shoving), `u8 layer`, `u8 move_ticks` (lying down: ticks until it is back on its feet) |
| 68 | TILES | reliable | `u32 tick`, `u8 layers`, `u8 ring`, `u16 bitmap length`, `bitmap`, `u8 n`, each tile: `u8 layer`, `i8 q`, `i8 r`, `u32 touch_tick` |
| 69 | TILE_EVENTS | reliable | `u32 tick`, `u8 n`, each tile: `u8 layer`, `i8 q`, `i8 r` |
| 70 | ELIMINATED | reliable | `u16 player_id`, `u8 place`, `u32 tick` |
| 71 | ERROR | reliable | `u8 code` (1 version mismatch, 2 room full, 3 kicked), `str text` |

- Phases: 0 lobby, 1 countdown, 2 playing, 3 result.
- Version 2 added the dive and shove buttons and the snapshot's move state; version 3, the address cookie and the version notice above; version 4, the sprint button and a room larger than one round. The envelope carries the version, so a client of another version is turned away, and from version 3 on it is told why.
- A room holds up to 64 players and a round up to 32. Everybody stands in one line: a round takes the connected players at the front of it, and they go to the back once it starts, so whoever sat a round out plays the next one. The 33rd and later players watch the round and carry the waiting flag.
- ROOM lists players `first` to `first + n - 1` of `total`. Up to 32 fit in one message, so a larger room goes out as several ROOM messages queued together; the reliable channel delivers them in order, and a client writes each over its stretch of the list.
- `phase_end_tick` in ROOM: in the countdown, the tick the round starts; in the result, the tick the lobby comes back; while playing, the tick the floor starts to give way (before it, nothing is touched); 0 otherwise.
- The server answers a PING in a packet of its own right away rather than at the next tick, so that `server_ms` is read and sent at the same moment and the round trip stays symmetric.
- `ack_input` in SNAPSHOT is the INPUT sequence number this client's player was simulated with on that tick; a predicting client replays its inputs after it.

## The arena

- Three floors, each a hexagon of radius 8 made of 217 hexes (`SIM_TILES`), addressed with axial coordinates `(q, r)`.
- **Canonical tile order:** q from -8 to 8, and for each q, r ascending over the tiles inside the arena. Tile 0 is `(-8, 0)` and tile 216 is `(8, 0)`. In JavaScript this is `tileOrder()`.
- The TILES bitmap holds floor 0's 217 tiles, then floor 1's, then floor 2's, one bit per tile (1 = gone), most significant bit of each byte first: 82 bytes for 651 tiles.
- A touched tile falls 24 ticks later (`SIM_FALL_TICKS`). TILE_EVENTS only says when a tile was touched; clients work out when it falls.
- Tile centres in world space: `x = 2·√3·(q + r/2)`, `z = 2·1.5·r`. Floors sit at heights 0, -12 and -24; below -33 is the slime, and reaching it means elimination.

## Reading snapshots in a browser

```js
import { messages, decode, MSG } from './protocol.js';

ws.binaryType = 'arraybuffer';
ws.onmessage = (e) => {
  for (const m of messages(new Uint8Array(e.data))) {
    const msg = decode(m.type, m.payload);
    if (m.type === MSG.SNAPSHOT) drawPlayers(msg.players);  // positions are already in world units
  }
};
```
