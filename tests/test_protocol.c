#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "protocol.h"
#include "sim.h"
#include "util.h"

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                               \
        }                                                                          \
    } while (0)

static uint8_t buf[HF_MAX_MSG];

// Encodes into buf and returns a reader positioned on the single message's payload.
static rbuf only_message(wbuf *w, uint8_t expect_type)
{
    CHECK(!w->overflow);
    rbuf r, payload;
    uint8_t type;
    rb_init(&r, w->buf, w->len);
    CHECK(hf_next_msg(&r, &type, &payload));
    CHECK(type == expect_type);
    CHECK(rb_left(&r) == 0);
    return payload;
}

static void test_roundtrips(void)
{
    wbuf w;

    msg_hello h = {.version = HF_PROTOCOL_VERSION, .kind = CLIENT_PHONE, .resume_token = 0x0123456789ABCDEFull};
    strcpy(h.name, "小明");
    wb_init(&w, buf, sizeof buf);
    hf_put_hello(&w, &h);
    rbuf p = only_message(&w, MSG_HELLO);
    msg_hello h2;
    CHECK(hf_get_hello(&p, &h2));
    CHECK(h2.version == h.version && h2.kind == h.kind && h2.resume_token == h.resume_token);
    CHECK(strcmp(h2.name, "小明") == 0);

    msg_input in = {.count = 3};
    for (int i = 0; i < 3; i++)
        in.s[i] = (input_sample){.seq = (uint16_t)(65535 - i), .mx = (int8_t)(-127 + i), .mz = 127, .buttons = (uint8_t)(i & 1)};
    wb_init(&w, buf, sizeof buf);
    hf_put_input(&w, &in);
    p = only_message(&w, MSG_INPUT);
    msg_input in2;
    CHECK(hf_get_input(&p, &in2));
    CHECK(in2.count == 3);
    for (int i = 0; i < 3; i++)  // field by field: the struct has padding
        CHECK(in.s[i].seq == in2.s[i].seq && in.s[i].mx == in2.s[i].mx && in.s[i].mz == in2.s[i].mz &&
              in.s[i].buttons == in2.s[i].buttons);

    // The second part of a full room: players 33 to 64.
    msg_room room = {.phase = PHASE_PLAYING, .tick = 77, .phase_end_tick = 99, .total = HF_MAX_ROOM,
                     .first = HF_ROOM_PART, .count = HF_ROOM_PART};
    for (int i = 0; i < HF_ROOM_PART; i++) {
        room.p[i] = (room_player){.id = (uint16_t)(i + 33), .color = (uint8_t)i, .flags = RP_WAITING, .place = 0};
        memset(room.p[i].name, 'x', HF_NAME_MAX);  // longest possible names must still fit
    }
    wb_init(&w, buf, sizeof buf);
    hf_put_room(&w, &room);
    CHECK(!w.overflow && w.len <= HF_MAX_MSG);
    p = only_message(&w, MSG_ROOM);
    msg_room room2;
    CHECK(hf_get_room(&p, &room2));
    CHECK(room2.total == HF_MAX_ROOM && room2.first == HF_ROOM_PART && room2.count == HF_ROOM_PART);
    CHECK(room2.p[31].id == 64 && room2.p[31].flags == RP_WAITING && strlen(room2.p[31].name) == HF_NAME_MAX);

    // A part that reaches past the room is refused.
    room.total = HF_ROOM_PART + 1;
    wb_init(&w, buf, sizeof buf);
    hf_put_room(&w, &room);
    p = only_message(&w, MSG_ROOM);
    CHECK(!hf_get_room(&p, &room2));

    msg_snapshot snap = {.tick = 123456, .ack_input = 4321, .count = HF_MAX_PLAYERS};
    for (int i = 0; i < HF_MAX_PLAYERS; i++)
        snap.p[i] = (snap_player){.id = (uint16_t)i, .x = (int16_t)(-32767 + i), .y = -2400, .z = 32767, .vx = 1,
                                  .vy = -1, .vz = 0, .facing = 65535, .flags = (uint8_t)(SP_ALIVE | (i & 1 ? SP_DOWN : SP_SHOVING)),
                                  .layer = 2, .move_ticks = (uint8_t)(i & 1 ? i : 0)};
    wb_init(&w, buf, sizeof buf);
    hf_put_snapshot(&w, &snap);
    p = only_message(&w, MSG_SNAPSHOT);
    msg_snapshot snap2;
    CHECK(hf_get_snapshot(&p, &snap2));
    CHECK(snap2.tick == snap.tick && snap2.ack_input == snap.ack_input && snap2.count == snap.count);
    for (int i = 0; i < HF_MAX_PLAYERS; i++) {  // field by field: the struct has padding
        const snap_player *a = &snap.p[i], *b = &snap2.p[i];
        CHECK(a->id == b->id && a->x == b->x && a->y == b->y && a->z == b->z && a->vx == b->vx && a->vy == b->vy &&
              a->vz == b->vz && a->facing == b->facing && a->flags == b->flags && a->layer == b->layer &&
              a->move_ticks == b->move_ticks);
    }

    msg_tiles tiles;
    memset(&tiles, 0, sizeof tiles);
    tiles.tick = 9;
    tiles.layers = SIM_LAYERS;
    tiles.ring = SIM_RING;
    tiles.gone_bytes = (SIM_LAYERS * SIM_TILES + 7) / 8;
    tiles.gone[0] = 0x80;
    tiles.gone[tiles.gone_bytes - 1] = 0x20;
    tiles.touched_count = HF_MAX_TOUCHED;
    for (int i = 0; i < HF_MAX_TOUCHED; i++)
        tiles.touched[i] = (touched_tile){{(uint8_t)(i % 3), (int8_t)(i % 17 - 8), -3}, (uint32_t)i};
    wb_init(&w, buf, sizeof buf);
    hf_put_tiles(&w, &tiles);
    p = only_message(&w, MSG_TILES);
    msg_tiles tiles2;
    CHECK(hf_get_tiles(&p, &tiles2));
    CHECK(tiles2.gone_bytes == tiles.gone_bytes && memcmp(tiles.gone, tiles2.gone, tiles.gone_bytes) == 0);
    CHECK(tiles2.touched_count == HF_MAX_TOUCHED && tiles2.touched[99].touch_tick == 99);
    CHECK(tiles2.touched[99].t.q == tiles.touched[99].t.q);

    msg_error err = {.code = ERR_FULL};
    strcpy(err.text, "room is full");
    wb_init(&w, buf, sizeof buf);
    hf_put_error(&w, &err);
    p = only_message(&w, MSG_ERROR);
    msg_error err2;
    CHECK(hf_get_error(&p, &err2) && err2.code == ERR_FULL && strcmp(err2.text, "room is full") == 0);
}

// Cutting a message anywhere must be detected, never read past the end.
static void test_truncation(void)
{
    msg_snapshot snap = {.tick = 1, .count = 5};
    wbuf w;
    wb_init(&w, buf, sizeof buf);
    hf_put_snapshot(&w, &snap);
    CHECK(!w.overflow);
    for (size_t cut = 0; cut < w.len; cut++) {
        rbuf r, payload;
        uint8_t type;
        rb_init(&r, buf, cut);
        if (hf_next_msg(&r, &type, &payload)) {
            msg_snapshot out;
            CHECK(!hf_get_snapshot(&payload, &out));
        }
    }
}

// Throw random bytes at the decoders. Run it under `make asan` to catch any
// out-of-bounds read.
static void test_garbage(void)
{
    uint8_t junk[300];
    for (int round = 0; round < 200000; round++) {
        size_t n = (size_t)(hf_random01() * sizeof junk);
        for (size_t i = 0; i < n; i++)
            junk[i] = (uint8_t)(hf_random01() * 256);
        if (n > 0 && hf_random01() < 0.5)
            junk[0] = (uint8_t)(MSG_HELLO + (int)(hf_random01() * 72));
        rbuf r, payload;
        uint8_t type;
        rb_init(&r, junk, n);
        while (hf_next_msg(&r, &type, &payload)) {
            union {
                msg_hello hello;
                msg_input input;
                msg_room room;
                msg_snapshot snap;
                msg_tiles tiles;
                msg_tile_events events;
                msg_error error;
            } u;
            switch (type) {
            case MSG_HELLO: hf_get_hello(&payload, &u.hello); hf_clean_name(u.hello.name); break;
            case MSG_INPUT: hf_get_input(&payload, &u.input); break;
            case MSG_ROOM: hf_get_room(&payload, &u.room); break;
            case MSG_SNAPSHOT: hf_get_snapshot(&payload, &u.snap); break;
            case MSG_TILES: hf_get_tiles(&payload, &u.tiles); break;
            case MSG_TILE_EVENTS: hf_get_tile_events(&payload, &u.events); break;
            case MSG_ERROR: hf_get_error(&payload, &u.error); break;
            default: break;
            }
        }
    }
}

static void test_clean_name(void)
{
    char a[64] = "Bot\x01\x1f-01\x7f";
    hf_clean_name(a);
    CHECK(strcmp(a, "Bot-01") == 0);

    // 9 Chinese characters are 27 bytes; 24 bytes keep exactly 8 of them.
    char b[64] = "一二三四五六七八九";
    hf_clean_name(b);
    CHECK(strcmp(b, "一二三四五六七八") == 0);

    // "ab" + 8 characters = 26 bytes; the cut at 24 splits the 8th, which must go.
    char c[64] = "ab一二三四五六七八";
    hf_clean_name(c);
    CHECK(strcmp(c, "ab一二三四五六七") == 0);

    char d[8] = "\x80\x80\x80";
    hf_clean_name(d);
    CHECK(d[0] == 0);
}

static void test_tiles_and_sim(void)
{
    int count = 0;
    for (int q = -SIM_RING; q <= SIM_RING; q++)
        for (int r = -SIM_RING; r <= SIM_RING; r++)
            count += sim_tile_index(q, r) >= 0;
    CHECK(count == SIM_TILES);
    int q, r;
    sim_tile_qr(0, &q, &r);
    CHECK(q == -SIM_RING && r == 0);
    sim_tile_qr(SIM_TILES - 1, &q, &r);
    CHECK(q == SIM_RING && r == 0);
    for (int i = 0; i < SIM_TILES; i++) {
        float x, z;
        int q2, r2;
        sim_tile_qr(i, &q, &r);
        CHECK(sim_tile_index(q, r) == i);
        sim_tile_center(q, r, &x, &z);
        CHECK(sim_world_tile(x, z, &q2, &r2) && q2 == q && r2 == r);
    }

    // Standing still: the tile underfoot falls after SIM_FALL_TICKS, and the
    // body drops to the floor below.
    sim_arena a;
    sim_body b;
    sim_input idle = {0};
    sim_arena_reset(&a);
    sim_body_spawn(&b, 0, 0);
    uint32_t tick = 1;
    for (; tick < 200 && b.layer == 0; tick++) {
        sim_body_step(&b, &idle, &a, tick, NULL, NULL);
        sim_arena_tick(&a, tick);
    }
    CHECK(b.layer == 1 && b.alive);
    CHECK(tick > SIM_FALL_TICKS);

    // The start of a round: standing still touches nothing until the arena
    // is armed, and then the tile underfoot at once.
    sim_arena_reset(&a);
    a.armed_tick = 31;
    sim_body_spawn(&b, 0, 0);
    int q0, r0;
    sim_world_tile(0, 0, &q0, &r0);
    const sim_tile *under = &a.tiles[0][sim_tile_index(q0, r0)];
    for (tick = 1; tick <= 30; tick++) {
        sim_body_step(&b, &idle, &a, tick, NULL, NULL);
        sim_arena_tick(&a, tick);
    }
    CHECK(under->state == TILE_SOLID);
    sim_body_step(&b, &idle, &a, tick, NULL, NULL);
    CHECK(under->state == TILE_TOUCHED && under->touch_tick == 31);
}

static float speed_of(const sim_body *b) { return sqrtf(b->vx * b->vx + b->vz * b->vz); }

// Runs straight up the middle of the top floor (it is all tiles from
// z = -24 to 24) for `ticks`, then jumps if asked; returns where it lands.
static float run_and_jump(sim_body *b, int ticks, int jump, int sprint)
{
    static sim_arena a;
    sim_arena_reset(&a);
    sim_body_spawn(b, 0, -23);
    sim_input run = {.mz = 1, .sprint = sprint};
    uint32_t tick = 1;
    for (; (int)tick <= ticks; tick++)
        sim_body_step(b, &run, &a, tick, NULL, NULL);
    if (!jump)
        return b->z;
    sim_input up = {.mz = 1, .jump = 1, .sprint = sprint};
    float z0 = b->z;
    sim_body_step(b, &up, &a, tick++, NULL, NULL);
    while (!b->grounded && b->alive)
        sim_body_step(b, &(sim_input){0}, &a, tick++, NULL, NULL);
    return b->z - z0;
}

static void test_sprint(void)
{
    sim_body b;
    // Running alone stays at running speed, however long it goes on; with
    // sprint held the bean is at full sprint a third of a second later.
    run_and_jump(&b, 90, 0, 0);
    CHECK(fabsf(speed_of(&b) - SIM_MAX_SPEED) < 0.01f);
    run_and_jump(&b, 30, 0, 1);
    CHECK(fabsf(speed_of(&b) - SIM_SPRINT_SPEED) < 0.01f);

    // Turning away ends it: a quarter turn, and a third of a second later
    // the bean runs, no longer sprints.
    static sim_arena a;
    sim_arena_reset(&a);
    sim_input right = {.mx = 1};
    for (uint32_t tick = 100; tick < 110; tick++)
        sim_body_step(&b, &right, &a, tick, NULL, NULL);
    CHECK(speed_of(&b) < SIM_SPRINT_FROM);
    CHECK(b.vx > 7.5f);

    // A jump keeps the speed it took off with: from a sprint it goes about
    // as far as 11/8 of one from a run.
    float run = run_and_jump(&b, 10, 1, 0), sprint = run_and_jump(&b, 30, 1, 1);
    CHECK(run > 4.5f && sprint > run * 1.3f);
    printf("jump from a run %.1f units, from a sprint %.1f\n", run, sprint);
}

static void test_dive_and_shove(void)
{
    static sim_arena a;
    sim_input none = {0};
    sim_body b;
    uint32_t t = 1;

    // A dive from standing, the stick forward: up and away, onto the belly,
    // a slide, half a second deaf to everything, then up again.
    sim_arena_reset(&a);
    sim_body_spawn(&b, 0, -10);
    sim_body_step(&b, &(sim_input){.mz = 1, .dive = 1}, &a, t++, NULL, NULL);
    CHECK(b.move == MOVE_DIVE && !b.grounded && b.vz > 11);
    while (b.move == MOVE_DIVE)
        sim_body_step(&b, &none, &a, t++, NULL, NULL);
    CHECK(b.move == MOVE_DOWN && b.grounded);
    int down = 0;
    float x0 = b.x;
    sim_input everything = {.mx = 1, .jump = 1, .shove = 1};
    while (b.move == MOVE_DOWN) {
        sim_body_step(&b, &everything, &a, t++, NULL, NULL);
        down++;
        CHECK(b.move == MOVE_NONE || (b.grounded && b.shove_ticks == 0 && b.x == x0));  // up again: all works
    }
    CHECK(down == SIM_DOWN_TICKS);
    float dived = b.z + 10;
    CHECK(dived > 5 && dived < 7.5f);

    // In the air, once, the way it is going: a dive at the top of a jump
    // from a run goes further than the jump alone.
    float jump = run_and_jump(&b, 10, 1, 0);
    sim_arena_reset(&a);
    sim_body_spawn(&b, 0, -23);
    for (t = 1; t <= 10; t++)
        sim_body_step(&b, &(sim_input){.mz = 1}, &a, t, NULL, NULL);
    float z0 = b.z;
    sim_body_step(&b, &(sim_input){.mz = 1, .jump = 1}, &a, t++, NULL, NULL);
    while (b.vy > 0)
        sim_body_step(&b, &none, &a, t++, NULL, NULL);
    sim_body_step(&b, &(sim_input){.mx = 1, .dive = 1}, &a, t++, NULL, NULL);  // the stick does not steer it
    CHECK(b.move == MOVE_DIVE && fabsf(b.vx) < 0.01f && b.vz > 11);
    float vz = b.vz;
    sim_body_step(&b, &(sim_input){.dive = 1}, &a, t++, NULL, NULL);
    CHECK(b.vz == vz);  // no second dive
    while (!b.grounded)
        sim_body_step(&b, &none, &a, t++, NULL, NULL);
    printf("jump from a run %.1f units, with a dive at the top %.1f; a dive from standing %.1f\n", jump, b.z - z0,
           dived);
    CHECK(b.z - z0 > jump + 2);

    // A shove: the bean in front goes away and off its feet; one behind,
    // one too far to the side and one too far away do not; once a second.
    sim_arena_reset(&a);
    sim_body s, front, back, side, far;
    sim_body_spawn(&s, 0, 0);
    sim_body_spawn(&front, 0, 2.5f);
    sim_body_spawn(&back, 0, -2.5f);
    sim_body_spawn(&side, 2.5f, 0.3f);
    sim_body_spawn(&far, 0, 3.2f);
    sim_body *all[] = {&s, &front, &back, &side, &far};
    for (t = 1; t <= 31; t++) {
        sim_input in = {.mz = t == 1 ? 1 : 0, .shove = 1};
        sim_body_step(&s, &in, &a, t, NULL, NULL);
        for (int i = 1; i < 5; i++)
            sim_body_step(all[i], &none, &a, t, NULL, NULL);
        sim_shoves(all, 5);
        if (t == 1) {
            CHECK(front.vz >= 10 && !front.grounded);
            CHECK(back.vz == 0 && back.grounded && side.vx == 0 && side.grounded && far.grounded);
        } else if (t == 2) {
            CHECK(s.shove_ticks == SIM_SHOVE_SWING - 1);  // held down: no new shove
        }
    }
    CHECK(s.shove_ticks == SIM_SHOVE_SWING);  // a second later, again
}

// Any two versions can read each other's first four bytes: a packet of
// another version is recognised as such, and not taken for ours.
static void test_envelope_versions(void)
{
    uint8_t pkt[HF_UDP_HEADER_BYTES];
    wbuf w;
    wb_init(&w, pkt, sizeof pkt);
    hf_put_udp_header(&w, 0, HF_UDP_VERSION);
    CHECK(hf_udp_version(pkt, sizeof pkt) == HF_PROTOCOL_VERSION);

    pkt[2] = HF_PROTOCOL_VERSION + 1;  // a newer server's answer
    CHECK(hf_udp_version(pkt, sizeof pkt) == HF_PROTOCOL_VERSION + 1);
    rbuf r;
    uint64_t session;
    uint8_t flags;
    rb_init(&r, pkt, sizeof pkt);
    CHECK(!hf_get_udp_header(&r, &session, &flags));

    CHECK(hf_udp_version(pkt, sizeof pkt - 1) == -1);  // not a whole envelope
    pkt[0] = 'X';
    CHECK(hf_udp_version(pkt, sizeof pkt) == -1);      // not ours at all
}

int main(void)
{
    test_roundtrips();
    test_truncation();
    test_garbage();
    test_clean_name();
    test_tiles_and_sim();
    test_sprint();
    test_dive_and_shove();
    test_envelope_versions();
    printf("protocol: all checks passed\n");
    return 0;
}
