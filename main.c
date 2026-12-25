#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <pspgum.h>
#include <psppower.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

PSP_MODULE_INFO("RDR_PSP", 0, 1, 1);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

/* -------------------------------------------------------------------------
 * Display & Hardware Constants
 * ------------------------------------------------------------------------- */
#define BUF_WIDTH   512
#define SCR_WIDTH   480
#define SCR_HEIGHT  272

#define FRAME_SIZE  (BUF_WIDTH * SCR_HEIGHT * 4)
#define FB_ADDR_0   ((void*)0)
#define FB_ADDR_1   ((void*)FRAME_SIZE)
#define ZB_ADDR     ((void*)(FRAME_SIZE * 2))

#define TERRAIN_SIZE    48
#define TERRAIN_STEP    2.5f
#define TERRAIN_HALF    ((TERRAIN_SIZE * TERRAIN_STEP) * 0.5f)
#define TERRAIN_VERTS   ((TERRAIN_SIZE - 1) * (TERRAIN_SIZE - 1) * 6)

#define NUM_WEAPONS     4
#define NUM_BUILDINGS   5

#ifndef M_PI
#define M_PI 3.14159265358979323846f
#endif

/* -------------------------------------------------------------------------
 * Vertex Formats
 * ------------------------------------------------------------------------- */
typedef struct {
    unsigned int color;
    float nx, ny, nz;
    float x, y, z;
} ColorNormalVertex;

typedef struct {
    unsigned int color;
    float x, y, z;
} ColorVertex;

typedef struct {
    float x, y, z;
    float w, h, d;
    unsigned int color;
} Building;

typedef struct {
    const char *name;
    int ammo;
    int max_ammo;
    float fire_cooldown;
} Weapon;

/* -------------------------------------------------------------------------
 * Global Arrays & State (declared BEFORE helper functions)
 * ------------------------------------------------------------------------- */
static unsigned int __attribute__((aligned(16))) g_list[262144];
static ColorNormalVertex __attribute__((aligned(16))) g_terrain_verts[TERRAIN_VERTS];
static float g_heightmap[TERRAIN_SIZE][TERRAIN_SIZE];

static Building g_buildings[NUM_BUILDINGS] = {
    {  -8.0f, 0.0f,  -6.0f, 6.0f, 4.2f, 5.0f, 0xFF3E6B8A }, /* Saloon */
    {   8.0f, 0.0f,  -7.0f, 5.0f, 3.4f, 4.5f, 0xFF4C5E73 }, /* General Store */
    {  -9.0f, 0.0f,   5.0f, 5.5f, 3.0f, 4.0f, 0xFF445869 }, /* Sheriff */
    {   9.0f, 0.0f,   6.0f, 6.5f, 3.8f, 5.5f, 0xFF3D4D5E }, /* Stable */
    {   0.0f, 0.0f, -18.0f, 4.0f, 5.5f, 4.0f, 0xFF4A5A6A }  /* Water Tower Base */
};

static Weapon g_weapons[NUM_WEAPONS] = {
    { "REVOLVER",  6,  6, 0.35f },
    { "REPEATER",  7,  7, 0.50f },
    { "SHOTGUN",   2,  2, 0.85f },
    { "RIFLE",     5,  5, 1.00f }
};

static volatile int g_running = 1;

/* Player & Horse State */
static float g_player_x = 0.0f;
static float g_player_z = 10.0f;
static float g_player_yaw = 0.0f;
static int   g_is_crouching = 0;
static int   g_on_horse = 0;

static float g_horse_x = 4.5f;
static float g_horse_z = 8.0f;
static float g_horse_yaw = 0.6f;

/* Camera & World State */
static float g_cam_yaw = 0.0f;
static float g_time_of_day = 0.28f; /* 0..1 cycle (0.25 = morning, 0.5 = noon, 0.75 = sunset) */
static int   g_deadeye_active = 0;
static int   g_weapon_wheel_open = 0;
static int   g_active_weapon = 0;

/* -------------------------------------------------------------------------
 * PSP Exit Callbacks (placed below g_running)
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
    if (thid >= 0) {
        sceKernelStartThread(thid, 0, 0);
    }
    return thid;
}

/* -------------------------------------------------------------------------
 * Terrain & Math Helpers (placed below g_heightmap / g_terrain_verts)
 * ------------------------------------------------------------------------- */
static unsigned int pack_abgr(unsigned int r, unsigned int g, unsigned int b) {
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

static float terrain_sample_height(float wx, float wz) {
    float gx = (wx + TERRAIN_HALF) / TERRAIN_STEP;
    float gz = (wz + TERRAIN_HALF) / TERRAIN_STEP;

    if (gx < 0.0f) gx = 0.0f;
    if (gz < 0.0f) gz = 0.0f;
    if (gx > (float)(TERRAIN_SIZE - 2)) gx = (float)(TERRAIN_SIZE - 2);
    if (gz > (float)(TERRAIN_SIZE - 2)) gz = (float)(TERRAIN_SIZE - 2);

    int ix = (int)gx;
    int iz = (int)gz;
    float fx = gx - (float)ix;
    float fz = gz - (float)iz;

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
            float dist_town = sqrtf(wx * wx + wz * wz);

            /* Flat town basin in center, rolling desert hills & distant mesas outside */
            float h = 0.0f;
            if (dist_town > 16.0f) {
                float blend = (dist_town - 16.0f) / 22.0f;
                if (blend > 1.0f) blend = 1.0f;
                float hills = sinf(wx * 0.11f) * cosf(wz * 0.09f) * 3.8f
                            + sinf((wx + wz) * 0.05f) * 2.5f;
                if (dist_town > 42.0f) {
                    hills += (dist_town - 42.0f) * 0.55f;
                }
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

            /* Dirt road along x ~= 0 */
            int on_road = (fabsf(x0 + TERRAIN_STEP * 0.5f) < 3.0f);
            unsigned int col = on_road
                ? pack_abgr(138, 102, 68)
                : ((h00 > 3.5f) ? pack_abgr(148, 86, 56) : pack_abgr(178, 134, 82));

            /* Triangle 1 */
            g_terrain_verts[idx++] = (ColorNormalVertex){ col, 0.0f, 1.0f, 0.0f, x0, h00, z0 };
            g_terrain_verts[idx++] = (ColorNormalVertex){ col, 0.0f, 1.0f, 0.0f, x0, h01, z1 };
            g_terrain_verts[idx++] = (ColorNormalVertex){ col, 0.0f, 1.0f, 0.0f, x1, h10, z0 };

            /* Triangle 2 */
            g_terrain_verts[idx++] = (ColorNormalVertex){ col, 0.0f, 1.0f, 0.0f, x1, h10, z0 };
            g_terrain_verts[idx++] = (ColorNormalVertex){ col, 0.0f, 1.0f, 0.0f, x0, h01, z1 };
            g_terrain_verts[idx++] = (ColorNormalVertex){ col, 0.0f, 1.0f, 0.0f, x1, h11, z1 };
        }
    }
    sceKernelDcacheWritebackInvalidateAll();
}

/* -------------------------------------------------------------------------
 * Primitive Drawing Helpers
 * ------------------------------------------------------------------------- */
static void draw_box(float cx, float cy, float cz, float w, float h, float d, unsigned int color) {
    float hw = w * 0.5f;
    float hh = h * 0.5f;
    float hd = d * 0.5f;

    ColorVertex *v = (ColorVertex *)sceGuGetMemory(36 * sizeof(ColorVertex));
    if (!v) return;

    float x0 = cx - hw, x1 = cx + hw;
    float y0 = cy - hh, y1 = cy + hh;
    float z0 = cz - hd, z1 = cz + hd;

    unsigned int c_dark = (color & 0xFF000000u)
        | (((color >> 16) & 0xFFu) * 3 / 4 << 16)
        | (((color >>  8) & 0xFFu) * 3 / 4 << 8)
        | ((color & 0xFFu) * 3 / 4);

    int i = 0;
    /* Front (+Z) */
    v[i++] = (ColorVertex){ color,  x0, y0, z1 }; v[i++] = (ColorVertex){ color,  x1, y0, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z1 };
    v[i++] = (ColorVertex){ color,  x0, y0, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z1 }; v[i++] = (ColorVertex){ color,  x0, y1, z1 };
    /* Back (-Z) */
    v[i++] = (ColorVertex){ c_dark, x1, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x0, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x0, y1, z0 };
    v[i++] = (ColorVertex){ c_dark, x1, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x0, y1, z0 }; v[i++] = (ColorVertex){ c_dark, x1, y1, z0 };
    /* Left (-X) */
    v[i++] = (ColorVertex){ c_dark, x0, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x0, y0, z1 }; v[i++] = (ColorVertex){ c_dark, x0, y1, z1 };
    v[i++] = (ColorVertex){ c_dark, x0, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x0, y1, z1 }; v[i++] = (ColorVertex){ c_dark, x0, y1, z0 };
    /* Right (+X) */
    v[i++] = (ColorVertex){ color,  x1, y0, z1 }; v[i++] = (ColorVertex){ color,  x1, y0, z0 }; v[i++] = (ColorVertex){ color,  x1, y1, z0 };
    v[i++] = (ColorVertex){ color,  x1, y0, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z0 }; v[i++] = (ColorVertex){ color,  x1, y1, z1 };
    /* Top (+Y) */
    v[i++] = (ColorVertex){ color,  x0, y1, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z0 };
    v[i++] = (ColorVertex){ color,  x0, y1, z1 }; v[i++] = (ColorVertex){ color,  x1, y1, z0 }; v[i++] = (ColorVertex){ color,  x0, y1, z0 };
    /* Bottom (-Y) */
    v[i++] = (ColorVertex){ c_dark, x0, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x1, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x1, y0, z1 };
    v[i++] = (ColorVertex){ c_dark, x0, y0, z0 }; v[i++] = (ColorVertex){ c_dark, x1, y0, z1 }; v[i++] = (ColorVertex){ c_dark, x0, y0, z1 };

    sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 36, 0, v);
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

/* -------------------------------------------------------------------------
 * World & HUD Rendering (placed below global arrays)
 * ------------------------------------------------------------------------- */
static unsigned int get_sky_color(float tod) {
    float sun = sinf(tod * 2.0f * M_PI);
    if (sun < 0.0f) sun = 0.0f;
    float dusk = expf(-powf((tod - 0.75f) * 8.0f, 2.0f)) + expf(-powf((tod - 0.25f) * 8.0f, 2.0f));
    if (dusk > 1.0f) dusk = 1.0f;

    unsigned int r = (unsigned int)(18 + sun * 95 + dusk * 110);
    unsigned int g = (unsigned int)(22 + sun * 125 + dusk * 45);
    unsigned int b = (unsigned int)(42 + sun * 155 + dusk * 15);
    return pack_abgr(r, g, b);
}

static void render_hud(void) {
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_FOG);
    sceGuDisable(GU_LIGHTING);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);

    /* Subtle amber tint when Dead-Eye slow-mo is active */
    if (g_deadeye_active) {
        draw_rect_2d(0.0f, 0.0f, (float)SCR_WIDTH, (float)SCR_HEIGHT, 0x38206898);
    }

    /* Bottom-right weapon / ammo bar */
    Weapon *w = &g_weapons[g_active_weapon];
    draw_rect_2d(360.0f, 224.0f, 108.0f, 36.0f, 0xA0101010);
    for (int i = 0; i < w->max_ammo; i++) {
        unsigned int col = (i < w->ammo) ? 0xFFE6C27A : 0x60555555;
        draw_rect_2d(368.0f + (float)i * 12.0f, 240.0f, 8.0f, 12.0f, col);
    }

    /* Top-left Dead-Eye & Horse indicator bars */
    draw_rect_2d(12.0f, 12.0f, 92.0f, 10.0f, 0x90151515);
    draw_rect_2d(14.0f, 14.0f, g_deadeye_active ? 64.0f : 88.0f, 6.0f,
                 g_deadeye_active ? 0xFF3355E8 : 0xFF44AAEE);

    if (g_on_horse) {
        draw_rect_2d(12.0f, 26.0f, 92.0f, 8.0f, 0x90151515);
        draw_rect_2d(14.0f, 28.0f, 76.0f, 4.0f, 0xFF77DD77);
    }

    /* Weapon Wheel overlay (hold TRIANGLE) */
    if (g_weapon_wheel_open) {
        const float cx = 240.0f;
        const float cy = 136.0f;
        const float offsets[4][2] = {
            { -64.0f, -18.0f }, /* 0: Revolver (Left) */
            {  20.0f, -18.0f }, /* 1: Repeater (Right) */
            { -22.0f, -64.0f }, /* 2: Shotgun  (Up) */
            { -22.0f,  28.0f }  /* 3: Rifle    (Down) */
        };

        draw_rect_2d(0.0f, 0.0f, (float)SCR_WIDTH, (float)SCR_HEIGHT, 0x60000000);
        for (int i = 0; i < NUM_WEAPONS; i++) {
            unsigned int bg = (i == g_active_weapon) ? 0xE03060B8 : 0xC0202020;
            draw_rect_2d(cx + offsets[i][0], cy + offsets[i][1], 44.0f, 36.0f, bg);
        }
    }

    sceGuDisable(GU_BLEND);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuEnable(GU_FOG);
}

static void render_scene(void) {
    unsigned int sky = get_sky_color(g_time_of_day);

    sceGuStart(GU_DIRECT, g_list);
    sceGuClearColor(sky);
    sceGuClearDepth(0);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

    /* Fog matches sky horizon */
    sceGuFog(22.0f, 78.0f, sky);
    sceGuEnable(GU_FOG);

    /* Directional sun/moon light */
    float sun_angle = g_time_of_day * 2.0f * M_PI;
    ScePspFVector3 light_dir = { cosf(sun_angle), sinf(sun_angle), 0.35f };
    sceGuEnable(GU_LIGHTING);
    sceGuEnable(GU_LIGHT0);
    sceGuLight(0, GU_DIRECTIONAL, GU_DIFFUSE, &light_dir);
    sceGuLightColor(0, GU_DIFFUSE, (sinf(sun_angle) > 0.0f) ? 0xFFE8F0FF : 0xFF556688);
    sceGuAmbient(0xFF555048);

    /* Projection */
    sceGumMatrixMode(GU_PROJECTION);
    sceGumLoadIdentity();
    sceGumPerspective(60.0f, 16.0f / 9.0f, 0.5f, 120.0f);

    /* View / Third-person camera */
    float target_x = g_on_horse ? g_horse_x : g_player_x;
    float target_z = g_on_horse ? g_horse_z : g_player_z;
    float target_y = terrain_sample_height(target_x, target_z) + (g_on_horse ? 2.1f : (g_is_crouching ? 1.0f : 1.5f));

    float cam_dist = g_on_horse ? 7.5f : 5.5f;
    float cam_height = g_on_horse ? 3.2f : 2.2f;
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
    sceGumDrawArray(GU_TRIANGLES,
        GU_COLOR_8888 | GU_NORMAL_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_3D,
        TERRAIN_VERTS, 0, g_terrain_verts);

    /* Town buildings (unlit for crisp wooden silhouettes) */
    sceGuDisable(GU_LIGHTING);
    for (int i = 0; i < NUM_BUILDINGS; i++) {
        Building *b = &g_buildings[i];
        float by = terrain_sample_height(b->x, b->z) + b->h * 0.5f;
        draw_box(b->x, by, b->z, b->w, b->h, b->d, b->color);
    }

    /* Horse */
    sceGumLoadIdentity();
    float hy = terrain_sample_height(g_horse_x, g_horse_z);
    ScePspFVector3 hpos = { g_horse_x, hy, g_horse_z };
    sceGumTranslate(&hpos);
    sceGumRotateY(g_horse_yaw);
    draw_box(0.0f, 1.05f, 0.0f, 0.85f, 0.85f, 2.0f, 0xFF2B4C7E); /* body */
    draw_box(0.0f, 1.65f, 0.95f, 0.45f, 0.55f, 0.7f, 0xFF243F68); /* head */

    /* Player (standing, crouching, or seated on horse) */
    sceGumLoadIdentity();
    float py = g_on_horse
        ? (hy + 1.55f)
        : terrain_sample_height(g_player_x, g_player_z);
    float px = g_on_horse ? g_horse_x : g_player_x;
    float pz = g_on_horse ? g_horse_z : g_player_z;
    float p_yaw = g_on_horse ? g_horse_yaw : g_player_yaw;
    float body_h = g_is_crouching ? 1.0f : 1.5f;

    ScePspFVector3 ppos = { px, py, pz };
    sceGumTranslate(&ppos);
    sceGumRotateY(p_yaw);
    draw_box(0.0f, body_h * 0.5f, 0.0f, 0.55f, body_h, 0.4f, 0xFF2D3846); /* duster coat */
    draw_box(0.0f, body_h + 0.18f, 0.0f, 0.42f, 0.32f, 0.42f, 0xFF9CB8D4); /* head */
    draw_box(0.0f, body_h + 0.38f, 0.0f, 0.72f, 0.08f, 0.72f, 0xFF1F2B38); /* cowboy hat */

    render_hud();

    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
}

/* -------------------------------------------------------------------------
 * Input & Simulation Update
 * ------------------------------------------------------------------------- */
static void update_game(float dt, const SceCtrlData *pad, const SceCtrlData *prev) {
    unsigned int pressed = pad->Buttons & ~prev->Buttons;

    /* Weapon wheel open while holding TRIANGLE */
    g_weapon_wheel_open = (pad->Buttons & PSP_CTRL_TRIANGLE) != 0;
    if (g_weapon_wheel_open) {
        if (pressed & PSP_CTRL_LEFT)  g_active_weapon = 0;
        if (pressed & PSP_CTRL_RIGHT) g_active_weapon = 1;
        if (pressed & PSP_CTRL_UP)    g_active_weapon = 2;
        if (pressed & PSP_CTRL_DOWN)  g_active_weapon = 3;
    }

    /* Dead-Eye slow-mo toggle */
    if (pressed & PSP_CTRL_CIRCLE) {
        g_deadeye_active = !g_deadeye_active;
    }

    float sim_dt = dt * (g_deadeye_active ? 0.35f : 1.0f);

    /* Day/night cycle (slow progression) */
    g_time_of_day += sim_dt * 0.008f;
    if (g_time_of_day >= 1.0f) g_time_of_day -= 1.0f;

    /* Camera orbit with L / R triggers */
    if (pad->Buttons & PSP_CTRL_LTRIGGER) g_cam_yaw -= 1.8f * dt;
    if (pad->Buttons & PSP_CTRL_RTRIGGER) g_cam_yaw += 1.8f * dt;

    /* Mount / dismount horse with CROSS */
    if (pressed & PSP_CTRL_CROSS) {
        if (g_on_horse) {
            g_on_horse = 0;
            g_player_x = g_horse_x + cosf(g_horse_yaw) * 1.4f;
            g_player_z = g_horse_z - sinf(g_horse_yaw) * 1.4f;
        } else {
            float dx = g_player_x - g_horse_x;
            float dz = g_player_z - g_horse_z;
            if ((dx * dx + dz * dz) < 12.25f) {
                g_on_horse = 1;
                g_is_crouching = 0;
            }
        }
    }

    /* Crouch toggle on foot with SQUARE */
    if ((pressed & PSP_CTRL_SQUARE) && !g_on_horse) {
        g_is_crouching = !g_is_crouching;
    }

    /* Analog stick movement relative to camera yaw */
    float ax = ((float)pad->Lx - 128.0f) / 128.0f;
    float ay = ((float)pad->Ly - 128.0f) / 128.0f;
    if (fabsf(ax) < 0.18f) ax = 0.0f;
    if (fabsf(ay) < 0.18f) ay = 0.0f;

    if (ax != 0.0f || ay != 0.0f) {
        float forward = -ay;
        float right   =  ax;
        float speed   = g_on_horse ? 13.5f : (g_is_crouching ? 3.2f : 6.2f);

        float move_x = (sinf(g_cam_yaw) * forward + cosf(g_cam_yaw) * right) * speed * sim_dt;
        float move_z = (cosf(g_cam_yaw) * forward - sinf(g_cam_yaw) * right) * speed * sim_dt;
        float move_yaw = atan2f(move_x, move_z);

        if (g_on_horse) {
            g_horse_x += move_x;
            g_horse_z += move_z;
            g_horse_yaw = move_yaw;
        } else {
            g_player_x += move_x;
            g_player_z += move_z;
            g_player_yaw = move_yaw;
        }
    }
}

/* -------------------------------------------------------------------------
 * Entry Point
 * ------------------------------------------------------------------------- */
int main(void) {
    setup_callbacks();
    scePowerSetClockFrequency(333, 333, 166);

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    build_terrain();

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
