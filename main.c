#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <pspgum.h>
#include <psppower.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

PSP_MODULE_INFO("RDR_PSP", 0, 1, 3);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

/* -------------------------------------------------------------------------
 * Display & World Constants
 * ------------------------------------------------------------------------- */
#define BUF_WIDTH   512
#define SCR_WIDTH   480
#define SCR_HEIGHT  272

#define FRAME_SIZE  (BUF_WIDTH * SCR_HEIGHT * 4)
#define FB_ADDR_0   ((void*)0)
#define FB_ADDR_1   ((void*)FRAME_SIZE)
#define ZB_ADDR     ((void*)(FRAME_SIZE * 2))

#define TERRAIN_SIZE    52
#define TERRAIN_STEP    2.6f
#define TERRAIN_HALF    ((TERRAIN_SIZE * TERRAIN_STEP) * 0.5f)
#define TERRAIN_VERTS   ((TERRAIN_SIZE - 1) * (TERRAIN_SIZE - 1) * 6)

#define TEX_SIZE        64
#define NUM_WEAPONS     4
#define NUM_BUILDINGS   7
#define NUM_PROPS       14
#define NUM_TREES       34
#define NUM_ROCKS       12
#define NUM_NPCS        9   /* 3 NPC archetypes repeated 3 times each */

#ifndef M_PI
#define M_PI 3.14159265358979323846f
#endif

/* -------------------------------------------------------------------------
 * Vertex & Entity Structs
 * ------------------------------------------------------------------------- */
typedef struct {
    float u, v;
    unsigned int color;
    float x, y, z;
} TexColorVertex;

typedef struct {
    unsigned int color;
    float x, y, z;
} ColorVertex;

typedef struct {
    float x, z;
    float w, h, d;
    float yaw;
    int has_porch;
    int is_tower;
} Building;

typedef struct {
    float x, z;
    float w, h, d;
    int kind; /* 0 = crate, 1 = barrel, 2 = fence segment */
    float yaw;
} Prop;

typedef struct {
    float x, z;
    float height;
    float radius;
    int kind; /* 0 = pine, 1 = oak/cottonwood, 2 = desert shrub */
} Tree;

typedef struct {
    float x, z;
    float sx, sy, sz;
} Rock;

typedef struct {
    const char *name;
    int ammo;
    int max_ammo;
    float fire_cooldown;
} Weapon;

typedef struct {
    int archetype; /* 0 = Townsfolk, 1 = Rancher, 2 = Lawman */
    float x, y, z;
    float yaw;
    float anim_phase;
    float home_x, home_z;
    float target_x, target_z;
    float wait_timer;
    float greet_timer;
    float stagger_timer;
    float vx, vz;
} NPC;

/* -------------------------------------------------------------------------
 * Global Arrays & State (declared BEFORE all helper functions)
 * ------------------------------------------------------------------------- */
static unsigned int __attribute__((aligned(16))) g_list[262144];
static TexColorVertex __attribute__((aligned(16))) g_terrain_verts[TERRAIN_VERTS];
static float g_heightmap[TERRAIN_SIZE][TERRAIN_SIZE];

/* Procedural textures (ABGR 8888, 64x64) */
static unsigned int __attribute__((aligned(16))) g_tex_dirt[TEX_SIZE * TEX_SIZE];
static unsigned int __attribute__((aligned(16))) g_tex_wood[TEX_SIZE * TEX_SIZE];
static unsigned int __attribute__((aligned(16))) g_tex_roof[TEX_SIZE * TEX_SIZE];
static unsigned int __attribute__((aligned(16))) g_tex_grass[TEX_SIZE * TEX_SIZE];

static Building g_buildings[NUM_BUILDINGS] = {
    { -10.5f,  -4.5f, 6.8f, 4.2f, 5.2f,  0.00f, 1, 0 }, /* Saloon */
    { -10.5f,   7.5f, 5.8f, 3.3f, 4.8f,  0.00f, 1, 0 }, /* General Store */
    {  10.5f,  -4.5f, 6.0f, 3.4f, 5.0f,  0.00f, 1, 0 }, /* Sheriff Office */
    {  10.8f,   8.0f, 7.2f, 3.8f, 5.8f,  0.00f, 1, 0 }, /* Livery Stable */
    {  -2.2f, -15.0f, 6.4f, 3.5f, 4.8f,  0.00f, 0, 0 }, /* Bank / Hall */
    {   6.2f, -16.2f, 5.4f, 3.2f, 4.6f,  0.00f, 0, 0 }, /* Blacksmith */
    { -15.5f, -14.5f, 3.2f, 7.0f, 3.2f,  0.00f, 0, 1 }  /* Water Tower */
};

static Prop g_props[NUM_PROPS] = {
    {  -6.2f,  -1.8f, 1.0f, 0.9f, 1.0f, 0, 0.1f },
    {  -6.0f,  -3.0f, 0.7f, 1.0f, 0.7f, 1, 0.0f },
    {   6.2f,  -1.5f, 0.7f, 1.0f, 0.7f, 1, 0.0f },
    {   6.5f,  -2.8f, 1.1f, 0.9f, 1.0f, 0, -0.2f },
    {  -6.2f,   5.2f, 1.1f, 0.85f, 1.0f, 0, 0.3f },
    {   6.3f,   5.5f, 2.8f, 0.9f, 0.2f, 2, 1.57f },
    {  -6.4f,   1.8f, 2.8f, 0.9f, 0.2f, 2, 1.57f },
    {  -8.0f,  13.5f, 4.5f, 0.9f, 0.2f, 2, 0.0f },
    {   8.0f,  13.5f, 4.5f, 0.9f, 0.2f, 2, 0.0f },
    { -14.5f,   2.0f, 4.0f, 0.9f, 0.2f, 2, 1.57f },
    {  14.5f,   2.0f, 4.0f, 0.9f, 0.2f, 2, 1.57f },
    {   1.8f, -11.5f, 0.8f, 1.0f, 0.8f, 1, 0.0f },
    {  -5.5f, -12.0f, 1.0f, 0.9f, 1.0f, 0, 0.2f },
    {   4.2f,  10.8f, 2.6f, 0.9f, 0.2f, 2, 0.0f }
};

static Tree g_trees[NUM_TREES] = {
    { -18.5f, -19.0f, 8.8f, 3.0f, 0 }, { -12.0f, -23.0f, 9.5f, 3.3f, 0 },
    {  -5.5f, -24.5f, 8.2f, 2.9f, 1 }, {   0.5f, -25.0f, 9.8f, 3.2f, 0 },
    {   7.0f, -23.5f, 8.6f, 3.1f, 1 }, {  13.5f, -20.0f, 9.2f, 3.3f, 0 },
    {  19.0f, -15.0f, 7.8f, 2.8f, 1 }, {  21.0f,  -7.0f, 8.4f, 3.0f, 0 },
    {  20.5f,   1.5f, 7.4f, 2.7f, 1 }, {  21.5f,  11.0f, 8.9f, 3.1f, 0 },
    { -20.0f,  -9.0f, 8.1f, 2.9f, 1 }, { -21.0f,   0.5f, 8.7f, 3.0f, 0 },
    { -20.5f,  10.0f, 7.6f, 2.8f, 1 }, { -15.5f,  20.5f, 8.4f, 3.0f, 0 },
    {  -7.0f,  24.0f, 7.8f, 2.9f, 1 }, {   7.5f,  23.5f, 8.2f, 3.0f, 1 },
    {  16.0f,  20.0f, 8.9f, 3.2f, 0 }, {  -9.0f, -31.0f,10.5f, 3.6f, 0 },
    {   3.0f, -32.0f,10.2f, 3.5f, 0 }, {  14.0f, -29.0f, 9.6f, 3.4f, 0 },
    { -22.5f, -26.0f, 9.4f, 3.3f, 0 }, {  24.5f, -22.0f, 9.8f, 3.4f, 0 },
    { -27.0f,  -4.0f, 8.9f, 3.2f, 1 }, {  27.0f,   3.0f, 8.6f, 3.1f, 1 },
    /* Desert shrubs & bushes */
    { -13.0f,  -9.5f, 1.4f, 1.3f, 2 }, {  13.2f,  -9.8f, 1.3f, 1.2f, 2 },
    {  -8.2f,  16.2f, 1.5f, 1.4f, 2 }, {   8.8f,  16.0f, 1.4f, 1.2f, 2 },
    { -16.8f,  12.5f, 1.3f, 1.1f, 2 }, {  16.2f,  13.0f, 1.5f, 1.3f, 2 },
    {   2.5f, -20.0f, 1.4f, 1.3f, 2 }, {  -4.0f, -19.5f, 1.3f, 1.2f, 2 },
    {  15.5f,  -1.0f, 1.2f, 1.1f, 2 }, { -16.0f,   5.2f, 1.3f, 1.2f, 2 }
};

static Rock g_rocks[NUM_ROCKS] = {
    { -19.5f, -14.0f, 2.4f, 1.4f, 2.0f }, {  19.0f, -11.5f, 2.8f, 1.6f, 2.2f },
    { -22.0f,  15.0f, 3.2f, 1.9f, 2.6f }, {  22.5f,  15.5f, 2.6f, 1.5f, 2.1f },
    {  -1.0f, -28.0f, 3.6f, 2.2f, 2.9f }, {  11.5f, -26.5f, 2.9f, 1.7f, 2.4f },
    { -12.5f,  25.5f, 2.5f, 1.3f, 2.0f }, {  12.0f,  26.0f, 3.0f, 1.8f, 2.5f },
    { -25.0f,   6.0f, 2.2f, 1.2f, 1.9f }, {  24.8f,  -2.5f, 2.5f, 1.5f, 2.1f },
    {  -4.5f,  18.5f, 1.6f, 0.9f, 1.4f }, {   5.2f,  18.8f, 1.8f, 1.0f, 1.5f }
};

static NPC g_npcs[NUM_NPCS] = {
    /* 3 Townsfolk */
    { 0, -4.8f, 0,  -3.5f, 1.57f, 0, -4.8f,  -3.5f, -4.8f,   3.5f, 0.0f, 0, 0, 0, 0 },
    { 0, -4.5f, 0,   6.5f, 3.14f, 0, -4.5f,   6.5f, -4.5f,   0.0f, 1.2f, 0, 0, 0, 0 },
    { 0,  0.5f, 0,  -9.5f, 0.00f, 0,  0.5f,  -9.5f,  4.0f,  -9.5f, 0.5f, 0, 0, 0, 0 },
    /* 3 Ranchers */
    { 1,  4.8f, 0,   6.5f, -1.57f, 0, 4.8f,   6.5f,  4.8f,   1.0f, 0.8f, 0, 0, 0, 0 },
    { 1, -2.5f, 0,  11.0f,  0.80f, 0,-2.5f,  11.0f,  3.2f,  11.0f, 1.5f, 0, 0, 0, 0 },
    { 1,  3.5f, 0, -12.5f,  2.20f, 0, 3.5f, -12.5f, -1.5f, -12.5f, 0.3f, 0, 0, 0, 0 },
    /* 3 Lawmen */
    { 2,  4.6f, 0,  -3.8f, -1.57f, 0, 4.6f,  -3.8f,  4.6f,   2.8f, 0.2f, 0, 0, 0, 0 },
    { 2, -1.2f, 0,  -4.2f,  0.00f, 0,-1.2f,  -4.2f, -1.2f,   4.8f, 1.0f, 0, 0, 0, 0 },
    { 2,  1.8f, 0,  -1.0f,  3.14f, 0, 1.8f,  -1.0f,  1.8f,  -8.0f, 0.6f, 0, 0, 0, 0 }
};

static Weapon g_weapons[NUM_WEAPONS] = {
    { "REVOLVER",  6,  6, 0.30f },
    { "REPEATER",  7,  7, 0.46f },
    { "SHOTGUN",   2,  2, 0.78f },
    { "RIFLE",     5,  5, 0.92f }
};

static volatile int g_running = 1;

/* Player State */
static float g_player_x = 0.0f;
static float g_player_y = 0.0f;
static float g_player_z = 9.5f;
static float g_player_vx = 0.0f;
static float g_player_vy = 0.0f;
static float g_player_vz = 0.0f;
static float g_player_yaw = 3.14159f;
static float g_player_anim = 0.0f;
static int   g_player_grounded = 1;
static float g_stamina = 1.0f;
static float g_melee_timer = 0.0f;
static float g_fire_timer = 0.0f;
static float g_muzzle_timer = 0.0f;
static int   g_on_horse = 0;

/* Horse State */
static float g_horse_x = 4.2f;
static float g_horse_z = 4.8f;
static float g_horse_yaw = 2.65f;
static float g_horse_anim = 0.0f;

/* Camera, HUD & Interaction State */
static float g_cam_yaw = 3.14159f;
static float g_dust_time = 0.0f;
static int   g_weapon_wheel_open = 0;
static int   g_active_weapon = 0;
static int   g_nearest_npc = -1;
static float g_greet_banner_timer = 0.0f;
static int   g_greet_archetype = 0;

/* -------------------------------------------------------------------------
 * PSP Exit Callbacks
 * ------------------------------------------------------------------------- */
static int exit_callback(int arg1, int arg2, void *common) {
    (void)arg1; (void)arg2; (void)common;
    g_running = 0;
    return 0;
}

static int callback_thread(SceSize args, void *argp) {
    (void)args; (void)argp;
    int cbid = sceKernelCreateCallback("Exit Callback", exit_callback, NULL);
    sceKernelRegisterExitCallback(cbid);
    sceKernelSleepThreadCB();
    return 0;
}

static int setup_callbacks(void) {
    int thid = sceKernelCreateThread("update_thread", callback_thread, 0x11, 0xFA0, 0, 0);
    if (thid >= 0) sceKernelStartThread(thid, 0, 0);
    return thid;
}

/* -------------------------------------------------------------------------
 * Color & Hash Helpers
 * ------------------------------------------------------------------------- */
static unsigned int pack_abgr(int r, int g, int b, int a) {
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    if (a < 0) a = 0; else if (a > 255) a = 255;
    return ((unsigned int)a << 24) | ((unsigned int)b << 16)
         | ((unsigned int)g << 8)  | (unsigned int)r;
}

static int hash2d(int x, int y) {
    int n = x * 374761393 + y * 668265263;
    n = (n ^ (n >> 13)) * 1274126177;
    return (n ^ (n >> 16)) & 255;
}

/* -------------------------------------------------------------------------
 * Procedural Texture Generator (below g_tex_* arrays)
 * ------------------------------------------------------------------------- */
static void build_textures(void) {
    for (int y = 0; y < TEX_SIZE; y++) {
        for (int x = 0; x < TEX_SIZE; x++) {
            int idx = y * TEX_SIZE + x;
            int n = hash2d(x, y);
            int n2 = hash2d(x / 2, y / 2);

            int grain = (n - 128) / 8 + (n2 - 128) / 6;
            int rut = (int)(sinf((float)x * 0.196f) * 7.0f);
            g_tex_dirt[idx] = pack_abgr(168 + grain + rut,
                                        142 + grain + rut,
                                        104 + grain + rut / 2, 255);

            int seam = ((x % 8) == 0) ? -26 : 0;
            int wgrain = (hash2d(x, y / 4) - 128) / 9;
            g_tex_wood[idx] = pack_abgr(96 + wgrain + seam,
                                        80 + wgrain + seam,
                                        64 + wgrain + seam, 255);

            int sy = ((y % 8) == 0) ? -22 : 0;
            int sx = (((x + ((y / 8) & 1) * 4) % 8) == 0) ? -14 : 0;
            int rn = (n - 128) / 14;
            g_tex_roof[idx] = pack_abgr(82 + rn + sy + sx,
                                        72 + rn + sy + sx,
                                        64 + rn + sy + sx, 255);

            int gn = (n - 128) / 10 + (n2 - 128) / 9;
            g_tex_grass[idx] = pack_abgr(86 + gn, 98 + gn, 62 + gn / 2, 255);
        }
    }
}

/* -------------------------------------------------------------------------
 * Terrain Builder & Height Sampler (below g_heightmap / g_terrain_verts)
 * ------------------------------------------------------------------------- */
static float terrain_sample_height(float wx, float wz) {
    float gx = (wx + TERRAIN_HALF) / TERRAIN_STEP;
    float gz = (wz + TERRAIN_HALF) / TERRAIN_STEP;
    if (gx < 0.0f) gx = 0.0f;
    if (gz < 0.0f) gz = 0.0f;
    if (gx > (float)(TERRAIN_SIZE - 2)) gx = (float)(TERRAIN_SIZE - 2);
    if (gz > (float)(TERRAIN_SIZE - 2)) gz = (float)(TERRAIN_SIZE - 2);

    int ix = (int)gx, iz = (int)gz;
    float fx = gx - (float)ix, fz = gz - (float)iz;
    float h00 = g_heightmap[iz][ix];
    float h10 = g_heightmap[iz][ix + 1];
    float h01 = g_heightmap[iz + 1][ix];
    float h11 = g_heightmap[iz + 1][ix + 1];
    float h0 = h00 + (h10 - h00) * fx;
    float h1 = h01 + (h11 - h01) * fx;
    return h0 + (h1 - h0) * fz;
}

static void build_terrain(void) {
    for (int z = 0; z < TERRAIN_SIZE; z++) {
        for (int x = 0; x < TERRAIN_SIZE; x++) {
            float wx = x * TERRAIN_STEP - TERRAIN_HALF;
            float wz = z * TERRAIN_STEP - TERRAIN_HALF;
            float d = sqrtf(wx * wx + wz * wz);
            float h = 0.0f;
            if (d > 20.0f) {
                float blend = (d - 20.0f) / 26.0f;
                if (blend > 1.0f) blend = 1.0f;
                float hills = sinf(wx * 0.085f) * cosf(wz * 0.075f) * 3.8f
                            + sinf((wx - wz) * 0.045f) * 2.4f;
                if (d > 42.0f) hills += (d - 42.0f) * 0.55f;
                h = hills * blend;
            }
            g_heightmap[z][x] = h;
        }
    }

    int idx = 0;
    for (int z = 0; z < TERRAIN_SIZE - 1; z++) {
        for (int x = 0; x < TERRAIN_SIZE - 1; x++) {
            float x0 = x * TERRAIN_STEP - TERRAIN_HALF;
            float z0 = z * TERRAIN_STEP - TERRAIN_HALF;
            float x1 = x0 + TERRAIN_STEP;
            float z1 = z0 + TERRAIN_STEP;
            float h00 = g_heightmap[z][x];
            float h10 = g_heightmap[z][x + 1];
            float h01 = g_heightmap[z + 1][x];
            float h11 = g_heightmap[z + 1][x + 1];

            float cx = x0 + TERRAIN_STEP * 0.5f;
            float cz = z0 + TERRAIN_STEP * 0.5f;
            float main_road = expf(-(cx * cx) / 55.0f);
            float cross_road = expf(-((cz - 2.0f) * (cz - 2.0f)) / 42.0f);
            float road = main_road > cross_road ? main_road : cross_road;
            float patch = (float)hash2d(x, z) / 255.0f;

            /* Blend warm dusty road into olive frontier grass outside town */
            int tr = (int)(128 + road * 96 + patch * 18);
            int tg = (int)(134 + road * 66 + patch * 14);
            int tb = (int)(92  + road * 58 + patch * 10);
            if (h00 > 2.5f) { tr += 16; tg -= 12; tb -= 12; }
            unsigned int col = pack_abgr(tr, tg, tb, 255);

            float u0 = x0 * 0.35f, v0 = z0 * 0.35f;
            float u1 = x1 * 0.35f, v1 = z1 * 0.35f;

            g_terrain_verts[idx++] = (TexColorVertex){ u0, v0, col, x0, h00, z0 };
            g_terrain_verts[idx++] = (TexColorVertex){ u0, v1, col, x0, h01, z1 };
            g_terrain_verts[idx++] = (TexColorVertex){ u1, v0, col, x1, h10, z0 };
            g_terrain_verts[idx++] = (TexColorVertex){ u1, v0, col, x1, h10, z0 };
            g_terrain_verts[idx++] = (TexColorVertex){ u0, v1, col, x0, h01, z1 };
            g_terrain_verts[idx++] = (TexColorVertex){ u1, v1, col, x1, h11, z1 };
        }
    }
    sceKernelDcacheWritebackInvalidateAll();
}

/* -------------------------------------------------------------------------
 * Drawing Helpers
 * ------------------------------------------------------------------------- */
static void bind_texture(unsigned int *tex) {
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexImage(0, TEX_SIZE, TEX_SIZE, TEX_SIZE, tex);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_REPEAT, GU_REPEAT);
}

static void draw_box(float cx, float cy, float cz, float w, float h, float d, unsigned int color) {
    float hw = w * 0.5f, hh = h * 0.5f, hd = d * 0.5f;
    ColorVertex *v = (ColorVertex *)sceGuGetMemory(36 * sizeof(ColorVertex));
    if (!v) return;

    float x0 = cx - hw, x1 = cx + hw;
    float y0 = cy - hh, y1 = cy + hh;
    float z0 = cz - hd, z1 = cz + hd;

    unsigned int c_dark = (color & 0xFF000000u)
        | ((((color >> 16) & 0xFFu) * 3 / 4) << 16)
        | ((((color >>  8) & 0xFFu) * 3 / 4) << 8)
        | ((color & 0xFFu) * 3 / 4);

    int i = 0;
    v[i++] = (ColorVertex){ color,  x0, y0, z1 }; v[i++] = (ColorVertex){ color,  x1, y0, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z1 };
    v[i++] = (ColorVertex){ color,  x0, y0, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z1 }; v[i++] = (ColorVertex){ color,  x0, y1, z1 };
    v[i++] = (ColorVertex){ c_dark, x1, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x0, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x0, y1, z0 };
    v[i++] = (ColorVertex){ c_dark, x1, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x0, y1, z0 }; v[i++] = (ColorVertex){ c_dark, x1, y1, z0 };
    v[i++] = (ColorVertex){ c_dark, x0, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x0, y0, z1 }; v[i++] = (ColorVertex){ c_dark, x0, y1, z1 };
    v[i++] = (ColorVertex){ c_dark, x0, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x0, y1, z1 }; v[i++] = (ColorVertex){ c_dark, x0, y1, z0 };
    v[i++] = (ColorVertex){ color,  x1, y0, z1 }; v[i++] = (ColorVertex){ color,  x1, y0, z0 }; v[i++] = (ColorVertex){ color,  x1, y1, z0 };
    v[i++] = (ColorVertex){ color,  x1, y0, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z0 }; v[i++] = (ColorVertex){ color,  x1, y1, z1 };
    v[i++] = (ColorVertex){ color,  x0, y1, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z0 };
    v[i++] = (ColorVertex){ color,  x0, y1, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z0 }; v[i++] = (ColorVertex){ color,  x0, y1, z0 };
    v[i++] = (ColorVertex){ c_dark, x0, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x1, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x1, y0, z1 };
    v[i++] = (ColorVertex){ c_dark, x0, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x1, y0, z1 }; v[i++] = (ColorVertex){ c_dark, x0, y0, z1 };

    sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 36, 0, v);
}

static void draw_tex_box(float cx, float cy, float cz, float w, float h, float d,
                         unsigned int c_lit, unsigned int c_shade, float uv_scale) {
    float hw = w * 0.5f, hh = h * 0.5f, hd = d * 0.5f;
    TexColorVertex *v = (TexColorVertex *)sceGuGetMemory(36 * sizeof(TexColorVertex));
    if (!v) return;

    float x0 = cx - hw, x1 = cx + hw;
    float y0 = cy - hh, y1 = cy + hh;
    float z0 = cz - hd, z1 = cz + hd;
    float uw = w * uv_scale, vh = h * uv_scale, ud = d * uv_scale;

    int i = 0;
    v[i++] = (TexColorVertex){ 0, vh, c_shade, x0, y0, z1 }; v[i++] = (TexColorVertex){ uw, vh, c_shade, x1, y0, z1 }; v[i++] = (TexColorVertex){ uw, 0, c_lit, x1, y1, z1 };
    v[i++] = (TexColorVertex){ 0, vh, c_shade, x0, y0, z1 }; v[i++] = (TexColorVertex){ uw, 0,  c_lit,   x1, y1, z1 }; v[i++] = (TexColorVertex){ 0,  0, c_lit, x0, y1, z1 };
    v[i++] = (TexColorVertex){ 0, vh, c_shade, x1, y0, z0 }; v[i++] = (TexColorVertex){ uw, vh, c_shade, x0, y0, z0 }; v[i++] = (TexColorVertex){ uw, 0, c_lit, x0, y1, z0 };
    v[i++] = (TexColorVertex){ 0, vh, c_shade, x1, y0, z0 }; v[i++] = (TexColorVertex){ uw, 0,  c_lit,   x0, y1, z0 }; v[i++] = (TexColorVertex){ 0,  0, c_lit, x1, y1, z0 };
    v[i++] = (TexColorVertex){ 0, vh, c_shade, x0, y0, z0 }; v[i++] = (TexColorVertex){ ud, vh, c_shade, x0, y0, z1 }; v[i++] = (TexColorVertex){ ud, 0, c_shade, x0, y1, z1 };
    v[i++] = (TexColorVertex){ 0, vh, c_shade, x0, y0, z0 }; v[i++] = (TexColorVertex){ ud, 0,  c_shade, x0, y1, z1 }; v[i++] = (TexColorVertex){ 0,  0, c_shade, x0, y1, z0 };
    v[i++] = (TexColorVertex){ 0, vh, c_lit,   x1, y0, z1 }; v[i++] = (TexColorVertex){ ud, vh, c_lit,   x1, y0, z0 }; v[i++] = (TexColorVertex){ ud, 0, c_lit,   x1, y1, z0 };
    v[i++] = (TexColorVertex){ 0, vh, c_lit,   x1, y0, z1 }; v[i++] = (TexColorVertex){ ud, 0,  c_lit,   x1, y1, z0 }; v[i++] = (TexColorVertex){ 0,  0, c_lit,   x1, y1, z1 };
    v[i++] = (TexColorVertex){ 0, ud, c_lit,   x0, y1, z1 }; v[i++] = (TexColorVertex){ uw, ud, c_lit,   x1, y1, z1 }; v[i++] = (TexColorVertex){ uw, 0, c_lit,   x1, y1, z0 };
    v[i++] = (TexColorVertex){ 0, ud, c_lit,   x0, y1, z1 }; v[i++] = (TexColorVertex){ uw, 0,  c_lit,   x1, y1, z0 }; v[i++] = (TexColorVertex){ 0,  0, c_lit,   x0, y1, z0 };
    v[i++] = (TexColorVertex){ 0, ud, c_shade, x0, y0, z0 }; v[i++] = (TexColorVertex){ uw, ud, c_shade, x1, y0, z0 }; v[i++] = (TexColorVertex){ uw, 0, c_shade, x1, y0, z1 };
    v[i++] = (TexColorVertex){ 0, ud, c_shade, x0, y0, z0 }; v[i++] = (TexColorVertex){ uw, 0,  c_shade, x1, y0, z1 }; v[i++] = (TexColorVertex){ 0,  0, c_shade, x0, y0, z1 };

    sceGumDrawArray(GU_TRIANGLES,
        GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D,
        36, 0, v);
}

static void draw_pitched_roof(float w, float base_y, float peak_h, float d) {
    float hw = w * 0.5f + 0.35f, hd = d * 0.5f + 0.35f;
    unsigned int c_lit = 0xFFE6DCC8, c_dark = 0xFF8C8274;
    TexColorVertex *v = (TexColorVertex *)sceGuGetMemory(18 * sizeof(TexColorVertex));
    if (!v) return;
    int i = 0;
    v[i++] = (TexColorVertex){ 0, 1, c_dark, -hw, base_y, -hd };
    v[i++] = (TexColorVertex){ 0, 0, c_lit,   0,  base_y + peak_h, -hd };
    v[i++] = (TexColorVertex){ 2, 0, c_lit,   0,  base_y + peak_h,  hd };
    v[i++] = (TexColorVertex){ 0, 1, c_dark, -hw, base_y, -hd };
    v[i++] = (TexColorVertex){ 2, 0, c_lit,   0,  base_y + peak_h,  hd };
    v[i++] = (TexColorVertex){ 2, 1, c_dark, -hw, base_y,  hd };
    v[i++] = (TexColorVertex){ 0, 0, c_lit,   0,  base_y + peak_h, -hd };
    v[i++] = (TexColorVertex){ 0, 1, c_lit,   hw, base_y, -hd };
    v[i++] = (TexColorVertex){ 2, 1, c_lit,   hw, base_y,  hd };
    v[i++] = (TexColorVertex){ 0, 0, c_lit,   0,  base_y + peak_h, -hd };
    v[i++] = (TexColorVertex){ 2, 1, c_lit,   hw, base_y,  hd };
    v[i++] = (TexColorVertex){ 2, 0, c_lit,   0,  base_y + peak_h,  hd };
    v[i++] = (TexColorVertex){ 0, 1, c_dark, -hw, base_y,  hd };
    v[i++] = (TexColorVertex){ 1, 0, c_dark,  0,  base_y + peak_h,  hd };
    v[i++] = (TexColorVertex){ 2, 1, c_dark,  hw, base_y,  hd };
    v[i++] = (TexColorVertex){ 2, 1, c_dark,  hw, base_y, -hd };
    v[i++] = (TexColorVertex){ 1, 0, c_dark,  0,  base_y + peak_h, -hd };
    v[i++] = (TexColorVertex){ 0, 1, c_dark, -hw, base_y, -hd };
    sceGumDrawArray(GU_TRIANGLES,
        GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D,
        18, 0, v);
}

static void draw_rect_2d(float x, float y, float w, float h, unsigned int color) {
    ColorVertex *v = (ColorVertex *)sceGuGetMemory(6 * sizeof(ColorVertex));
    if (!v) return;
    v[0] = (ColorVertex){ color, x,     y,     0.0f };
    v[1] = (ColorVertex){ color, x + w, y,     0.0f };
    v[2] = (ColorVertex){ color, x + w, y + h, 0.0f };
    v[3] = (ColorVertex){ color, x,     y,     0.0f };
    v[4] = (ColorVertex){ color, x + w, y + h, 0.0f };
    v[5] = (ColorVertex){ color, x,     y + h, 0.0f };
    sceGuDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 6, 0, v);
}

static void draw_disc_2d(float cx, float cy, float rx, float ry,
                         unsigned int c_center, unsigned int c_edge, int segs) {
    ColorVertex *v = (ColorVertex *)sceGuGetMemory((segs * 3) * sizeof(ColorVertex));
    if (!v) return;
    int idx = 0;
    for (int i = 0; i < segs; i++) {
        float a0 = (float)i * 2.0f * M_PI / (float)segs;
        float a1 = (float)(i + 1) * 2.0f * M_PI / (float)segs;
        v[idx++] = (ColorVertex){ c_center, cx, cy, 0.0f };
        v[idx++] = (ColorVertex){ c_edge, cx + cosf(a0) * rx, cy + sinf(a0) * ry, 0.0f };
        v[idx++] = (ColorVertex){ c_edge, cx + cosf(a1) * rx, cy + sinf(a1) * ry, 0.0f };
    }
    sceGuDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, segs * 3, 0, v);
}

/* -------------------------------------------------------------------------
 * Articulated 3D Character Model (shared by Player & 3 NPC archetypes)
 * ------------------------------------------------------------------------- */
static void draw_humanoid(float x, float y, float z, float yaw, float anim,
                          unsigned int c_coat, unsigned int c_pants,
                          unsigned int c_skin, unsigned int c_hat,
                          int has_rifle, int waving, int pushing) {
    float swing = sinf(anim) * 0.20f;
    float bob = fabsf(sinf(anim)) * 0.04f;

    sceGumLoadIdentity();
    ScePspFVector3 pos = { x, y + bob, z };
    sceGumTranslate(&pos);
    sceGumRotateY(yaw);

    /* Boots & legs */
    draw_box(-0.13f, 0.42f,  swing, 0.18f, 0.84f, 0.20f, c_pants);
    draw_box( 0.13f, 0.42f, -swing, 0.18f, 0.84f, 0.20f, c_pants);
    draw_box(-0.13f, 0.09f,  swing + 0.04f, 0.19f, 0.18f, 0.26f, 0xFF1A1D22);
    draw_box( 0.13f, 0.09f, -swing + 0.04f, 0.19f, 0.18f, 0.26f, 0xFF1A1D22);

    /* Torso / vest / coat */
    draw_box(0.0f, 1.18f, 0.0f, 0.50f, 0.68f, 0.28f, c_coat);
    draw_box(0.0f, 0.88f, 0.0f, 0.52f, 0.10f, 0.30f, 0xFF202A36); /* belt */

    /* Arms */
    draw_box(-0.34f, 1.18f, -swing * 0.8f, 0.15f, 0.60f, 0.16f, c_coat);
    if (waving) {
        draw_box(0.36f, 1.62f, 0.12f, 0.15f, 0.56f, 0.16f, c_coat);
    } else if (pushing) {
        draw_box(0.28f, 1.30f, 0.42f, 0.16f, 0.16f, 0.58f, c_coat);
    } else {
        draw_box(0.34f, 1.18f, swing * 0.8f, 0.15f, 0.60f, 0.16f, c_coat);
    }

    /* Optional rifle slung on back */
    if (has_rifle) {
        draw_box(0.08f, 1.32f, -0.19f, 0.08f, 0.92f, 0.08f, 0xFF243A52);
    }

    /* Head & wide-brimmed cowboy hat */
    draw_box(0.0f, 1.69f, 0.0f, 0.28f, 0.30f, 0.28f, c_skin);
    draw_box(0.0f, 1.85f, 0.0f, 0.58f, 0.06f, 0.58f, c_hat);
    draw_box(0.0f, 1.94f, 0.0f, 0.32f, 0.15f, 0.34f, c_hat);
}

/* -------------------------------------------------------------------------
 * Atmosphere, Sun & Dust
 * ------------------------------------------------------------------------- */
static void render_sky_and_sun(void) {
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_FOG);
    sceGuDisable(GU_TEXTURE_2D);

    ColorVertex *v = (ColorVertex *)sceGuGetMemory(6 * sizeof(ColorVertex));
    if (v) {
        unsigned int c_top = pack_abgr(182, 206, 226, 255);
        unsigned int c_hor = pack_abgr(236, 212, 166, 255);
        v[0] = (ColorVertex){ c_top, 0, 0, 0 };
        v[1] = (ColorVertex){ c_top, 480, 0, 0 };
        v[2] = (ColorVertex){ c_hor, 480, 152, 0 };
        v[3] = (ColorVertex){ c_top, 0, 0, 0 };
        v[4] = (ColorVertex){ c_hor, 480, 152, 0 };
        v[5] = (ColorVertex){ c_hor, 0, 152, 0 };
        sceGuDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 6, 0, v);
    }

    float rel = 3.38f - g_cam_yaw;
    while (rel >  M_PI) rel -= 2.0f * M_PI;
    while (rel < -M_PI) rel += 2.0f * M_PI;
    if (fabsf(rel) < 1.35f) {
        float sx = 240.0f - rel * 240.0f;
        float sy = 56.0f;
        sceGuEnable(GU_BLEND);
        sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE, 0, 0);
        draw_disc_2d(sx, sy, 90, 62, pack_abgr(255, 224, 152, 92), pack_abgr(255, 196, 110, 0), 20);
        draw_disc_2d(sx, sy, 32, 32, pack_abgr(255, 248, 220, 170), pack_abgr(255, 218, 140, 0), 20);
        sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
        draw_disc_2d(sx, sy, 14, 14, pack_abgr(255, 255, 242, 255), pack_abgr(255, 245, 200, 120), 16);
        sceGuDisable(GU_BLEND);
    }

    sceGuEnable(GU_DEPTH_TEST);
    sceGuEnable(GU_FOG);
}

static void render_dust_haze(void) {
    sceGuDisable(GU_TEXTURE_2D);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuDepthMask(GU_TRUE);

    const float puffs[6][3] = {
        { -8.0f,  2.0f, 1.4f }, { -2.5f, -5.0f, 1.5f }, {  4.0f,  0.5f, 1.5f },
        {  7.0f, -6.0f, 1.6f }, {  0.0f, -10.5f, 1.8f }, { -3.5f,  6.0f, 1.2f }
    };

    for (int i = 0; i < 6; i++) {
        float px = puffs[i][0] + sinf(g_dust_time * 0.35f + (float)i) * 1.6f;
        float pz = puffs[i][1];
        float py = terrain_sample_height(px, pz) + puffs[i][2];

        sceGumLoadIdentity();
        ScePspFVector3 pos = { px, py, pz };
        sceGumTranslate(&pos);
        sceGumRotateY(g_cam_yaw);

        ColorVertex *v = (ColorVertex *)sceGuGetMemory(6 * sizeof(ColorVertex));
        if (!v) continue;
        unsigned int c_mid = pack_abgr(218, 192, 146, 48);
        unsigned int c_top = pack_abgr(218, 192, 146, 0);
        v[0] = (ColorVertex){ c_mid, -9.0f, -1.6f, 0 };
        v[1] = (ColorVertex){ c_mid,  9.0f, -1.6f, 0 };
        v[2] = (ColorVertex){ c_top,  9.0f,  3.0f, 0 };
        v[3] = (ColorVertex){ c_mid, -9.0f, -1.6f, 0 };
        v[4] = (ColorVertex){ c_top,  9.0f,  3.0f, 0 };
        v[5] = (ColorVertex){ c_top, -9.0f,  3.0f, 0 };
        sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 6, 0, v);
    }

    sceGuDepthMask(GU_FALSE);
    sceGuDisable(GU_BLEND);
}

/* -------------------------------------------------------------------------
 * Circular Minimap & HUD
 * ------------------------------------------------------------------------- */
static void render_minimap(void) {
    const float mx = 52.0f, my = 222.0f, mr = 38.0f;
    draw_disc_2d(mx, my, mr + 2.5f, mr + 2.5f, 0xD0151515, 0xD0151515, 24);
    draw_disc_2d(mx, my, mr, mr, 0xD86C6A5B, 0xD8504E42, 24);

    /* Stamina bar accent under minimap */
    draw_rect_2d(mx - 26.0f, my + mr + 4.0f, 52.0f, 4.0f, 0x90151515);
    draw_rect_2d(mx - 25.0f, my + mr + 5.0f, 50.0f * g_stamina, 2.0f, 0xFF88DD88);

    float px = g_on_horse ? g_horse_x : g_player_x;
    float pz = g_on_horse ? g_horse_z : g_player_z;
    const float scale = 1.45f;

    /* Building footprints */
    for (int i = 0; i < NUM_BUILDINGS; i++) {
        float dx = (g_buildings[i].x - px) * scale;
        float dz = (g_buildings[i].z - pz) * scale;
        if ((dx * dx + dz * dz) < (mr - 5.0f) * (mr - 5.0f)) {
            draw_rect_2d(mx + dx - 3.0f, my - dz - 3.0f, 6.0f, 6.0f, 0xCC9A8C72);
        }
    }

    /* NPC blips */
    for (int i = 0; i < NUM_NPCS; i++) {
        float dx = (g_npcs[i].x - px) * scale;
        float dz = (g_npcs[i].z - pz) * scale;
        if ((dx * dx + dz * dz) < (mr - 4.0f) * (mr - 4.0f)) {
            unsigned int c = (g_npcs[i].archetype == 2) ? 0xFFEEBB55 : 0xFFE0E0E0;
            draw_disc_2d(mx + dx, my - dz, 1.8f, 1.8f, c, c, 8);
        }
    }

    /* Horse blip */
    if (!g_on_horse) {
        float hx = (g_horse_x - px) * scale;
        float hz = (g_horse_z - pz) * scale;
        if ((hx * hx + hz * hz) < (mr - 4.0f) * (mr - 4.0f)) {
            draw_disc_2d(mx + hx, my - hz, 2.6f, 2.6f, 0xFF66CC66, 0xFF66CC66, 10);
        }
    }

    draw_disc_2d(mx, my, 2.8f, 2.8f, 0xFFFFFFFF, 0xFFD0D0D0, 10);
}

static void render_hud(void) {
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_FOG);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);

    render_minimap();

    /* Brief muzzle flash glare on shoot */
    if (g_muzzle_timer > 0.0f) {
        draw_disc_2d(240.0f, 148.0f, 22.0f, 22.0f, 0xAA88DDEE, 0x0044AAEE, 14);
    }

    /* Greet prompt / active greet indicator */
    if (g_nearest_npc >= 0 && !g_on_horse) {
        draw_rect_2d(180.0f, 232.0f, 120.0f, 24.0f, 0xB8181818);
        draw_rect_2d(184.0f, 236.0f, 16.0f, 16.0f, 0xFF44AAEE); /* [L] badge */
        draw_rect_2d(206.0f, 241.0f, 82.0f, 6.0f, 0xFFE8DEC8);  /* GREET bar */
    }
    if (g_greet_banner_timer > 0.0f) {
        unsigned int badge = (g_greet_archetype == 2) ? 0xFFE0B850
                           : (g_greet_archetype == 1) ? 0xFF6AA66A : 0xFF88AACC;
        draw_rect_2d(150.0f, 16.0f, 180.0f, 22.0f, 0xC8141414);
        draw_rect_2d(156.0f, 22.0f, 10.0f, 10.0f, badge);
        draw_rect_2d(172.0f, 24.0f, 146.0f, 6.0f, 0xFFF2E8D2);
    }

    /* Bottom-right weapon / ammo bar */
    Weapon *w = &g_weapons[g_active_weapon];
    draw_rect_2d(360.0f, 224.0f, 108.0f, 36.0f, 0x90101010);
    for (int i = 0; i < w->max_ammo; i++) {
        unsigned int col = (i < w->ammo) ? 0xFFE6C27A : 0x60555555;
        draw_rect_2d(368.0f + (float)i * 12.0f, 240.0f, 8.0f, 12.0f, col);
    }

    /* Weapon Wheel overlay (hold D-pad Down, rotate with analog stick) */
    if (g_weapon_wheel_open) {
        const float cx = 240.0f, cy = 136.0f;
        const float offsets[4][2] = {
            { -64.0f, -18.0f }, /* 0: Revolver (Left) */
            {  20.0f, -18.0f }, /* 1: Repeater (Right) */
            { -22.0f, -64.0f }, /* 2: Shotgun  (Up) */
            { -22.0f,  28.0f }  /* 3: Rifle    (Down) */
        };
        draw_rect_2d(0.0f, 0.0f, (float)SCR_WIDTH, (float)SCR_HEIGHT, 0x66000000);
        draw_disc_2d(cx, cy, 46.0f, 46.0f, 0x80181818, 0x80101010, 20);
        for (int i = 0; i < NUM_WEAPONS; i++) {
            unsigned int bg = (i == g_active_weapon) ? 0xE03060C0 : 0xC0202020;
            draw_rect_2d(cx + offsets[i][0], cy + offsets[i][1], 44.0f, 36.0f, bg);
        }
    }

    sceGuDisable(GU_BLEND);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuEnable(GU_FOG);
}

/* -------------------------------------------------------------------------
 * 3D Scene Render
 * ------------------------------------------------------------------------- */
static void render_scene(void) {
    unsigned int fog_color = pack_abgr(214, 194, 152, 255);

    sceGuStart(GU_DIRECT, g_list);
    sceGuClearColor(fog_color);
    sceGuClearDepth(0);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

    render_sky_and_sun();

    sceGuFog(16.0f, 64.0f, fog_color);
    sceGuEnable(GU_FOG);

    sceGumMatrixMode(GU_PROJECTION);
    sceGumLoadIdentity();
    sceGumPerspective(56.0f, 16.0f / 9.0f, 0.4f, 125.0f);

    float target_x = g_on_horse ? g_horse_x : g_player_x;
    float target_z = g_on_horse ? g_horse_z : g_player_z;
    float target_y = g_on_horse
        ? (terrain_sample_height(g_horse_x, g_horse_z) + 2.0f)
        : (g_player_y + 1.4f);

    float cam_dist = g_on_horse ? 6.8f : 4.6f;
    float cam_height = g_on_horse ? 2.4f : 1.55f;
    ScePspFVector3 eye = {
        target_x - sinf(g_cam_yaw) * cam_dist,
        target_y + cam_height,
        target_z - cosf(g_cam_yaw) * cam_dist
    };
    ScePspFVector3 center = { target_x, target_y, target_z };
    ScePspFVector3 up = { 0.0f, 1.0f, 0.0f };

    sceGumMatrixMode(GU_VIEW);
    sceGumLoadIdentity();
    sceGumLookAt(&eye, &center, &up);

    /* Terrain */
    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    bind_texture(g_tex_dirt);
    sceGumDrawArray(GU_TRIANGLES,
        GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D,
        TERRAIN_VERTS, 0, g_terrain_verts);

    /* Town buildings */
    for (int i = 0; i < NUM_BUILDINGS; i++) {
        Building *b = &g_buildings[i];
        float gy = terrain_sample_height(b->x, b->z);
        sceGumLoadIdentity();
        ScePspFVector3 bpos = { b->x, gy, b->z };
        sceGumTranslate(&bpos);
        sceGumRotateY(b->yaw);

        bind_texture(g_tex_wood);
        if (b->is_tower) {
            draw_tex_box(-1.1f, 2.2f, -1.1f, 0.35f, 4.4f, 0.35f, 0xFFB0A088, 0xFF706454, 0.4f);
            draw_tex_box( 1.1f, 2.2f, -1.1f, 0.35f, 4.4f, 0.35f, 0xFFB0A088, 0xFF706454, 0.4f);
            draw_tex_box(-1.1f, 2.2f,  1.1f, 0.35f, 4.4f, 0.35f, 0xFFB0A088, 0xFF706454, 0.4f);
            draw_tex_box( 1.1f, 2.2f,  1.1f, 0.35f, 4.4f, 0.35f, 0xFFB0A088, 0xFF706454, 0.4f);
            draw_tex_box(0.0f, 5.5f, 0.0f, 3.0f, 2.6f, 3.0f, 0xFFD0C2AA, 0xFF827462, 0.4f);
            bind_texture(g_tex_roof);
            draw_pitched_roof(3.0f, 6.8f, 1.1f, 3.0f);
        } else {
            draw_tex_box(0.0f, b->h * 0.5f, 0.0f, b->w, b->h, b->d, 0xFFD8CCB4, 0xFF8C8272, 0.35f);
            if (b->has_porch) {
                float pd = 1.6f, pz = b->d * 0.5f + pd * 0.5f;
                draw_tex_box(0.0f, b->h - 0.15f, pz, b->w, 0.18f, pd, 0xFFB8AC96, 0xFF6E6458, 0.35f);
                draw_tex_box(-b->w * 0.45f, (b->h - 0.2f) * 0.5f, pz + pd * 0.42f, 0.2f, b->h - 0.2f, 0.2f, 0xFF9C907C, 0xFF585046, 0.5f);
                draw_tex_box( b->w * 0.45f, (b->h - 0.2f) * 0.5f, pz + pd * 0.42f, 0.2f, b->h - 0.2f, 0.2f, 0xFF9C907C, 0xFF585046, 0.5f);
            }
            bind_texture(g_tex_roof);
            draw_pitched_roof(b->w, b->h, 1.45f, b->d);
        }
    }

    /* Crates, barrels, fences */
    bind_texture(g_tex_wood);
    for (int i = 0; i < NUM_PROPS; i++) {
        Prop *p = &g_props[i];
        float py = terrain_sample_height(p->x, p->z);
        sceGumLoadIdentity();
        ScePspFVector3 ppos = { p->x, py, p->z };
        sceGumTranslate(&ppos);
        sceGumRotateY(p->yaw);
        draw_tex_box(0.0f, p->h * 0.5f, 0.0f, p->w, p->h, p->d, 0xFFC0AE92, 0xFF726454, 0.6f);
    }

    /* Trees & shrubs */
    bind_texture(g_tex_grass);
    for (int i = 0; i < NUM_TREES; i++) {
        Tree *t = &g_trees[i];
        float ty = terrain_sample_height(t->x, t->z);
        sceGumLoadIdentity();
        if (t->kind == 2) {
            draw_tex_box(t->x, ty + 0.55f, t->z, t->radius * 1.1f, 0.9f, t->radius * 1.1f, 0xFFB8C496, 0xFF6E7A56, 0.6f);
        } else {
            sceGuDisable(GU_TEXTURE_2D);
            draw_box(t->x, ty + t->height * 0.30f, t->z, 0.52f, t->height * 0.60f, 0.52f, 0xFF323B46);
            bind_texture(g_tex_grass);
            draw_tex_box(t->x, ty + t->height * 0.68f, t->z, t->radius * 1.45f, t->height * 0.34f, t->radius * 1.45f, 0xFFBAC89E, 0xFF5A6E4E, 0.5f);
            draw_tex_box(t->x, ty + t->height * 0.90f, t->z, t->radius * 0.92f, t->height * 0.28f, t->radius * 0.92f, 0xFFD0DCAC, 0xFF6A805C, 0.5f);
        }
    }

    /* Boulders */
    sceGuDisable(GU_TEXTURE_2D);
    for (int i = 0; i < NUM_ROCKS; i++) {
        Rock *r = &g_rocks[i];
        float ry = terrain_sample_height(r->x, r->z);
        sceGumLoadIdentity();
        draw_box(r->x, ry + r->sy * 0.45f, r->z, r->sx, r->sy, r->sz, 0xFF6B747E);
    }

    /* 3 repeated NPC archetypes (9 NPCs total) */
    for (int i = 0; i < NUM_NPCS; i++) {
        NPC *n = &g_npcs[i];
        unsigned int coat = 0xFF4C5E74, pants = 0xFF282E36, hat = 0xFF323842;
        if (n->archetype == 1) { coat = 0xFF3D5A46; pants = 0xFF2E3844; hat = 0xFF2D435E; } /* Rancher */
        if (n->archetype == 2) { coat = 0xFF2A3E58; pants = 0xFF222830; hat = 0xFF242428; } /* Lawman */
        draw_humanoid(n->x, n->y, n->z, n->yaw, n->anim_phase,
                      coat, pants, 0xFF90AECB, hat, (n->archetype == 2),
                      (n->greet_timer > 0.0f), 0);
    }

    /* Horse */
    sceGumLoadIdentity();
    float hy = terrain_sample_height(g_horse_x, g_horse_z);
    float leg_sw = sinf(g_horse_anim) * 0.22f;
    ScePspFVector3 hpos = { g_horse_x, hy, g_horse_z };
    sceGumTranslate(&hpos);
    sceGumRotateY(g_horse_yaw);
    draw_box(0.0f, 1.10f, 0.0f, 0.86f, 0.78f, 2.0f, 0xFF2B466C);
    draw_box(0.0f, 1.72f, 0.96f, 0.44f, 0.56f, 0.68f, 0xFF243B5C);
    draw_box(-0.28f, 0.45f,  0.70f + leg_sw, 0.18f, 0.90f, 0.18f, 0xFF203452);
    draw_box( 0.28f, 0.45f,  0.70f - leg_sw, 0.18f, 0.90f, 0.18f, 0xFF203452);
    draw_box(-0.28f, 0.45f, -0.70f - leg_sw, 0.18f, 0.90f, 0.18f, 0xFF203452);
    draw_box( 0.28f, 0.45f, -0.70f + leg_sw, 0.18f, 0.90f, 0.18f, 0xFF203452);

    /* Player */
    float px = g_on_horse ? g_horse_x : g_player_x;
    float py = g_on_horse ? (hy + 1.18f) : g_player_y;
    float pz = g_on_horse ? g_horse_z : g_player_z;
    float p_yaw = g_on_horse ? g_horse_yaw : g_player_yaw;
    draw_humanoid(px, py, pz, p_yaw, g_on_horse ? 0.0f : g_player_anim,
                  0xFF2E323B, 0xFF222222, 0xFF8AA4C2, 0xFF262A30,
                  1, 0, (g_melee_timer > 0.0f));

    render_dust_haze();
    render_hud();

    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
}

/* -------------------------------------------------------------------------
 * Collision & AI Helpers
 * ------------------------------------------------------------------------- */
static void resolve_building_collision(float *x, float *z, float radius) {
    for (int i = 0; i < NUM_BUILDINGS; i++) {
        Building *b = &g_buildings[i];
        float hw = b->w * 0.5f + radius;
        float hd = b->d * 0.5f + radius;
        float dx = *x - b->x;
        float dz = *z - b->z;
        if (fabsf(dx) < hw && fabsf(dz) < hd) {
            float ox = hw - fabsf(dx);
            float oz = hd - fabsf(dz);
            if (ox < oz) *x += (dx < 0.0f) ? -ox : ox;
            else         *z += (dz < 0.0f) ? -oz : oz;
        }
    }
}

static void update_npcs(float dt) {
    g_nearest_npc = -1;
    float best_d2 = 16.0f; /* 4.0m greet radius */

    for (int i = 0; i < NUM_NPCS; i++) {
        NPC *n = &g_npcs[i];
        if (n->greet_timer > 0.0f) n->greet_timer -= dt;

        if (n->stagger_timer > 0.0f) {
            n->stagger_timer -= dt;
            n->x += n->vx * dt;
            n->z += n->vz * dt;
            n->vx *= 0.88f;
            n->vz *= 0.88f;
        } else if (n->greet_timer > 0.0f) {
            float dx = g_player_x - n->x;
            float dz = g_player_z - n->z;
            n->yaw = atan2f(dx, dz);
            n->anim_phase = 0.0f;
        } else if (n->wait_timer > 0.0f) {
            n->wait_timer -= dt;
            n->anim_phase = 0.0f;
        } else {
            float dx = n->target_x - n->x;
            float dz = n->target_z - n->z;
            float dist = sqrtf(dx * dx + dz * dz);
            if (dist < 0.4f) {
                float tx = n->target_x, tz = n->target_z;
                n->target_x = n->home_x; n->target_z = n->home_z;
                n->home_x = tx; n->home_z = tz;
                n->wait_timer = 1.6f;
            } else {
                float sp = 1.7f;
                n->x += (dx / dist) * sp * dt;
                n->z += (dz / dist) * sp * dt;
                n->yaw = atan2f(dx, dz);
                n->anim_phase += dt * 6.0f;
            }
        }

        resolve_building_collision(&n->x, &n->z, 0.45f);
        n->y = terrain_sample_height(n->x, n->z);

        float pdx = n->x - g_player_x;
        float pdz = n->z - g_player_z;
        float d2 = pdx * pdx + pdz * pdz;
        if (d2 < best_d2) {
            best_d2 = d2;
            g_nearest_npc = i;
        }
    }
}

/* -------------------------------------------------------------------------
 * Input & Physics Update
 * ------------------------------------------------------------------------- */
static void update_game(float dt, const SceCtrlData *pad, const SceCtrlData *prev) {
    unsigned int pressed = pad->Buttons & ~prev->Buttons;
    g_dust_time += dt;
    if (g_melee_timer > 0.0f) g_melee_timer -= dt;
    if (g_fire_timer > 0.0f) g_fire_timer -= dt;
    if (g_muzzle_timer > 0.0f) g_muzzle_timer -= dt;
    if (g_greet_banner_timer > 0.0f) g_greet_banner_timer -= dt;

    /* Camera orbit with D-pad Left / Right */
    if (pad->Buttons & PSP_CTRL_LEFT)  g_cam_yaw -= 1.8f * dt;
    if (pad->Buttons & PSP_CTRL_RIGHT) g_cam_yaw += 1.8f * dt;

    /* Analog stick raw axes */
    float ax = ((float)pad->Lx - 128.0f) / 128.0f;
    float ay = ((float)pad->Ly - 128.0f) / 128.0f;
    if (fabsf(ax) < 0.18f) ax = 0.0f;
    if (fabsf(ay) < 0.18f) ay = 0.0f;

    /* D-pad Down (hold) opens Weapon Wheel; analog stick selects weapon */
    g_weapon_wheel_open = (pad->Buttons & PSP_CTRL_DOWN) != 0;
    if (g_weapon_wheel_open) {
        if (fabsf(ax) > 0.35f || fabsf(ay) > 0.35f) {
            if (fabsf(ax) > fabsf(ay)) g_active_weapon = (ax < 0.0f) ? 0 : 1;
            else                       g_active_weapon = (ay < 0.0f) ? 2 : 3;
        }
    }

    /* D-pad Up reloads active weapon */
    if (pressed & PSP_CTRL_UP) {
        g_weapons[g_active_weapon].ammo = g_weapons[g_active_weapon].max_ammo;
    }

    /* R Trigger: Shoot */
    if ((pressed & PSP_CTRL_RTRIGGER) && !g_weapon_wheel_open && g_fire_timer <= 0.0f) {
        Weapon *w = &g_weapons[g_active_weapon];
        if (w->ammo > 0) {
            w->ammo--;
            g_fire_timer = w->fire_cooldown;
            g_muzzle_timer = 0.07f;
        } else {
            w->ammo = w->max_ammo;
            g_fire_timer = 0.55f;
        }
    }

    /* L Trigger (hold near NPC): Greet */
    if ((pad->Buttons & PSP_CTRL_LTRIGGER) && g_nearest_npc >= 0 && !g_on_horse) {
        NPC *n = &g_npcs[g_nearest_npc];
        n->greet_timer = 2.4f;
        g_greet_archetype = n->archetype;
        g_greet_banner_timer = 2.2f;
    }

    /* Triangle: Mount / dismount horse */
    if (pressed & PSP_CTRL_TRIANGLE) {
        if (g_on_horse) {
            g_on_horse = 0;
            g_player_x = g_horse_x + cosf(g_horse_yaw) * 1.4f;
            g_player_z = g_horse_z - sinf(g_horse_yaw) * 1.4f;
            g_player_y = terrain_sample_height(g_player_x, g_player_z);
        } else {
            float dx = g_player_x - g_horse_x;
            float dz = g_player_z - g_horse_z;
            if ((dx * dx + dz * dz) < 12.25f) g_on_horse = 1;
        }
    }

    /* Circle (O): Punch / kick / push nearby NPC (non-graphic knockback) */
    if ((pressed & PSP_CTRL_CIRCLE) && !g_on_horse && g_melee_timer <= 0.0f) {
        g_melee_timer = 0.30f;
        if (g_nearest_npc >= 0) {
            NPC *n = &g_npcs[g_nearest_npc];
            float dx = n->x - g_player_x;
            float dz = n->z - g_player_z;
            float dist = sqrtf(dx * dx + dz * dz);
            if (dist < 2.6f && dist > 0.01f) {
                n->vx = (dx / dist) * 5.2f;
                n->vz = (dz / dist) * 5.2f;
                n->stagger_timer = 0.45f;
                n->greet_timer = 0.0f;
            }
        }
    }

    /* Cross (X): Sprint */
    int moving = (!g_weapon_wheel_open) && (ax != 0.0f || ay != 0.0f);
    int sprinting = moving && ((pad->Buttons & PSP_CTRL_CROSS) != 0) && (g_stamina > 0.05f);
    if (sprinting) g_stamina -= dt * 0.28f;
    else           g_stamina += dt * 0.18f;
    if (g_stamina < 0.0f) g_stamina = 0.0f;
    if (g_stamina > 1.0f) g_stamina = 1.0f;

    /* Movement (left/right fixed: right = -ax) */
    float target_vx = 0.0f, target_vz = 0.0f;
    if (moving) {
        float forward = ay;
        float right   = -ax; /* FIXED: left/right no longer swapped */
        float base_speed = g_on_horse ? 9.5f : 4.8f;
        float speed = sprinting ? (base_speed * 1.65f) : base_speed;
        target_vx = (sinf(g_cam_yaw) * forward + cosf(g_cam_yaw) * right) * speed;
        target_vz = (cosf(g_cam_yaw) * forward - sinf(g_cam_yaw) * right) * speed;
    }

    g_player_vx += (target_vx - g_player_vx) * (moving ? 0.22f : 0.16f);
    g_player_vz += (target_vz - g_player_vz) * (moving ? 0.22f : 0.16f);
    float spd = sqrtf(g_player_vx * g_player_vx + g_player_vz * g_player_vz);

    if (g_on_horse) {
        g_horse_x += g_player_vx * dt;
        g_horse_z += g_player_vz * dt;
        resolve_building_collision(&g_horse_x, &g_horse_z, 0.85f);
        if (spd > 0.35f) {
            g_horse_yaw = atan2f(g_player_vx, g_player_vz);
            g_horse_anim += dt * (spd * 1.3f);
        }
        g_player_x = g_horse_x;
        g_player_z = g_horse_z;
    } else {
        g_player_x += g_player_vx * dt;
        g_player_z += g_player_vz * dt;
        resolve_building_collision(&g_player_x, &g_player_z, 0.45f);
        if (spd > 0.25f) {
            g_player_yaw = atan2f(g_player_vx, g_player_vz);
            g_player_anim += dt * (spd * 1.6f);
        }

        /* Square: Jump / climb */
        if ((pressed & PSP_CTRL_SQUARE) && g_player_grounded) {
            g_player_vy = 6.2f;
            g_player_grounded = 0;
        }
        float ground_y = terrain_sample_height(g_player_x, g_player_z);
        g_player_vy -= 15.5f * dt;
        g_player_y += g_player_vy * dt;
        if (g_player_y <= ground_y) {
            g_player_y = ground_y;
            g_player_vy = 0.0f;
            g_player_grounded = 1;
        }
    }

    update_npcs(dt);
}

/* -------------------------------------------------------------------------
 * Entry Point
 * ------------------------------------------------------------------------- */
int main(void) {
    setup_callbacks();
    scePowerSetClockFrequency(333, 333, 166);

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    build_textures();
    build_terrain();
    g_player_y = terrain_sample_height(g_player_x, g_player_z);

    sceGuInit();
    sceGuStart(GU_DIRECT, g_list);
    sceGuDrawBuffer(GU_PSM_8888, FB_ADDR_0, BUF_WIDTH);
    sceGuDispBuffer(SCR_WIDTH, SCR_HEIGHT, FB_ADDR_1, BUF_WIDTH);
    sceGuDepthBuffer(ZB_ADDR, BUF_WIDTH);
    sceGuOffset(2048 - (SCR_WIDTH / 2), 2048 - (SCR_HEIGHT / 2));
    sceGuViewport(2048, 2048, SCR_WIDTH, SCR_HEIGHT);
    sceGuDepthRange(65535, 0);
    sceGuScissor(0, 0, SCR_WIDTH, SCR_HEIGHT);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDepthFunc(GU_GEQUAL);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuFrontFace(GU_CW);
    sceGuShadeModel(GU_SMOOTH);
    sceGuEnable(GU_CULL_FACE);
    sceGuEnable(GU_CLIP_PLANES);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);

    SceCtrlData pad, prev_pad;
    memset(&prev_pad, 0, sizeof(prev_pad));

    while (g_running) {
        sceCtrlReadBufferPositive(&pad, 1);
        update_game(1.0f / 60.0f, &pad, &prev_pad);
        prev_pad = pad;
        render_scene();
    }

    sceGuTerm();
    sceKernelExitGame();
    return 0;
}
