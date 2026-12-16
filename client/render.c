#include "render.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"
#include "util.h"

///////////////////////////////////////////////////////////////////////////////////
// The look follows the browser prototype: pastel hex floors lit by a
// sky/ground hemisphere and a warm sun, sky-coloured fog, white pillars
// around a purple slime, and a dark broadcast-style HUD where amber always
// means "you". Everything this file keeps is for looks only. Where a bean
// stands, and the moment the whole scene shows (tiles included), come from
// the interpolation's view (interp.h), except for our own bean and the
// tiles it has been on, which come from the prediction (predict.h).
///////////////////////////////////////////////////////////////////////////////////

#define SKY ((Color){168, 214, 232, 255})
#define SLIME ((Color){176, 106, 224, 255})
#define PILLAR ((Color){217, 222, 226, 255})
#define TOUCHED ((Color){255, 247, 251, 255})
#define PUPIL ((Color){21, 24, 26, 255})
#define FG ((Color){238, 243, 244, 255})
#define MUTED ((Color){142, 155, 161, 255})
#define AMBER ((Color){242, 177, 52, 255})
#define AMBER_INK ((Color){26, 20, 5, 255})
#define SIGNAL ((Color){229, 72, 77, 255})
#define SIGNAL_INK ((Color){255, 225, 226, 255})
#define GOOD ((Color){126, 224, 129, 255})
#define BOOTH ((Color){10, 14, 16, 209})
#define PANEL ((Color){22, 29, 33, 245})
#define RULE ((Color){43, 55, 61, 255})

static const Color LAYER_COLORS[SIM_LAYERS] = {
    {255, 143, 184, 255},  // top: pink
    {255, 211, 107, 255},  // middle: yellow
    {122, 215, 201, 255},  // bottom: teal
};

static const Color PLAYER_COLORS[16] = {
    {242, 177, 52, 255},  {76, 194, 255, 255},  {255, 111, 168, 255}, {126, 224, 129, 255},
    {180, 140, 255, 255}, {255, 138, 61, 255},  {232, 238, 240, 255}, {61, 214, 198, 255},
    {255, 93, 115, 255},  {154, 208, 255, 255}, {195, 230, 110, 255}, {255, 168, 217, 255},
    {143, 155, 255, 255}, {255, 184, 107, 255}, {100, 227, 161, 255}, {213, 140, 255, 255},
};

// ===== lighting: hemisphere + sun + fog, one shade per face for the tiles =====

static const char LIT_VS[] =
    "#version 330\n"
    "in vec3 vertexPosition;\n"
    "in vec3 vertexNormal;\n"
    "uniform mat4 mvp;\n"
    "uniform mat4 matModel;\n"
    "uniform mat4 matNormal;\n"
    "out vec3 worldPos;\n"
    "out vec3 normal;\n"
    "void main() {\n"
    "    worldPos = vec3(matModel * vec4(vertexPosition, 1.0));\n"
    "    normal = mat3(matNormal) * vertexNormal;\n"
    "    gl_Position = mvp * vec4(vertexPosition, 1.0);\n"
    "}\n";

static const char LIT_FS[] =
    "#version 330\n"
    "in vec3 worldPos;\n"
    "in vec3 normal;\n"
    "uniform vec4 colDiffuse;\n"
    "uniform vec3 emissive;\n"
    "uniform vec3 viewPos;\n"
    "out vec4 finalColor;\n"
    "const vec3 SUN_DIR = vec3(0.318, 0.848, 0.424);\n" // toward (30, 80, 40)
    "const vec3 SUN = vec3(1.0, 0.953, 0.82) * 0.45;\n"
    "const vec3 SKY_LIGHT = vec3(0.68);\n"
    "const vec3 GROUND_LIGHT = vec3(0.42, 0.31, 0.48) * 0.68;\n"
    "const vec3 FOG = vec3(0.659, 0.839, 0.910);\n"
    "void main() {\n"
    "    vec3 n = normalize(normal);\n"
    "    vec3 light = mix(GROUND_LIGHT, SKY_LIGHT, n.y * 0.5 + 0.5) + SUN * max(dot(n, SUN_DIR), 0.0);\n"
    "    vec3 c = min(colDiffuse.rgb * light + emissive, vec3(1.0));\n"
    "    float fog = clamp((distance(worldPos, viewPos) - 110.0) / 150.0, 0.0, 1.0);\n"
    "    finalColor = vec4(mix(c, FOG, fog), colDiffuse.a);\n"
    "}\n";

static Shader lit;
static int loc_emissive, loc_view;
static Material mat;
static Mesh hex, ball, pillar, slime, disc, cone;
static Texture2D dot;

// ===== fonts: player names may be in any script, so the atlas grows =====

static const char *const BODY_FONTS[] = {
    "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",  // macOS; covers CJK
    "/Library/Fonts/Arial Unicode.ttf",
    "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "C:/Windows/Fonts/arialuni.ttf",  // Windows; raylib cannot read .ttc collections like msjh.ttc
    "C:/Windows/Fonts/kaiu.ttf",      // traditional Chinese
    "C:/Windows/Fonts/simhei.ttf",    // simplified Chinese
    "C:/Windows/Fonts/arial.ttf",
    NULL,
};
static const char *const DISPLAY_FONTS[] = {
    "/System/Library/Fonts/Supplemental/DIN Condensed Bold.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSansCondensed-Bold.ttf",
    "C:/Windows/Fonts/bahnschrift.ttf",  // a DIN design, Windows 10 and later
    "C:/Windows/Fonts/arialbd.ttf",
    NULL,
};

#define BODY_SIZE 64
#define DISPLAY_SIZE 160
#define MAX_CODEPOINTS 4096

static unsigned char *body_file;
static int body_file_size;
static Font body_font, display_font;
static int body_loaded, display_loaded;
static int codepoints[MAX_CODEPOINTS], codepoint_count, codepoints_added;

// ===== cosmetic state =====

typedef struct {
    uint16_t id;
    int used, was_alive;
    float face;
    float lag_vx, lag_vz;  // its velocity a moment ago: what it bumps into others with
    float bump;            // 1 the moment it bumps into someone, fading to 0
    float power;           // how hard that bump was, 0.3 (a nudge) to 1.6 (head-on, flat out)
    float flash;           // glows white for a moment after a bump
    float push_x, push_z;  // the way it was pushed
    float sprint;          // 0 running, 1 sprinting, smoothed
    int sprinting;
    float dust;            // time to the next puff under its feet
    float lie;             // 0 upright, 1 flat on its belly (a dive), smoothed
    int was_move, was_shoving;
    float shove;           // 1 the moment it shoves, fading to 0
} bean_look;

typedef struct {
    float x, y, z, life, size;
    const char *word;
} pop;

typedef struct {
    float life, x, y, z, vx, vy, vz, size;
    Color color;
} particle;

#define PARTICLES 512
#define TAG_OTHERS 4      // name tags besides our own
#define TAG_RADIUS 14.0f  // how near another bean must be for its tag

static Camera3D cam;
static int cam_ready, last_focus, swinging;
static float focus_y, layer_alpha[SIM_LAYERS] = {1, 1, 1};
static float cam_yaw, cam_back, cam_up, cam_ahead, cam_look;
static Vector3 cam_centre;
static uint64_t last_frame_ms, start_ms, phase_seen_ms, count_seen_ms;
static int last_phase = -1, phase_before = -1, last_count;
#define LOOKS (HF_MAX_PLAYERS * 2)
static bean_look looks[LOOKS];
static uint8_t touching[LOOKS][LOOKS];  // two beans in contact: bumped already
static float shake;                     // the camera's jolt after we bump into someone, fading
static float fov_kick;                  // the lens punches wider on a bump or a sprint, fading
static float my_sprint;                 // our own bean's sprint, 0..1, for the lens
#define POPS 8
static pop pops[POPS];                  // "BONK!" where we bump into someone
static int pop_head;
static particle parts[PARTICLES];
static int part_head;
static uint8_t seen_state[SIM_LAYERS][SIM_TILES];
static const predict *pred;  // this frame's, for the tiles
static int was_chase;

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float rnd(void) { return (float)hf_random01(); }

static Color player_color(const world *w, uint16_t id)
{
    const world_player *p = world_player_by_id(w, id);
    return PLAYER_COLORS[(p ? p->color : id) % 16];
}

static Color faded(Color c, float k) { return ColorAlpha(c, (float)c.a / 255.0f * clampf(k, 0, 1)); }

// ===== setup =====

static void put_triangle(float **v, float **n, Vector3 a, Vector3 b, Vector3 c, Vector3 normal)
{
    Vector3 p[3] = {a, b, c};
    for (int i = 0; i < 3; i++) {
        *(*v)++ = p[i].x, *(*v)++ = p[i].y, *(*v)++ = p[i].z;
        *(*n)++ = normal.x, *(*n)++ = normal.y, *(*n)++ = normal.z;
    }
}

// A hex tile with one normal per face, so each face gets a single shade.
// A corner points along +z, as in the board's layout.
static Mesh hex_prism(float radius, float height)
{
    Mesh m = {0};
    m.triangleCount = 24;
    m.vertexCount = m.triangleCount * 3;
    m.vertices = MemAlloc(sizeof(float) * 3 * (unsigned)m.vertexCount);
    m.normals = MemAlloc(sizeof(float) * 3 * (unsigned)m.vertexCount);
    m.texcoords = MemAlloc(sizeof(float) * 2 * (unsigned)m.vertexCount);
    float *v = m.vertices, *n = m.normals, h = height / 2;
    Vector3 top[6], bottom[6], up = {0, 1, 0}, down = {0, -1, 0}, ct = {0, h, 0}, cb = {0, -h, 0};
    for (int k = 0; k < 6; k++) {
        float a = (float)k * PI / 3;
        top[k] = (Vector3){sinf(a) * radius, h, cosf(a) * radius};
        bottom[k] = (Vector3){top[k].x, -h, top[k].z};
    }
    for (int k = 0; k < 6; k++) {
        int j = (k + 1) % 6;
        float a = ((float)k + 0.5f) * PI / 3;
        Vector3 side = {sinf(a), 0, cosf(a)};
        put_triangle(&v, &n, ct, top[k], top[j], up);
        put_triangle(&v, &n, cb, bottom[j], bottom[k], down);
        put_triangle(&v, &n, top[k], bottom[k], bottom[j], side);
        put_triangle(&v, &n, top[k], bottom[j], top[j], side);
    }
    UploadMesh(&m, false);
    return m;
}

static const char *find_file(const char *env, const char *const *paths)
{
    const char *p = getenv(env);
    if (p && FileExists(p))
        return p;
    for (; *paths; paths++)
        if (FileExists(*paths))
            return *paths;
    return NULL;
}

static void build_body_font(void)
{
    if (body_loaded)
        UnloadFont(body_font);
    body_loaded = 0;
    body_font = GetFontDefault();
    if (!body_file)
        return;
    Font f = LoadFontFromMemory(".ttf", body_file, body_file_size, BODY_SIZE, codepoints, codepoint_count);
    if (f.texture.id == 0 || f.texture.id == GetFontDefault().texture.id)
        return;
    GenTextureMipmaps(&f.texture);
    SetTextureFilter(f.texture, TEXTURE_FILTER_TRILINEAR);
    body_font = f;
    body_loaded = 1;
}

// Every character the HUD is about to show; new ones rebuild the atlas.
static void need_text(const char *s)
{
    while (*s) {
        int size = 0, cp = GetCodepointNext(s, &size);
        s += size > 0 ? size : 1;
        if (cp < 0x80)
            continue;
        int known = 0;
        for (int i = 0; i < codepoint_count && !known; i++)
            known = codepoints[i] == cp;
        if (!known && codepoint_count < MAX_CODEPOINTS) {
            codepoints[codepoint_count++] = cp;
            codepoints_added = 1;
        }
    }
}

void render_init(void)
{
    cam.up = (Vector3){0, 1, 0};
    cam.fovy = 45;
    cam.projection = CAMERA_PERSPECTIVE;
    start_ms = hf_now_ms();

    lit = LoadShaderFromMemory(LIT_VS, LIT_FS);
    lit.locs[SHADER_LOC_MATRIX_MVP] = GetShaderLocation(lit, "mvp");
    lit.locs[SHADER_LOC_MATRIX_MODEL] = GetShaderLocation(lit, "matModel");
    lit.locs[SHADER_LOC_MATRIX_NORMAL] = GetShaderLocation(lit, "matNormal");
    lit.locs[SHADER_LOC_COLOR_DIFFUSE] = GetShaderLocation(lit, "colDiffuse");
    loc_emissive = GetShaderLocation(lit, "emissive");
    loc_view = GetShaderLocation(lit, "viewPos");
    mat = LoadMaterialDefault();
    mat.shader = lit;

    hex = hex_prism(SIM_HEX_SIZE * 0.94f, 0.8f);
    ball = GenMeshSphere(1, 14, 18);
    pillar = GenMeshCylinder(1.8f, 44, 10);
    slime = GenMeshPlane(600, 600, 1, 1);
    disc = GenMeshCylinder(1, 0.02f, 18);
    cone = GenMeshCone(1, 1, 8);

    Image img = GenImageGradientRadial(32, 32, 0.35f, WHITE, BLANK);
    dot = LoadTextureFromImage(img);
    UnloadImage(img);
    SetTextureFilter(dot, TEXTURE_FILTER_BILINEAR);

    for (int c = 32; c < 127; c++)
        codepoints[codepoint_count++] = c;
    const char *body_path = find_file("HEXFALL_FONT", BODY_FONTS);
    if (body_path)
        body_file = LoadFileData(body_path, &body_file_size);
    build_body_font();
    const char *display_path = find_file("HEXFALL_DISPLAY_FONT", DISPLAY_FONTS);
    if (display_path) {
        display_font = LoadFontEx(display_path, DISPLAY_SIZE, NULL, 0);
        if (display_font.texture.id != 0 && display_font.texture.id != GetFontDefault().texture.id) {
            GenTextureMipmaps(&display_font.texture);
            SetTextureFilter(display_font.texture, TEXTURE_FILTER_TRILINEAR);
            display_loaded = 1;
        }
    }
}

void render_close(void)
{
    if (body_loaded)
        UnloadFont(body_font);
    if (display_loaded)
        UnloadFont(display_font);
    if (body_file)
        UnloadFileData(body_file);
    UnloadTexture(dot);
    UnloadMesh(hex);
    UnloadMesh(ball);
    UnloadMesh(pillar);
    UnloadMesh(slime);
    UnloadMesh(disc);
    UnloadMesh(cone);
    UnloadShader(lit);
}

// ===== 3D =====

static void draw_mesh(Mesh m, Color c, Matrix t)
{
    mat.maps[MATERIAL_MAP_DIFFUSE].color = c;
    DrawMesh(m, mat, t);
}

static void set_glow(Color c)
{
    float v[3] = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f};
    SetShaderValue(lit, loc_emissive, v, SHADER_UNIFORM_VEC3);
}

static Matrix at(float x, float y, float z, float sx, float sy, float sz)
{
    return MatrixMultiply(MatrixScale(sx, sy, sz), MatrixTranslate(x, y, z));
}

static void emit_sized(float x, float y, float z, float vx, float vy, float vz, float life, float size, Color c)
{
    parts[part_head] = (particle){life, x, y, z, vx, vy, vz, size, c};
    part_head = (part_head + 1) % PARTICLES;
}

static void emit(float x, float y, float z, float vx, float vy, float vz, float life, Color c)
{
    emit_sized(x, y, z, vx, vy, vz, life, 0.8f, c);
}

static void burst(float x, float y, float z, const Color *colors, int ncolors, int n, float speed)
{
    for (int k = 0; k < n; k++) {
        float a = rnd() * 2 * PI, s = (0.4f + rnd()) * speed;
        emit(x, y, z, cosf(a) * s, 3 + rnd() * speed, sinf(a) * s, 0.5f + rnd() * 0.5f, colors[k % ncolors]);
    }
}

static bean_look *look_for(uint16_t id, float facing)
{
    bean_look *slot = NULL;
    for (size_t i = 0; i < sizeof looks / sizeof looks[0]; i++) {
        if (looks[i].used && looks[i].id == id)
            return &looks[i];
        if (!looks[i].used && !slot)
            slot = &looks[i];
    }
    if (!slot)
        slot = &looks[id % (sizeof looks / sizeof looks[0])];
    *slot = (bean_look){.id = id, .used = 1, .face = facing};
    return slot;
}

// The floor under a bean: the highest one at or below its feet, so the
// camera starts moving down as soon as it falls through a hole.
static int floor_below(float y)
{
    for (int layer = 0; layer < SIM_LAYERS; layer++)
        if (SIM_LAYER_Y[layer] <= y + 0.5f)
            return layer;
    return SIM_LAYERS - 1;
}

// The floor to watch from above: the one most players stand on.
static int busiest_layer(const interp_view *v)
{
    int count[SIM_LAYERS] = {0}, best = 0;
    for (int i = 0; i < v->count; i++) {
        const world_body *b = &v->bodies[i];
        if (b->alive && b->grounded && b->layer >= 0 && b->layer < SIM_LAYERS)
            count[b->layer]++;
    }
    for (int layer = 1; layer < SIM_LAYERS; layer++)
        if (count[layer] > count[best])
            best = layer;
    return count[best] ? best : last_focus;
}

static void update_camera(const world *w, const interp_view *v, const render_options *opt, float dt, float t)
{
    const world_body *me = interp_body(v, w->me);
    int round_on = w->phase == PHASE_PLAYING || w->phase == PHASE_RESULT;
    int chase = !opt->overview && round_on && me && me->alive;
    int focus = w->phase == PHASE_LOBBY || w->phase == PHASE_COUNTDOWN ? 0
                : chase ? floor_below(me->y)
                        : busiest_layer(v);
    last_focus = focus;

    float k = cam_ready ? 1.0f - expf(-dt * 2.2f) : 1.0f;
    focus_y += (SIM_LAYER_Y[focus] - focus_y) * k;
    for (int layer = 0; layer < SIM_LAYERS; layer++) {
        float want = layer < focus ? 0.14f : 1.0f;  // floors above the one we watch fade out
        layer_alpha[layer] += (want - layer_alpha[layer]) * (cam_ready ? fminf(1, dt * 4) : 1.0f);
    }

    // What the camera circles around, how far back and up it sits, and how
    // far past the centre it looks.
    Vector3 centre = {0, focus_y, 0};
    float back = 40, up = 52, ahead = 4, look = -1, want_yaw = opt->yaw;
    if (chase) {
        // The mouse tilts it. It stays low enough to be under the floor
        // above, so it comes closer to look down steeply.
        centre = (Vector3){me->x, me->y, me->z};
        up = fminf(20 * sinf(opt->pitch), 11);
        back = up / tanf(opt->pitch);
        ahead = 3, look = 0.5f;
    } else if (w->phase == PHASE_LOBBY) {
        back = 40, up = 46, ahead = 0, look = -8;  // inside the ring of pillars
        want_yaw = t * 0.08f;                      // a slow orbit while people get ready
    }

    // The angle is the player's (mouse or Q/E), and the keys are read
    // relative to it, so it is used as is: what W means on screen and what
    // is sent always agree. Only a big change (leaving the lobby's orbit)
    // swings round smoothly.
    float r = cam_ready ? 1.0f - expf(-dt * 3) : 1.0f;
    float turn = atan2f(sinf(want_yaw - cam_yaw), cosf(want_yaw - cam_yaw));
    if (fabsf(turn) > 0.35f)
        swinging = 1;
    else if (fabsf(turn) < 0.01f)
        swinging = 0;
    cam_yaw += swinging && cam_ready ? turn * r : turn;

    // A tilt with the mouse is used at once, like a turn; a change of view
    // (chase, overview, lobby) glides.
    float glide = chase && was_chase ? 1.0f : r;
    was_chase = chase;
    cam_centre = cam_ready ? Vector3Lerp(cam_centre, centre, r) : centre;
    cam_back += (back - cam_back) * glide;
    cam_up += (up - cam_up) * glide;
    cam_ahead += (ahead - cam_ahead) * glide;
    cam_look += (look - cam_look) * glide;
    float sy = sinf(cam_yaw), cy = cosf(cam_yaw);
    cam.position = (Vector3){cam_centre.x + sy * cam_back, cam_centre.y + cam_up, cam_centre.z + cy * cam_back};
    cam.target = (Vector3){cam_centre.x - sy * cam_ahead, cam_centre.y + cam_look, cam_centre.z - cy * cam_ahead};
    // Wider while we sprint; a bump or breaking into a sprint punches it
    // wider still for a moment.
    static float lens = 45;
    float want_lens = chase ? 52 + 8 * my_sprint : 45;
    lens = cam_ready ? lens + (want_lens - lens) * r : want_lens;
    fov_kick *= expf(-dt * 7);
    cam.fovy = lens + fminf(fov_kick, 12);
    if (shake > 0) {
        Vector3 jolt = {(rnd() - 0.5f) * 0.9f * shake, (rnd() - 0.5f) * 0.5f * shake, (rnd() - 0.5f) * 0.9f * shake};
        cam.position = Vector3Add(cam.position, jolt);
        cam.target = Vector3Add(cam.target, jolt);
    }
    cam_ready = 1;
}

// Tiles are drawn as they were at the moment the view shows.
// A tile as it is drawn: the ones our bean has been on at our own moment,
// the rest at the view's (predict.h). *since: ticks since it was touched.
static int tile_state(const world *w, const interp_view *v, int layer, int index, sim_tile *t, float *since)
{
    double at;
    predict_tile(pred, w, layer, index, v->tick, t, &at);
    *since = (float)(at - (double)t->touch_tick);
    return interp_tile_state(t, at);
}

static void draw_tile(const world *w, const interp_view *v, int layer, int index, float alpha)
{
    sim_tile tile;
    float since;  // ticks since it was touched
    int state = tile_state(w, v, layer, index, &tile, &since);
    const sim_tile *t = &tile;
    int q, r;
    float x, z, y = SIM_LAYER_Y[layer] - 0.4f;
    sim_tile_qr(index, &q, &r);
    sim_tile_center(q, r, &x, &z);
    Color c = LAYER_COLORS[layer];
    Matrix spin = MatrixIdentity();
    if (state == TILE_TOUCHED) {
        // White at once, shaking harder as its moment comes.
        float k = clampf(since / SIM_FALL_TICKS, 0, 1);
        c = TOUCHED;
        x += (rnd() - 0.5f) * 0.18f * k;
        z += (rnd() - 0.5f) * 0.18f * k;
    } else if (state == TILE_GONE) {
        float s = (since - SIM_FALL_TICKS) / SIM_TICK_HZ;
        if (t->touch_tick == 0 || s < 0 || s > 0.8f)
            return;  // long gone, or gone before we joined
        y -= 15.0f * s * s;
        spin = MatrixMultiply(MatrixRotateX(s * 1.5f), MatrixRotateZ(s * 0.8f));
    }
    draw_mesh(hex, ColorAlpha(c, alpha), MatrixMultiply(spin, MatrixTranslate(x, y, z)));
}

static void draw_floors(const world *w, const interp_view *v, int see_through)
{
    for (int layer = 0; layer < SIM_LAYERS; layer++) {
        float a = layer_alpha[layer];
        if ((a < 0.99f) != see_through || a < 0.02f)
            continue;
        for (int i = 0; i < SIM_TILES; i++)
            draw_tile(w, v, layer, i, see_through ? a : 1.0f);
    }
}

// Crumbs when a tile goes, the first time we see it go.
static void watch_tiles(const world *w, const interp_view *v)
{
    for (int layer = 0; layer < SIM_LAYERS; layer++)
        for (int i = 0; i < SIM_TILES; i++) {
            sim_tile t;
            float since;
            int state = tile_state(w, v, layer, i, &t, &since);
            if (state == TILE_GONE && seen_state[layer][i] != TILE_GONE && t.touch_tick != 0 &&
                since - SIM_FALL_TICKS < 3 && rnd() < 0.5f) {
                int q, r;
                float x, z;
                sim_tile_qr(i, &q, &r);
                sim_tile_center(q, r, &x, &z);
                Color colors[2] = {LAYER_COLORS[layer], WHITE};
                burst(x, SIM_LAYER_Y[layer], z, colors, 2, 4, 2);
            }
            seen_state[layer][i] = (uint8_t)state;
        }
}

static void draw_shadow(const world *w, const interp_view *v, const world_body *b)
{
    int q, r;
    if (!sim_world_tile(b->x, b->z, &q, &r))
        return;
    for (int layer = 0; layer < SIM_LAYERS; layer++) {
        float h = SIM_LAYER_Y[layer], since;
        sim_tile t;
        int state = tile_state(w, v, layer, sim_tile_index(q, r), &t, &since);
        if (h > b->y + 0.01f || state == TILE_GONE)
            continue;
        float s = 0.95f * clampf(1.0f - (b->y - h) / 8.0f, 0.4f, 1.0f);
        draw_mesh(disc, ColorAlpha(BLACK, 0.25f), at(b->x, h + 0.03f, b->z, s, 1, s));
        return;
    }
}

static void draw_bean(const world_body *b, const bean_look *lk, Color color, float t)
{
    float speed = sqrtf(b->vx * b->vx + b->vz * b->vz), k = lk->sprint;
    // Sprinting: leaning right into it, stretched out, the feet going twice as fast.
    float lean = fminf(0.35f, speed * 0.04f) + 0.3f * k;
    float bob = b->grounded && speed > 1 ? fabsf(sinf(t * (14 + 12 * k) + b->x)) * (0.25f + 0.1f * k) : 0;
    Matrix stretch = MatrixScale(1 - 0.08f * k, 1 - 0.06f * k, 1 + 0.2f * k);
    // After a bump: squashed flat, wobbling back into shape, knocked back
    // the way it was pushed, all the more the harder the bump.
    float hard = fminf(lk->power, 1.3f);
    float wobble = lk->bump > 0 ? sinf((1 - lk->bump) * 3 * PI) * lk->bump * hard : 0;
    Matrix squash = MatrixScale(1 + 0.45f * wobble, 1 - 0.35f * wobble, 1 + 0.45f * wobble);
    Matrix knock = MatrixRotate((Vector3){lk->push_z, 0, -lk->push_x}, 0.7f * lk->bump * hard);
    // A dive: tipped forward about its middle, flat out and face down.
    Matrix tip = MatrixMultiply(MatrixMultiply(MatrixTranslate(0, -0.9f, 0), MatrixRotateX(1.45f * lk->lie)),
                                MatrixTranslate(0, 0.9f, 0));
    // A shove: a lunge, the mitts punching out and back.
    float u = 1 - lk->shove, punch = lk->shove > 0 ? (u < 0.3f ? u / 0.3f : (1 - u) / 0.7f) : 0;
    Matrix lunge = MatrixMultiply(MatrixRotateX(0.35f * punch), MatrixTranslate(0, 0, 0.5f * punch));
    Matrix root = MatrixMultiply(MatrixMultiply(MatrixRotateY(lk->face), knock), MatrixTranslate(b->x, b->y, b->z));
    Matrix inner = MatrixMultiply(
        MatrixMultiply(MatrixMultiply(MatrixMultiply(MatrixMultiply(MatrixMultiply(squash, stretch), MatrixRotateX(lean)),
                                                     MatrixTranslate(0, bob * (1 - lk->lie), 0)),
                                      tip),
                       lunge),
        root);
    if (lk->flash > 0)
        set_glow((Color){(unsigned char)(140 * lk->flash), (unsigned char)(140 * lk->flash),
                         (unsigned char)(140 * lk->flash), 255});
    draw_mesh(ball, color, MatrixMultiply(at(0, 1.25f, 0, 0.9f, 1.25f, 0.9f), inner));
    if (lk->flash > 0)
        set_glow(BLANK);
    for (int side = -1; side <= 1; side += 2) {
        draw_mesh(ball, WHITE, MatrixMultiply(at(0.32f * side, 1.78f, 0.7f, 0.24f, 0.24f, 0.24f), inner));
        draw_mesh(ball, PUPIL, MatrixMultiply(at(0.32f * side, 1.8f, 0.9f, 0.12f, 0.12f, 0.12f), inner));
        if (punch > 0)  // boxing mitts, out of nowhere, as cartoons do
            draw_mesh(ball, WHITE,
                      MatrixMultiply(at(0.62f * side * (1 - 0.4f * punch), 1.15f, 0.55f + 1.1f * punch, 0.36f, 0.36f, 0.42f),
                                     inner));
    }
}

static void draw_crown(const world_body *b, float t)
{
    Matrix spin = MatrixMultiply(MatrixRotateY(t * 1.2f), MatrixTranslate(b->x, b->y + 3.0f, b->z));
    draw_mesh(pillar, AMBER, MatrixMultiply(MatrixScale(0.6f / 1.8f, 0.3f / 44, 0.6f / 1.8f), spin));
    for (int k = 0; k < 5; k++) {
        float a = (float)k * 2 * PI / 5;
        draw_mesh(cone, AMBER, MatrixMultiply(at(sinf(a) * 0.45f, 0.3f, cosf(a) * 0.45f, 0.16f, 0.45f, 0.16f), spin));
    }
}

static void draw_arena(void)
{
    set_glow(SLIME);  // the slime is lit by nothing but itself
    draw_mesh(slime, BLACK, MatrixTranslate(0, SIM_SLIME_Y, 0));
    set_glow(BLANK);
    for (int k = 0; k < 12; k++) {
        float a = (float)k / 12 * 2 * PI, x = sinf(a) * 46, z = cosf(a) * 46;
        draw_mesh(pillar, PILLAR, MatrixTranslate(x, SIM_SLIME_Y, z));
        draw_mesh(ball, LAYER_COLORS[k % 3], at(x, SIM_SLIME_Y + 45, z, 2.2f, 2.2f, 2.2f));
    }
}

static void step_particles(float dt)
{
    for (int i = 0; i < PARTICLES; i++) {
        particle *p = &parts[i];
        if (p->life <= 0)
            continue;
        p->life -= dt;
        p->vy -= 25 * dt;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        p->z += p->vz * dt;
    }
}

static void draw_particles(void)
{
    for (int i = 0; i < PARTICLES; i++)
        if (parts[i].life > 0)
            DrawBillboard(cam, dot, (Vector3){parts[i].x, parts[i].y, parts[i].z}, parts[i].size,
                          faded(parts[i].color, parts[i].life * 2));
}

static void draw_world(const world *w, const interp_view *v, float t)
{
    float eye[3] = {cam.position.x, cam.position.y, cam.position.z};
    SetShaderValue(lit, loc_view, eye, SHADER_UNIFORM_VEC3);
    draw_arena();
    if (w->have_board)
        draw_floors(w, v, 0);

    if (w->phase == PHASE_PLAYING || w->phase == PHASE_RESULT) {
        rlDisableDepthMask();
        for (int i = 0; i < v->count; i++)
            if (v->bodies[i].alive)
                draw_shadow(w, v, &v->bodies[i]);
        rlEnableDepthMask();
        for (int i = 0; i < v->count; i++) {
            const world_body *b = &v->bodies[i];
            if (!b->alive)
                continue;
            draw_bean(b, look_for(b->id, b->facing), player_color(w, b->id), t);
            const world_player *p = world_player_by_id(w, b->id);
            if (w->phase == PHASE_RESULT && p && p->place == 1)
                draw_crown(b, t);
        }
    }

    rlDisableDepthMask();  // see-through floors and sparks do not hide what is behind them
    if (w->have_board)
        draw_floors(w, v, 1);
    draw_particles();
    rlDrawRenderBatchActive();
    rlEnableDepthMask();
}

// Beans turn smoothly, and a bean that just went into the slime splashes.
static void watch_beans(const world *w, const interp_view *v, float dt)
{
    for (int i = 0; i < v->count; i++) {
        const world_body *b = &v->bodies[i];
        bean_look *lk = look_for(b->id, b->facing);
        float diff = atan2f(sinf(b->facing - lk->face), cosf(b->facing - lk->face));
        lk->face += diff * fminf(1, dt * 12);
        // A little behind: by the frame two beans are seen to touch, the
        // server's push may already have slowed them down.
        float lag = fminf(1, dt / 0.1f);
        lk->lag_vx += (b->vx - lk->lag_vx) * lag;
        lk->lag_vz += (b->vz - lk->lag_vz) * lag;
        // RESULT too: the last one to fall is shown a moment after the server ends the round.
        if (lk->was_alive && !b->alive && (w->phase == PHASE_PLAYING || w->phase == PHASE_RESULT)) {
            Color colors[3] = {{217, 166, 255, 255}, SLIME, WHITE};
            burst(b->x, SIM_SLIME_Y + 0.5f, b->z, colors, 3, 22, 6);
        }
        lk->was_alive = b->alive;
    }
}

static void bumped(bean_look *lk, float nx, float nz, float power)
{
    lk->power = lk->bump > 0 ? fmaxf(lk->power, power) : power;
    lk->bump = 1;
    lk->flash = 1;
    lk->push_x = nx;
    lk->push_z = nz;
}

static void ring(float x, float y, float z, int n, float speed, float life, float size, Color c)
{
    for (int k = 0; k < n; k++) {
        float a = ((float)k + rnd() * 0.5f) / (float)n * 2 * PI;
        emit_sized(x, y, z, cosf(a) * speed, 3, sinf(a) * speed, life, size, c);
    }
}

// Two beans that meet bump: both squash and flash, stars and a shock ring
// fly where they touch, and if one of them is ours the camera jolts, the
// lens punches and a word pops up. The faster they were going, the bigger
// all of it. Judged from where the beans are drawn, so it happens where
// the player sees them touch, whichever moment each one is drawn at.
static void watch_bumps(const world *w, const interp_view *v, float dt)
{
    static const char *const words[] = {"BONK!", "BAM!", "POW!", "BOING!"};
    const float meet = 2 * SIM_BODY_RADIUS + 0.06f, apart = 2 * SIM_BODY_RADIUS + 0.4f;
    for (int i = 0; i < LOOKS; i++) {
        looks[i].bump = fmaxf(0, looks[i].bump - dt / 0.5f);
        looks[i].flash = fmaxf(0, looks[i].flash - dt / 0.12f);
    }
    shake = fmaxf(0, shake - dt / 0.35f);
    for (int i = 0; i < v->count; i++)
        for (int j = i + 1; j < v->count; j++) {
            const world_body *a = &v->bodies[i], *b = &v->bodies[j];
            bean_look *la = look_for(a->id, a->facing), *lb = look_for(b->id, b->facing);
            long ia = la - looks, ib = lb - looks;
            uint8_t *contact = &touching[ia < ib ? ia : ib][ia < ib ? ib : ia];
            float dx = b->x - a->x, dz = b->z - a->z, d = sqrtf(dx * dx + dz * dz);
            if (!a->alive || !b->alive || fabsf(a->y - b->y) > 1.6f || d > apart) {
                *contact = 0;
                continue;
            }
            if (*contact || d > meet)
                continue;
            *contact = 1;
            float nx = d > 0 ? dx / d : 1, nz = d > 0 ? dz / d : 0;
            // How fast they were closing in: a brush in passing is a nudge,
            // running into someone standing about 1, head-on 1.6.
            float closing = (la->lag_vx - lb->lag_vx) * nx + (la->lag_vz - lb->lag_vz) * nz;
            float power = clampf(0.3f + closing / 9, 0.3f, 1.6f);
            bumped(la, -nx, -nz, power);
            bumped(lb, nx, nz, power);
            float cx = a->x + dx / 2, cy = (a->y + b->y) / 2 + 1.4f, cz = a->z + dz / 2;
            Color stars[3] = {WHITE, AMBER, {255, 236, 160, 255}};
            for (int k = 0, n = 8 + (int)(18 * power); k < n; k++) {
                float ang = rnd() * 2 * PI, sp = (0.4f + rnd()) * (4 + 3 * power);
                emit_sized(cx, cy, cz, cosf(ang) * sp, 3 + rnd() * 6, sinf(ang) * sp, 0.5f + rnd() * 0.5f,
                           0.8f + 0.6f * power * rnd(), stars[k % 3]);
            }
            ring(cx, cy - 0.8f, cz, 12 + (int)(12 * power), 6 + 5 * power, 0.3f, 0.6f + 0.5f * power, WHITE);
            if (a->id == w->me || b->id == w->me) {
                shake = fmaxf(shake, power);
                fov_kick += 4 * power;
                if (power >= 0.6f) {
                    pops[pop_head] = (pop){cx, cy + 1.2f, cz, 0.8f, power, words[(int)(rnd() * 4) % 4]};
                    pop_head = (pop_head + 1) % POPS;
                }
            }
        }
}

// A bean that breaks into a sprint kicks up a ring of dust (and, if it is
// ours, the lens widens); while it sprints, dust puffs under its feet and
// the air streams past it.
static void watch_sprints(const world *w, const interp_view *v, float dt)
{
    const Color dust = {255, 238, 228, 255}, air = {255, 255, 255, 200};
    my_sprint = 0;
    for (int i = 0; i < v->count; i++) {
        const world_body *b = &v->bodies[i];
        if (!b->alive)
            continue;
        bean_look *lk = look_for(b->id, b->facing);
        float speed = sqrtf(b->vx * b->vx + b->vz * b->vz);
        float k = clampf((speed - SIM_SPRINT_FROM) / (SIM_SPRINT_SPEED - SIM_SPRINT_FROM), 0, 1);
        lk->sprint += (k - lk->sprint) * fminf(1, dt * 10);
        if (b->id == w->me)
            my_sprint = lk->sprint;
        if (!lk->sprinting && k > 0.6f && b->grounded) {
            lk->sprinting = 1;
            ring(b->x, b->y + 0.3f, b->z, 20, 8, 0.4f, 1.4f, dust);
            if (b->id == w->me)
                fov_kick += 5;
        } else if (lk->sprinting && k < 0.2f) {
            lk->sprinting = 0;
        }
        if (!lk->sprinting || speed < 1)
            continue;
        float fx = b->vx / speed, fz = b->vz / speed;
        lk->dust -= dt;
        if (lk->dust <= 0 && b->grounded) {
            lk->dust = 0.05f;
            for (int side = -1; side <= 1; side += 2)
                emit_sized(b->x - fx * 0.7f + fz * 0.4f * (float)side, b->y + 0.2f,
                           b->z - fz * 0.7f - fx * 0.4f * (float)side, -fx * 2 + (rnd() - 0.5f) * 2, 2 + rnd() * 2,
                           -fz * 2 + (rnd() - 0.5f) * 2, 0.4f, 1.1f + rnd() * 0.6f, dust);
        }
        if (rnd() < dt * 40) {
            float side = (rnd() - 0.5f) * 2.4f, h = 0.4f + rnd() * 2;
            emit_sized(b->x + fz * side, b->y + h, b->z - fx * side, -fx * 3, 1, -fz * 3, 0.2f, 0.5f, air);
        }
    }
}

// Dives and shoves. A diving bean tips flat and the air streams past; it
// lands with a splash of dust and slides on its belly, and gets up just
// before it can move again. A shove: the mitts punch out, a fan of air
// flies ahead, and whoever is in front, as drawn, is knocked back with
// stars (and if it involves us, the camera jolts and a word pops up).
static void watch_moves(const world *w, const interp_view *v, float dt)
{
    static const char *const words[] = {"WHAM!", "SHOVE!", "OOF!"};
    const Color dust = {255, 238, 228, 255}, air = {255, 255, 255, 200};
    for (int i = 0; i < v->count; i++) {
        const world_body *b = &v->bodies[i];
        bean_look *lk = look_for(b->id, b->facing);
        lk->shove = fmaxf(0, lk->shove - dt / 0.3f);
        if (!b->alive) {
            lk->lie = 0;
            continue;
        }
        float speed = sqrtf(b->vx * b->vx + b->vz * b->vz);
        float want = b->move == MOVE_DIVE ? 1 : b->move == MOVE_DOWN && b->move_ticks > 3 ? 1 : 0;
        lk->lie += (want - lk->lie) * fminf(1, dt * (want > lk->lie ? 16 : 9));
        if (b->move == MOVE_DIVE && lk->was_move != MOVE_DIVE) {
            ring(b->x, b->y + 0.6f, b->z, 10, 4, 0.3f, 0.9f, air);
            if (b->id == w->me)
                fov_kick += 4;
        }
        if (b->move == MOVE_DOWN && lk->was_move == MOVE_DIVE)
            ring(b->x, b->y + 0.3f, b->z, 22, 7, 0.4f, 1.4f, dust);  // belly flop
        if (speed > 1 && b->move == MOVE_DIVE && rnd() < dt * 50) {
            float fx = b->vx / speed, fz = b->vz / speed, side = (rnd() - 0.5f) * 1.8f;
            emit_sized(b->x + fz * side, b->y + 0.6f + rnd() * 0.8f, b->z - fx * side, -fx * 3, 1, -fz * 3, 0.2f, 0.5f, air);
        }
        if (speed > 2 && b->move == MOVE_DOWN && b->grounded && rnd() < dt * 40)
            emit_sized(b->x + (rnd() - 0.5f), b->y + 0.2f, b->z + (rnd() - 0.5f), (rnd() - 0.5f) * 2, 2 + rnd() * 2,
                       (rnd() - 0.5f) * 2, 0.35f, 1.0f + rnd() * 0.6f, dust);
        lk->was_move = b->move;

        if (b->shoving && !lk->was_shoving) {
            lk->shove = 1;
            float fx = sinf(b->facing), fz = cosf(b->facing);
            for (int k = 0; k < 11; k++) {  // a fan of air, the width of the shove
                float a = ((float)k / 10 - 0.5f) * 2.4f, ax = fx * cosf(a) + fz * sinf(a), az = fz * cosf(a) - fx * sinf(a);
                emit_sized(b->x + ax * 1.2f, b->y + 1.2f, b->z + az * 1.2f, ax * 9, 2, az * 9, 0.22f, 0.7f, air);
            }
            for (int j = 0; j < v->count; j++) {
                const world_body *o = &v->bodies[j];
                float dx = o->x - b->x, dz = o->z - b->z, d = sqrtf(dx * dx + dz * dz);
                if (j == i || !o->alive || fabsf(o->y - b->y) > 1.6f || d > SIM_SHOVE_RANGE + 0.4f || d <= 0 ||
                    (dx * fx + dz * fz) / d < 0.3f)
                    continue;
                bumped(look_for(o->id, o->facing), dx / d, dz / d, 1.3f);
                Color stars[3] = {WHITE, AMBER, {255, 236, 160, 255}};
                burst(o->x - dx / d * 0.8f, o->y + 1.5f, o->z - dz / d * 0.8f, stars, 3, 18, 6);
                if (o->id == w->me || b->id == w->me) {
                    shake = fmaxf(shake, 1.2f);
                    fov_kick += 5;
                    pops[pop_head] = (pop){o->x, o->y + 2.6f, o->z, 0.8f, 1.2f, words[(int)(rnd() * 3) % 3]};
                    pop_head = (pop_head + 1) % POPS;
                }
            }
        }
        lk->was_shoving = b->shoving;
    }
}

// ===== HUD =====

static Font display_face(void) { return display_loaded ? display_font : body_font; }

static void text(const char *s, float x, float y, float size, Color c)
{
    DrawTextEx(body_font, s, (Vector2){x, y}, size, size * 0.02f, c);
}

static float text_width(const char *s, float size) { return MeasureTextEx(body_font, s, size, size * 0.02f).x; }

static void label(const char *s, float x, float y, float size, Color c)  // small caps-style eyebrow
{
    DrawTextEx(display_face(), s, (Vector2){x, y}, size, size * 0.16f, c);
}

static float label_width(const char *s, float size) { return MeasureTextEx(display_face(), s, size, size * 0.16f).x; }

static void big(const char *s, float cx, float cy, float size, Color fill, Color edge)
{
    Font f = display_face();
    Vector2 m = MeasureTextEx(f, s, size, size * 0.03f);
    Vector2 p = {cx - m.x / 2, cy - m.y / 2};
    float e = fmaxf(2, size / 40);
    for (int k = 0; k < 16; k++) {
        float a = (float)k * PI / 8;
        DrawTextEx(f, s, (Vector2){p.x + cosf(a) * e, p.y + sinf(a) * e}, size, size * 0.03f, edge);
    }
    DrawTextEx(f, s, p, size, size * 0.03f, fill);
}

static void box(float x, float y, float w, float h, float radius, Color c)
{
    float shorter = fminf(w, h);
    DrawRectangleRounded((Rectangle){x, y, w, h}, shorter > 0 ? clampf(2 * radius / shorter, 0, 1) : 0, 8, c);
}

static void card(float x, float y, float w, float h)
{
    box(x, y, w, h, 12, PANEL);
    DrawRectangleRoundedLinesEx((Rectangle){x, y, w, h}, clampf(24 / fminf(w, h), 0, 1), 8, 1, RULE);
}

static void triangle(Vector2 a, Vector2 b, Vector2 c, Color col)
{
    float cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (cross > 0)
        DrawTriangle(a, c, b, col);
    else
        DrawTriangle(a, b, c, col);
}

static void draw_crown_icon(float x, float y, float s)
{
    // The crown from the prototype's results card, 64 x 48 units.
    static const float pts[7][2] = {{6, 40}, {10, 12}, {23, 25}, {32, 6}, {41, 25}, {54, 12}, {58, 40}};
    static const int tris[5][3] = {{0, 1, 2}, {2, 3, 4}, {4, 5, 6}, {0, 2, 4}, {0, 4, 6}};
    Vector2 p[7];
    for (int i = 0; i < 7; i++)
        p[i] = (Vector2){x + pts[i][0] * s, y + pts[i][1] * s};
    for (int i = 0; i < 7; i++)
        DrawLineEx(p[i], p[(i + 1) % 7], 4 * s, AMBER_INK);
    for (int i = 0; i < 5; i++)
        triangle(p[tris[i][0]], p[tris[i][1]], p[tris[i][2]], AMBER);
    box(x + 5 * s, y + 39 * s, 54 * s, 7 * s, 2 * s, AMBER_INK);
    box(x + 6 * s, y + 40 * s, 52 * s, 5 * s, 1.5f * s, AMBER);
}

static int in_front(Vector3 p)
{
    Vector3 f = Vector3Subtract(cam.target, cam.position), d = Vector3Subtract(p, cam.position);
    return Vector3DotProduct(f, d) > 0;
}

static void draw_tag(const world *w, const world_body *b)
{
    const world_player *p = world_player_by_id(w, b->id);
    Vector3 head = {b->x, b->y + 3.9f, b->z};
    if (!p || !in_front(head))
        return;
    int mine = b->id == w->me;
    Vector2 s = GetWorldToScreen(head, cam);
    float size = mine ? 18 : 14, tw = text_width(p->name, size), bw = tw + (mine ? 22 : 14), bh = size + 10;
    if (mine) {
        box(s.x - bw / 2, s.y - bh - 8, bw, bh, 6, AMBER);
        triangle((Vector2){s.x - 8, s.y - 9}, (Vector2){s.x, s.y}, (Vector2){s.x + 8, s.y - 9}, AMBER);
        text(p->name, s.x - tw / 2, s.y - bh - 8 + 5, size, AMBER_INK);
    } else {
        box(s.x - bw / 2, s.y - bh, bw, bh, 4, ColorAlpha(BOOTH, 0.6f));
        text(p->name, s.x - tw / 2, s.y - bh + 5, size, FG);
    }
}

// Our own tag always. Of the others only the few nearest to us (or, while
// we watch, to where the camera looks), so that a full room stays
// readable, plus the winner's once the round is over.
static void draw_tags(const world *w, const interp_view *v)
{
    const world_body *me = interp_body(v, w->me);
    int alive_me = me && me->alive;
    Vector3 from = alive_me ? (Vector3){me->x, me->y, me->z} : cam.target;
    int pick[HF_MAX_PLAYERS], n = 0;
    float dist[HF_MAX_PLAYERS];
    for (int i = 0; i < v->count; i++) {
        const world_body *b = &v->bodies[i];
        const world_player *p = world_player_by_id(w, b->id);
        if (!b->alive || !p || b->id == w->me)
            continue;
        float dx = b->x - from.x, dz = b->z - from.z, d = sqrtf(dx * dx + dz * dz);
        if (w->phase == PHASE_RESULT && p->place == 1)
            d = -1;  // first in line
        else if (d > TAG_RADIUS || fabsf(b->y - from.y) > 6)
            continue;
        int k = n++;
        for (; k > 0 && dist[k - 1] > d; k--) {
            pick[k] = pick[k - 1];
            dist[k] = dist[k - 1];
        }
        pick[k] = i;
        dist[k] = d;
    }
    for (int k = 0; k < n && k < TAG_OTHERS; k++)
        draw_tag(w, &v->bodies[pick[k]]);
    if (alive_me)
        draw_tag(w, me);  // last, on top
}

// The word over a bump of ours: in big, then rising and fading.
static void draw_pops(float dt)
{
    for (int i = 0; i < POPS; i++) {
        pop *p = &pops[i];
        if (p->life <= 0)
            continue;
        p->life -= dt;
        float age = 0.8f - p->life;
        Vector3 at3 = {p->x, p->y + age * 2, p->z};
        if (p->life <= 0 || !in_front(at3))
            continue;
        Vector2 s = GetWorldToScreen(at3, cam);
        float grow = 1 + 0.8f * clampf(1 - age * 10, 0, 1);  // in big, settles at once
        float size = (34 + 26 * p->size) * grow;
        big(p->word, s.x, s.y, size, faded(WHITE, p->life * 4), faded(SIGNAL, p->life * 4));
    }
}

static void draw_alive(const interp_view *v)
{
    char count[16], of[24];
    snprintf(count, sizeof count, "%d", interp_alive_count(v));
    snprintf(of, sizeof of, "of %d", v->count);
    float x = 16, y = 16, bw = 104;
    box(x, y, bw, 96, 4, BOOTH);
    label("ALIVE", x + (bw - label_width("ALIVE", 14)) / 2, y + 10, 14, AMBER);
    Vector2 m = MeasureTextEx(display_face(), count, 52, 1);
    DrawTextEx(display_face(), count, (Vector2){x + (bw - m.x) / 2, y + 26}, 52, 1, FG);
    text(of, x + (bw - text_width(of, 14)) / 2, y + 74, 14, MUTED);
}

static void draw_feed(const world *w, const interp_view *v, uint64_t now_ms)
{
    float right = (float)GetScreenWidth() - 16, y = 16;
    for (int i = w->note_count - 1; i >= 0; i--) {  // newest on top
        const world_note *n = &w->notes[i];
        float age = (float)(now_ms - n->at_ms) / 1000.0f, a = clampf((5.0f - age) / 0.5f, 0, 1);
        // Our own knock-out is on our own moment (predict.h), the others' on the view's.
        double moment = n->player == w->me && pred->shown_valid ? pred->shown_tick : v->tick;
        if (age > 5.0f || (n->knockout && moment < (double)n->tick))
            continue;  // faded, or the bean has not reached the slime on screen yet
        float size = 15, h = 26;
        if (n->knockout) {
            const world_player *p = world_player_by_id(w, n->player);
            int mine = n->player == w->me;
            const char *name = mine ? "You" : p ? p->name : "someone";
            char tail[24];
            snprintf(tail, sizeof tail, "out  #%d", n->place);
            float nw = text_width(name, size), tw = text_width(tail, size), bw = 34 + nw + 8 + tw + 10;
            box(right - bw, y, bw, h, 3, faded(mine ? SIGNAL : BOOTH, a));
            DrawCircleV((Vector2){right - bw + 16, y + h / 2}, 5, faded(player_color(w, n->player), a));
            text(name, right - bw + 28, y + 4, size, faded(mine ? WHITE : FG, a));
            text(tail, right - bw + 28 + nw + 8, y + 4, size, faded(mine ? SIGNAL_INK : MUTED, a));
        } else {
            float bw = text_width(n->text, size) + 20;
            box(right - bw, y, bw, h, 3, faded(BOOTH, a));
            text(n->text, right - bw + 10, y + 4, size, faded(FG, a));
        }
        y += h + 4;
    }
}

static void draw_lobby(const world *w, const render_options *opt)
{
    int rows = w->player_count > 0 ? w->player_count : 1, ready = 0;
    float bw = 460, bh = 150 + (float)rows * 30;
    float x = ((float)GetScreenWidth() - bw) / 2, y = fmaxf(24, ((float)GetScreenHeight() - bh) / 2 - 30);
    card(x, y, bw, bh);
    label("LOBBY", x + 26, y + 22, 15, AMBER);
    DrawTextEx(display_face(), "HEX FALL", (Vector2){x + 26, y + 40}, 44, 2, FG);
    char players[32];
    snprintf(players, sizeof players, "%d player%s", w->player_count, w->player_count == 1 ? "" : "s");
    text(players, x + bw - 26 - text_width(players, 15), y + 26, 15, MUTED);
    DrawLineEx((Vector2){x + 26, y + 96}, (Vector2){x + bw - 26, y + 96}, 1, RULE);
    for (int i = 0; i < w->player_count; i++) {
        const world_player *p = &w->players[i];
        int is_ready = (p->flags & RP_READY) != 0;
        float row = y + 108 + (float)i * 30;
        ready += is_ready;
        DrawCircleV((Vector2){x + 34, row + 10}, 7, PLAYER_COLORS[p->color % 16]);
        text(p->name, x + 52, row, 18, p->id == w->me ? AMBER : FG);
        const char *state = is_ready ? "READY" : "...";
        label(state, x + bw - 26 - label_width(state, 14), row + 2, 14, is_ready ? GOOD : MUTED);
    }
    char hint[64];
    if (opt->ready && ready < w->player_count)
        snprintf(hint, sizeof hint, "You are ready. Waiting for %d more.", w->player_count - ready);
    else if (opt->ready)
        snprintf(hint, sizeof hint, "You are ready. Waiting for more players to join.");
    else
        snprintf(hint, sizeof hint, "Press ENTER when you are ready");
    text(hint, x + 26, y + bh - 36, 17, opt->ready ? FG : AMBER);
}

static void draw_result(const world *w, uint64_t now_ms)
{
    float since = (float)(now_ms - phase_seen_ms) / 1000.0f;
    if (since < 1.2f)
        return;  // first a moment to see the winner with the crown
    const world_player *winner = NULL, *me = world_player_by_id(w, w->me);
    for (int i = 0; i < w->player_count; i++)
        if (w->players[i].place == 1)
            winner = &w->players[i];
    char title[64], sub[48], next[48];
    if (!winner)
        snprintf(title, sizeof title, "Nobody made it");
    else if (winner->id == w->me)
        snprintf(title, sizeof title, "You take the crown!");
    else
        snprintf(title, sizeof title, "%s takes the crown", winner->name);
    if (me && me->place)
        snprintf(sub, sizeof sub, "You placed #%d of %d", me->place, w->body_count);
    else
        snprintf(sub, sizeof sub, "You watched this round");
    int left = (int)ceilf((float)(int32_t)(w->phase_end_tick - w->tick) / SIM_TICK_HZ);
    snprintf(next, sizeof next, "Back to the lobby in %d s", left < 0 ? 0 : left);
    need_text(title);

    float sw = (float)GetScreenWidth(), sh = (float)GetScreenHeight();
    DrawRectangle(0, 0, (int)sw, (int)sh, (Color){8, 11, 13, 120});
    float bw = fmaxf(360, text_width(title, 26) + 60), bh = 200, x = (sw - bw) / 2, y = (sh - bh) / 2;
    card(x, y, bw, bh);
    draw_crown_icon(sw / 2 - 32, y + 22, 1);
    text(title, (sw - text_width(title, 26)) / 2, y + 86, 26, FG);
    text(title, (sw - text_width(title, 26)) / 2 + 0.7f, y + 86, 26, FG);  // a touch bolder
    text(sub, (sw - text_width(sub, 16)) / 2, y + 126, 16, MUTED);
    text(next, (sw - text_width(next, 14)) / 2, y + 158, 14, MUTED);
}

static void pill(const char *s, float y, Color bg, Color fg)
{
    float size = 17, tw = text_width(s, size), bw = tw + 32;
    box(((float)GetScreenWidth() - bw) / 2, y, bw, size + 14, (size + 14) / 2, bg);
    text(s, ((float)GetScreenWidth() - tw) / 2, y + 7, size, fg);
}

// What our bean can do right now: shove (it fills up again in a second)
// and dive (not while diving or lying down).
static void draw_moves(const sim_body *b, float cx, float y)
{
    struct {
        const char *name;
        float ready;  // 0..1
    } moves[2] = {
        {"SHOVE", b->move != MOVE_NONE ? 0 : 1 - (float)b->shove_cooldown / SIM_SHOVE_COOLDOWN},
        {"DIVE", b->move == MOVE_NONE ? 1 : 0},
    };
    float bw = 96, gap = 10, x = cx - bw - gap / 2;
    for (int i = 0; i < 2; i++, x += bw + gap) {
        int ready = moves[i].ready >= 1;
        box(x, y, bw, 30, 6, BOOTH);
        box(x + 4, y + 22, (bw - 8) * clampf(moves[i].ready, 0, 1), 4, 2, ready ? AMBER : MUTED);
        label(moves[i].name, x + (bw - label_width(moves[i].name, 13)) / 2, y + 5, 13, ready ? AMBER : MUTED);
    }
}

static void draw_hud(const world *w, const interp_view *v, const net_status *st, const render_options *opt,
                     uint64_t now_ms)
{
    float sw = (float)GetScreenWidth(), sh = (float)GetScreenHeight();
    // Whether we play this round is the newest news; whether we are out is
    // what the screen shows.
    const world_body *in_round = world_body_by_id(w, w->me), *me = interp_body(v, w->me);

    switch (w->phase) {
    case PHASE_LOBBY:
        draw_lobby(w, opt);
        break;
    case PHASE_COUNTDOWN: {
        int left = (int)ceilf((float)(int32_t)(w->phase_end_tick - w->tick) / SIM_TICK_HZ);
        left = left < 1 ? 1 : left;
        if (left != last_count) {
            last_count = left;
            count_seen_ms = now_ms;
        }
        float swell = 1 + 0.35f * clampf(1 - (float)(now_ms - count_seen_ms) / 250.0f, 0, 1);
        char digit[12];
        snprintf(digit, sizeof digit, "%d", left);
        big(digit, sw / 2, sh * 0.32f, 150 * swell, AMBER, AMBER_INK);
        break;
    }
    case PHASE_PLAYING: {
        draw_alive(v);
        float since = (float)(now_ms - phase_seen_ms) / 1000.0f;
        if (phase_before == PHASE_COUNTDOWN && since < 0.8f)
            big("GO!", sw / 2, sh * 0.32f, 150 * (1 + 0.3f * clampf(1 - since * 4, 0, 1)), AMBER, AMBER_INK);
        // The floor holds for the first moment of a round (phase_end_tick).
        double now_tick = pred && pred->shown_valid ? pred->shown_tick : (double)w->tick;
        double hold = ((double)w->phase_end_tick - now_tick) / SIM_TICK_HZ;
        if (in_round && hold > 0) {
            char s[48];
            snprintf(s, sizeof s, "The floor holds for %d s", (int)ceil(hold));
            pill(s, fmaxf(64, sh * 0.32f - 130), AMBER, AMBER_INK);  // above GO!, clear of our tag
        }
        if (!in_round)
            pill("Watching - you join the next round", sh - 110, BOOTH, FG);
        else if (me && !me->alive)
            pill("You are out - watching the rest", sh - 110, SIGNAL, WHITE);
        break;
    }
    case PHASE_RESULT:
        draw_alive(v);
        draw_result(w, now_ms);
        break;
    }
    draw_feed(w, v, now_ms);

    if (w->phase == PHASE_PLAYING && pred && pred->active && me && me->alive)
        draw_moves(&pred->body, sw / 2, sh - 84);

    if (st->server_version) {
        char update[96];
        snprintf(update, sizeof update, "The server runs version %u and this game version %u: please update",
                 st->server_version, HF_PROTOCOL_VERSION);
        pill(update, 20, SIGNAL, WHITE);
    } else if (st->state != NET_CONNECTED || !w->welcomed) {
        const char *what = st->state == NET_RESYNCING      ? "Catching up with the server..."
                           : st->server_closed             ? "The server has shut down. Waiting for it to come back..."
                           : st->state == NET_RECONNECTING ? "Connection lost, reconnecting..."
                                                           : "Connecting...";
        pill(what, 20, SIGNAL, WHITE);
    }

    const char *keys = w->phase == PHASE_LOBBY ? "ENTER ready   TAB network"
                       : opt->mouse_look ? "WASD move   SPACE jump   LEFT CLICK shove   RIGHT CLICK dive   ESC free the mouse   C camera   TAB network"
                                         : "WASD move   SPACE jump   F shove   SHIFT dive   click to turn with the mouse   C camera   TAB network";
    float kw = text_width(keys, 13);
    box(sw - kw - 34, sh - 40, kw + 18, 26, 4, BOOTH);
    text(keys, sw - kw - 25, sh - 34, 13, FG);
}

// The screen has stopped and waits for snapshots (interp.h): a spinner
// where the connection's own notices go. Faded in, so that a short wait
// does not flash.
static void draw_waiting(const interp *ip, float t)
{
    float a = clampf(((float)ip->waiting_ms - 100) / 200, 0, 1);
    if (a <= 0)
        return;
    const char *s = "Waiting for the server";
    float size = 17, tw = text_width(s, size), bh = size + 14, bw = tw + 32 + 26;
    float x = ((float)GetScreenWidth() - bw) / 2, y = 20;
    box(x, y, bw, bh, bh / 2, faded(BOOTH, a));
    Vector2 c = {x + 24, y + bh / 2};
    float start = fmodf(t * 300, 360);
    DrawRing(c, 6, 9, 0, 360, 32, faded(MUTED, 0.5f * a));
    DrawRing(c, 6, 9, start, start + 110, 16, faded(AMBER, a));
    text(s, x + 42, y + 7, size, faded(FG, a));
}

static void draw_network_panel(const world *w, const interp *ip, const predict *pr, const net_status *st)
{
    char lines[9][160];
    double frames = ip->frames ? (double)ip->frames : 1;
    snprintf(lines[0], sizeof lines[0], "Connection  %s   sessions %llu   resyncs %llu   clock %s",
             net_state_name(st->state), (unsigned long long)st->sessions, (unsigned long long)st->resyncs,
             st->clock_valid ? "synced" : "not synced");
    snprintf(lines[1], sizeof lines[1], "RTT  %.1f ms   floor %.1f ms   jitter %.1f ms", st->rtt_ms, st->rtt_min_ms,
             st->jitter_ms);
    snprintf(lines[2], sizeof lines[2], "Packets  in %llu   out %llu   resent %llu", (unsigned long long)st->packets_in,
             (unsigned long long)st->packets_out, (unsigned long long)st->resends);
    snprintf(lines[3], sizeof lines[3], "Snapshots  tick %u   lost %.1f%%   95%% within %.0f ms   too late %llu",
             w->tick, 100 * ip->loss, ip->late_ms, (unsigned long long)ip->too_late);
    if (ip->mode == INTERP_NONE)
        snprintf(lines[4], sizeof lines[4], "Smoothing  none: the newest snapshot as it is");
    else
        snprintf(lines[4], sizeof lines[4], "Smoothing  %s   others drawn %.0f ms in the past", interp_mode_name(ip->mode),
                 ip->delay_ms);
    snprintf(lines[5], sizeof lines[5], "Screen  stutter %.1f ms   guessed %.1f%%   waited %.1f%%   %d fps", ip->stutter_ms,
             100 * (double)ip->frames_guessed / frames, 100 * (double)ip->frames_waiting / frames, GetFPS());
    if (ip->guess_errors)
        snprintf(lines[6], sizeof lines[6], "Guess  %s   off by %.2f on average, %.2f at most", interp_guess_name(ip->guess),
                 ip->guess_error_sum / (double)ip->guess_errors, ip->guess_error_max);
    else
        snprintf(lines[6], sizeof lines[6], "Guess  %s   nothing guessed yet", interp_guess_name(ip->guess));
    // Without prediction a press shows once the server has used it (the
    // inputs ahead of it) and the snapshot has waited its turn on screen.
    double felt = pr->ahead * 1000.0 / SIM_TICK_HZ + ip->delay_ms;
    if (!pr->enabled)
        snprintf(lines[7], sizeof lines[7], "Prediction  off: your moves show after ~%.0f ms", felt);
    else if (!pr->snapshots)
        snprintf(lines[7], sizeof lines[7], "Prediction  on: waiting for a round");
    else
        snprintf(lines[7], sizeof lines[7], "Prediction  on: moves show at once, not after ~%.0f ms   corrected %llu times, %.2f on average",
                 felt, (unsigned long long)pr->corrections, pr->corrections ? pr->correction_sum / (double)pr->corrections : 0);
    const netsim_cfg *in = &st->inbound;
    if (in->delay_ms == 0 && in->jitter_ms == 0 && in->loss <= 0)
        snprintf(lines[8], sizeof lines[8], "Simulated bad network  off");
    else
        snprintf(lines[8], sizeof lines[8], "Simulated bad network  +%d..%d ms, %.0f%% lost", in->delay_ms,
                 in->delay_ms + in->jitter_ms, 100 * in->loss);
    int n = 9;
    float size = 14, row = 19, wide = 0;
    for (int i = 0; i < n; i++)
        wide = fmaxf(wide, text_width(lines[i], size));
    const char *keys = "I smoothing   G guess   P prediction   N bad network";
    wide = fmaxf(wide, label_width("NETWORK", 13) + 24 + text_width(keys, 13));
    float h = 34 + (float)n * row, y = (float)GetScreenHeight() - h - 14;
    box(14, y, wide + 28, h, 4, BOOTH);
    label("NETWORK", 28, y + 10, 13, AMBER);
    text(keys, 28 + wide - text_width(keys, 13), y + 9, 13, MUTED);
    for (int i = 0; i < n; i++)
        text(lines[i], 28, y + 28 + (float)i * row, size, FG);
}

// ===== frame =====

void render_frame(const world *w, const interp *ip, const predict *pr, const net_status *st,
                  const render_options *opt, uint64_t now_ms)
{
    // The others as the interpolation shows them, our own bean and the
    // others near it as the prediction has them.
    static interp_view scene;
    predict_scene(pr, w, &ip->view, &scene);
    pred = pr;
    const interp_view *v = &scene;
    float dt = last_frame_ms ? (float)(now_ms - last_frame_ms) / 1000.0f : 0.0f;
    float t = (float)(now_ms - start_ms) / 1000.0f;
    last_frame_ms = now_ms;
    dt = fminf(dt, 0.1f);
    if (w->phase != last_phase) {
        phase_before = last_phase;
        last_phase = w->phase;
        phase_seen_ms = now_ms;
    }

    for (int i = 0; i < w->player_count; i++)
        need_text(w->players[i].name);
    for (int i = 0; i < w->note_count; i++)
        need_text(w->notes[i].text);
    if (codepoints_added) {
        codepoints_added = 0;
        build_body_font();
    }

    if (w->have_board)
        watch_tiles(w, v);
    watch_beans(w, v, dt);
    if (w->phase == PHASE_PLAYING || w->phase == PHASE_RESULT) {
        watch_bumps(w, v, dt);
        watch_sprints(w, v, dt);
        watch_moves(w, v, dt);
    }
    step_particles(dt);
    update_camera(w, v, opt, dt, t);

    BeginDrawing();
    ClearBackground(SKY);
    BeginMode3D(cam);
    draw_world(w, v, t);
    EndMode3D();

    if (w->phase == PHASE_PLAYING || w->phase == PHASE_RESULT)
        draw_tags(w, v);
    draw_pops(dt);
    draw_hud(w, v, st, opt, now_ms);
    if (st->state == NET_CONNECTED && w->welcomed)
        draw_waiting(ip, t);
    if (opt->show_network)
        draw_network_panel(w, ip, pr, st);
    EndDrawing();
}
