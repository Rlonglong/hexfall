#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "interp.h"
#include "net_thread.h"
#include "predict.h"
#include "protocol.h"
#include "raylib.h"
#include "render.h"
#include "sim.h"
#include "util.h"
#include "world.h"

///////////////////////////////////////////////////////////////////////////////////
// The desktop client's main thread: window, keyboard and mouse, game
// state, drawing. Everything about the network happens on the network
// thread; this thread only calls net_send() and drains the event and
// snapshot channels.
//
//     Step 2: the other players are drawn a little in the past, between two
//     snapshots (interp.c). Step 3: our own player is predicted, so it moves
//     the moment a key is pressed (predict.c). Keys to compare while playing:
//     I smoothing, G how to guess when snapshots are late, P prediction on and
//     off, N a worse network on purpose.
//
//     The mouse turns the camera as in a shooter: click into the window and it
//     is held there, ESC lets it go. Then the left button shoves and the right
//     one dives (F and Shift do the same without the mouse).
///////////////////////////////////////////////////////////////////////////////////

#define BATCH 32
#define INPUT_PERIOD (1.0 / SIM_TICK_HZ)
#define TURN_PER_PIXEL 0.004f  // camera turn per pixel of mouse movement, radians
#define TURN_PER_SECOND 2.2f   // camera turn while Q or E is held
#define DOUBLE_TAP_MS 300      // W twice within this, then held: sprint
#define RECORD_FPS 15          // --record: frames a second
#define PITCH_MIN 0.15f        // the chase camera, from nearly level...
#define PITCH_MAX 1.0f         // ...to looking steeply down

// Disturbances for received packets (net_set_inbound), cycled with N.
static const netsim_cfg BAD_NETWORKS[] = {
    {.loss = 0, .delay_ms = 0, .jitter_ms = 0},
    {.loss = 0, .delay_ms = 20, .jitter_ms = 60},       // 20-80 ms: everyday jitter
    {.loss = 0.05, .delay_ms = 40, .jitter_ms = 120},  // 40-160 ms and 5% lost: a bad hotspot
};
#define BAD_NETWORK_COUNT ((int)(sizeof BAD_NETWORKS / sizeof BAD_NETWORKS[0]))

typedef struct {
    uint16_t seq;
    input_sample history[HF_INPUT_REDUNDANCY];  // newest first
    int count;
    uint8_t pressed;   // buttons, latched between input ticks so a quick tap is never missed
    double carry;      // time not yet turned into input ticks
} input_state;

typedef struct {
    const char *file;
    double after;  // seconds after start
} timed_shot;

static mq_item batch[BATCH];

static void send_ready(net_thread *net, int ready)
{
    msg_ready m = {.ready = (uint8_t)ready};
    uint8_t buf[16];
    wbuf w;
    wb_init(&w, buf, sizeof buf);
    hf_put_ready(&w, &m);
    net_send(net, buf, w.len);
}

// The input the keys make right now (without a seq). Keys are read
// relative to the camera, which looks along (-sin yaw, -cos yaw), so W is
// always "away from the camera". The server wants world directions, so the
// stick is turned by the camera's angle; what it means then no longer
// depends on the camera.
// W (or the up arrow) tapped twice within DOUBLE_TAP_MS and held: a
// sprint, until it is let go.
static int sprint_held(uint64_t now_ms)
{
    static uint64_t tapped_ms;
    static int on;
    if (IsKeyPressed(KEY_W) || IsKeyPressed(KEY_UP)) {
        on = tapped_ms && now_ms - tapped_ms <= DOUBLE_TAP_MS;
        tapped_ms = now_ms;
    }
    if (!IsKeyDown(KEY_W) && !IsKeyDown(KEY_UP))
        on = 0;
    return on;
}

static input_sample read_keys(float yaw, uint8_t pressed)
{
    float x = 0, z = 0;  // x: right on screen, z: toward the camera
    if (IsKeyDown(KEY_W) || IsKeyDown(KEY_UP))
        z -= 1;
    if (IsKeyDown(KEY_S) || IsKeyDown(KEY_DOWN))
        z += 1;
    if (IsKeyDown(KEY_A) || IsKeyDown(KEY_LEFT))
        x -= 1;
    if (IsKeyDown(KEY_D) || IsKeyDown(KEY_RIGHT))
        x += 1;
    float len = sqrtf(x * x + z * z);
    if (len > 1) {
        x /= len;
        z /= len;
    }
    float c = cosf(yaw), s = sinf(yaw), wx = x * c + z * s, wz = z * c - x * s;
    return (input_sample){
        .mx = (int8_t)lrintf(wx * 127),
        .mz = (int8_t)lrintf(wz * 127),
        .buttons = (uint8_t)(pressed | (sprint_held(hf_now_ms()) ? BTN_SPRINT : 0)),
    };
}

// Sends `keys` as the next input, with the ones before it for redundancy;
// returns it as sent.
static input_sample send_input(net_thread *net, input_state *in, input_sample keys)
{
    keys.seq = ++in->seq;
    memmove(&in->history[1], &in->history[0], sizeof in->history[0] * (HF_INPUT_REDUNDANCY - 1));
    in->history[0] = keys;
    in->pressed = 0;
    if (in->count < HF_INPUT_REDUNDANCY)
        in->count++;

    msg_input m = {.count = (uint8_t)in->count};
    memcpy(m.s, in->history, sizeof m.s);
    uint8_t buf[64];
    wbuf w;
    wb_init(&w, buf, sizeof buf);
    hf_put_input(&w, &m);
    net_send(net, buf, w.len);
    return keys;
}

// --autopilot: keys as a bot would press them, for unattended checks of
// the prediction. A while one way, then another, now and then a jump, a
// dive or a shove (latched in *pressed, as a key press is), back toward
// the middle when far out.
static input_sample autopilot(const predict *pr, uint8_t *pressed)
{
    static int frames, sprint;
    static float x, z;
    if (--frames <= 0) {
        frames = 20 + (int)(hf_random01() * 60);
        sprint = hf_random01() < 0.5;
        float a = (float)(hf_random01() * 6.2831853);
        x = sinf(a);
        z = cosf(a);
        float px = pr->body.x, pz = pr->body.z, d = sqrtf(px * px + pz * pz);
        if (pr->active && d > 14) {
            x = -px / d;
            z = -pz / d;
        }
    }
    return (input_sample){
        .mx = (int8_t)lrintf(x * 127),
        .mz = (int8_t)lrintf(z * 127),
        .buttons = (uint8_t)((*pressed |= hf_random01() < 0.01    ? BTN_JUMP
                                          : hf_random01() < 0.004 ? BTN_DIVE
                                          : hf_random01() < 0.01  ? BTN_SHOVE
                                                                  : 0) |
                             (sprint ? BTN_SPRINT : 0)),
    };
}

static int parse_mode(const char *s, interp_mode *out)
{
    for (int m = 0; m < INTERP_MODES; m++)
        if (!strcmp(s, interp_mode_name((interp_mode)m))) {
            *out = (interp_mode)m;
            return 1;
        }
    return 0;
}

static int parse_guess(const char *s, interp_guess *out)
{
    static const char *names[GUESS_MODES] = {"keep", "let-go", "freeze"};
    for (int g = 0; g < GUESS_MODES; g++)
        if (!strcmp(s, names[g])) {
            *out = (interp_guess)g;
            return 1;
        }
    return 0;
}

// DELAY:JITTER[:LOSS%], e.g. 40:120:5
static int parse_inbound(const char *s, netsim_cfg *out)
{
    int delay = 0, jitter = 0;
    double loss = 0;
    if (sscanf(s, "%d:%d:%lf", &delay, &jitter, &loss) < 2 || delay < 0 || jitter < 0 || loss < 0 || loss > 100)
        return 0;
    *out = (netsim_cfg){.loss = loss / 100, .delay_ms = delay, .jitter_ms = jitter};
    return 1;
}

// raylib's own messages: its warnings, and which graphics card and OpenGL
// version it got, which tells a slow software renderer from a real one.
static void raylib_log(int level, const char *text, va_list args)
{
    char line[256];
    vsnprintf(line, sizeof line, text, args);
    const char *t = line + strspn(line, " >");
    if (level >= LOG_WARNING || !strncmp(t, "Renderer:", 9) || !strncmp(t, "Version:", 8))
        hf_log("raylib: %s", t);
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--host H] [--port P] [--name NAME]\n"
            "          [--interp none|fixed|adaptive] [--guess keep|let-go|freeze] [--predict on|off]\n"
            "          [--inbound DELAY:JITTER[:LOSS%%]]\n"
            "          [--panel on|off] [--camera chase|overview]\n"
            "          [--auto-ready] [--autopilot] [--screenshot FILE --after SEC]...   (unattended checks)\n"
            "          [--record DIR --from SEC --for SEC]   (frames for an animation, %d a second)\n",
            argv0, RECORD_FPS);
}

int main(int argc, char **argv)
{
    hf_utf8_args(&argc, &argv);
    const char *host = "127.0.0.1", *port = "8080";
    const char *name = hf_getenv_utf8("USER") ? hf_getenv_utf8("USER")
                       : hf_getenv_utf8("USERNAME") ? hf_getenv_utf8("USERNAME")
                                                    : "player";
    int auto_ready = 0, auto_keys = 0, shots = 0, shots_taken = 0, bad_network = 0, predicting = 1;
    interp_mode mode = INTERP_ADAPTIVE;
    interp_guess guess = GUESS_KEEP;
    netsim_cfg inbound = BAD_NETWORKS[0];
    timed_shot shot[8];
    int panel = 1, overview = 0, recorded = 0;
    const char *record_dir = NULL;
    double record_from = 0, record_for = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--host") && v)
            host = argv[++i];
        else if (!strcmp(a, "--port") && v)
            port = argv[++i];
        else if (!strcmp(a, "--name") && v)
            name = argv[++i];
        else if (!strcmp(a, "--interp") && v && parse_mode(v, &mode))
            i++;
        else if (!strcmp(a, "--guess") && v && parse_guess(v, &guess))
            i++;
        else if (!strcmp(a, "--predict") && v && (!strcmp(v, "on") || !strcmp(v, "off")))
            predicting = !strcmp(argv[++i], "on");
        else if (!strcmp(a, "--inbound") && v && parse_inbound(v, &inbound))
            i++;
        else if (!strcmp(a, "--auto-ready"))
            auto_ready = 1;
        else if (!strcmp(a, "--autopilot"))
            auto_keys = 1;
        else if (!strcmp(a, "--panel") && v && (!strcmp(v, "on") || !strcmp(v, "off")))
            panel = !strcmp(argv[++i], "on");
        else if (!strcmp(a, "--camera") && v && (!strcmp(v, "chase") || !strcmp(v, "overview")))
            overview = !strcmp(argv[++i], "overview");
        else if (!strcmp(a, "--record") && v)
            record_dir = argv[++i];
        else if (!strcmp(a, "--from") && v)
            record_from = atof(argv[++i]);
        else if (!strcmp(a, "--for") && v)
            record_for = atof(argv[++i]);
        else if (!strcmp(a, "--screenshot") && v && shots < 8)
            shot[shots++] = (timed_shot){argv[++i], 0};
        else if (!strcmp(a, "--after") && v && shots > 0)
            shot[shots - 1].after = atof(argv[++i]);
        else {
            usage(argv[0]);
            return 2;
        }
    }

    net_config cfg = {.host = host, .port = port, .name = name, .kind = CLIENT_DESKTOP};
    net_thread *net = net_start(&cfg);
    if (!net) {
        fprintf(stderr, "cannot reach %s:%s\n", host, port);
        return 1;
    }
    net_set_inbound(net, inbound);

    // A Retina Mac needs the high-DPI flag for a sharp picture. Elsewhere it
    // only multiplies the pixels drawn under display scaling (2.25 times at
    // 150%), and raylib's support for it on Windows has had scaling bugs.
#ifdef __APPLE__
    unsigned hidpi = FLAG_WINDOW_HIGHDPI;
#else
    unsigned hidpi = 0;
#endif
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | hidpi | FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT);
    SetTraceLogCallback(raylib_log);
    SetTraceLogLevel(LOG_INFO);
    InitWindow(1280, 720, "Hex Fall");
    SetTargetFPS(60);
    SetExitKey(KEY_NULL);  // ESC lets go of the mouse; the window closes as any other
    render_init();

    static world w;
    static interp ip;
    static predict pr;
    world_init(&w);
    interp_init(&ip, mode, &w.arena);
    interp_set_guess(&ip, guess);
    predict_init(&pr);
    predict_set_enabled(&pr, predicting);
    input_state in = {0};
    render_options opt = {.show_network = panel, .overview = overview, .pitch = 0.55f};
    uint64_t snap_cursor = 0, used_seen = 0, start_ms = hf_now_ms();
    uint32_t sessions_seen = 0;
    int ready_sent_in_lobby = 0, ignore_mouse = 0, phase_seen = -1;
    uint64_t result_from_ms = 0;

    while (!WindowShouldClose()) {
        uint64_t now_ms = hf_now_ms();

        // 1. Everything the network thread received since the last frame.
        size_t got;
        while ((got = net_events(net, batch, BATCH)) > 0)
            for (size_t i = 0; i < got; i++)
                world_apply_event(&w, batch[i].data, batch[i].len, now_ms);
        if (w.sessions != sessions_seen) {  // a new session: the old timeline means nothing
            sessions_seen = w.sessions;
            interp_restart(&ip);
        }
        // Each snapshot goes to both: the world keeps only the newest, the
        // interpolation keeps a history and also uses ones that came out of order.
        while ((got = net_snapshots(net, &snap_cursor, batch, BATCH, NULL)) > 0)
            for (size_t i = 0; i < got; i++) {
                static world_snapshot s;
                if (!world_decode_snapshot(batch[i].data, batch[i].len, &s))
                    continue;
                world_apply_snapshot(&w, &s, batch[i].at_ms);
                interp_add(&ip, &s, batch[i].at_ms);
            }
        if (w.snapshots_used != used_seen) {  // a newer one: where the server says we are
            used_seen = w.snapshots_used;
            predict_snapshot(&pr, &w);
        }
        net_status st;
        net_get_status(net, &st);
        const world_player *me = world_player_by_id(&w, w.me);
        opt.ready = me && (me->flags & RP_READY);

        // 2. Keyboard and mouse. Inputs go out at the server's tick rate, whatever the frame rate.
        float dt = GetFrameTime();
        // The last round's standings come up when it ends and stay, through
        // the lobby that follows, until a click, ENTER or SPACE. That press
        // only closes them: no shove, no jump, no ready, no grabbing the
        // mouse. A new countdown closes them by itself.
        if (w.phase != phase_seen) {
            phase_seen = w.phase;
            if (w.phase == PHASE_RESULT) {
                opt.result_open = 1;
                result_from_ms = now_ms;
            } else if (w.phase == PHASE_COUNTDOWN || w.phase == PHASE_PLAYING) {
                opt.result_open = 0;
            }
        }
        int closed_board = opt.result_open && now_ms - result_from_ms >= RESULT_BOARD_DELAY_MS &&
                           (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsKeyPressed(KEY_ENTER) ||
                            IsKeyPressed(KEY_KP_ENTER) || IsKeyPressed(KEY_SPACE));
        if (closed_board) {
            opt.result_open = 0;  // and that press is spent
        } else if (!opt.mouse_look && IsWindowFocused() && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            DisableCursor();  // this click only takes the mouse; the next ones shove
            opt.mouse_look = 1;
            ignore_mouse = 2;  // the pointer is moved to the middle: not a turn
        } else if (opt.mouse_look && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            in.pressed |= BTN_SHOVE;
        } else if (opt.mouse_look && (IsKeyPressed(KEY_ESCAPE) || !IsWindowFocused())) {
            EnableCursor();
            opt.mouse_look = 0;
        }
        if (opt.mouse_look) {
            Vector2 d = GetMouseDelta();
            if (ignore_mouse > 0) {
                ignore_mouse--;
            } else {
                opt.yaw -= d.x * TURN_PER_PIXEL;
                opt.pitch = fminf(PITCH_MAX, fmaxf(PITCH_MIN, opt.pitch + d.y * TURN_PER_PIXEL));
            }
        }
        if (IsKeyDown(KEY_Q))
            opt.yaw += TURN_PER_SECOND * dt;
        if (IsKeyDown(KEY_E))
            opt.yaw -= TURN_PER_SECOND * dt;
        if (IsKeyPressed(KEY_I))
            interp_set_mode(&ip, (interp_mode)((ip.mode + 1) % INTERP_MODES));
        if (IsKeyPressed(KEY_G))
            interp_set_guess(&ip, (interp_guess)((ip.guess + 1) % GUESS_MODES));
        if (IsKeyPressed(KEY_P))
            predict_set_enabled(&pr, !pr.enabled);
        if (IsKeyPressed(KEY_N)) {
            bad_network = (bad_network + 1) % BAD_NETWORK_COUNT;
            net_set_inbound(net, BAD_NETWORKS[bad_network]);
        }
        if (IsKeyPressed(KEY_SPACE) && !closed_board)
            in.pressed |= BTN_JUMP;
        if (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT) || IsKeyPressed(KEY_LEFT_SHIFT) || IsKeyPressed(KEY_RIGHT_SHIFT))
            in.pressed |= BTN_DIVE;
        if (IsKeyPressed(KEY_F))
            in.pressed |= BTN_SHOVE;
        if (IsKeyPressed(KEY_TAB) || IsKeyPressed(KEY_F1))  // F1 is often taken by the system
            opt.show_network = !opt.show_network;
        if (IsKeyPressed(KEY_C))
            opt.overview = !opt.overview;
        if (w.phase != PHASE_LOBBY)
            ready_sent_in_lobby = 0;
        if (w.welcomed && w.phase == PHASE_LOBBY) {
            if ((IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)) && !closed_board) {
                send_ready(net, !opt.ready);
            } else if (auto_ready && !opt.ready && !ready_sent_in_lobby) {
                send_ready(net, 1);
                ready_sent_in_lobby = 1;
            }
        }
        in.carry += dt;
        if (in.carry > 0.25)
            in.carry = INPUT_PERIOD;  // after a long stall, do not fire a burst of stale inputs
        input_sample keys = auto_keys ? autopilot(&pr, &in.pressed) : read_keys(opt.yaw, in.pressed);
        while (in.carry >= INPUT_PERIOD) {
            if (st.state == NET_CONNECTED) {
                input_sample sent = send_input(net, &in, keys);
                predict_input(&pr, &w, &sent);  // our bean moves now, not when the server says so
                keys.buttons &= BTN_SPRINT;     // a press goes out once; a held sprint stays
            }
            in.carry -= INPUT_PERIOD;
        }

        // 3. Draw: the others at the moment the interpolation picks, our own
        // bean where the prediction puts it, part of the way to the next input.
        interp_frame(&ip, now_ms);
        predict_frame(&pr, &w, &keys, in.carry / INPUT_PERIOD, dt * 1000.0);
        render_frame(&w, &ip, &pr, &st, &opt, now_ms);

        // Screenshots for unattended checks; the last one ends the program.
        double since = (double)(now_ms - start_ms) / 1000.0;
        if (shots_taken < shots && since >= shot[shots_taken].after) {
            Image img = LoadImageFromScreen();
            ExportImage(img, shot[shots_taken++].file);
            UnloadImage(img);
            if (shots_taken == shots && !record_dir)
                break;
        }
        // Frames for an animation, numbered on a fixed clock. A frame that
        // came late leaves a gap in the numbers rather than being saved
        // again (saving is what makes frames late); filling each gap with
        // the frame before it plays the animation at the speed of the game.
        if (record_dir && since >= record_from && since < record_from + record_for) {
            int due = 1 + (int)((since - record_from) * RECORD_FPS);
            if (recorded < due) {
                char path[600];
                snprintf(path, sizeof path, "%s/frame-%04d.png", record_dir, recorded = due);
                Image img = LoadImageFromScreen();
                ExportImage(img, path);
                UnloadImage(img);
            }
        } else if (record_dir && since >= record_from + record_for && shots_taken == shots) {
            break;
        }
    }

    hf_log("smoothing %s: delay %.0f ms, guessed %.1f%% of %llu frames (waited %.1f%%), stutter %.2f ms, "
           "snapshots too late %llu of %llu",
           interp_mode_name(ip.mode), ip.delay_ms, ip.frames ? 100.0 * (double)ip.frames_guessed / (double)ip.frames : 0,
           (unsigned long long)ip.frames, ip.frames ? 100.0 * (double)ip.frames_waiting / (double)ip.frames : 0,
           ip.stutter_ms, (unsigned long long)ip.too_late, (unsigned long long)ip.snapshots);
    hf_log("guess %s: off by %.2f on average, %.2f at most, over %llu", interp_guess_name(ip.guess),
           ip.guess_errors ? ip.guess_error_sum / (double)ip.guess_errors : 0, ip.guess_error_max,
           (unsigned long long)ip.guess_errors);
    hf_log("prediction %s: %llu snapshots, %llu corrections (%.2f on average, %.2f at most), %d inputs ahead",
           pr.enabled ? "on" : "off", (unsigned long long)pr.snapshots, (unsigned long long)pr.corrections,
           pr.corrections ? pr.correction_sum / (double)pr.corrections : 0, pr.correction_max, pr.ahead);
    render_close();
    CloseWindow();
    net_stop(net);
    return 0;
}
