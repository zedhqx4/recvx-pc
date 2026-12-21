#include "../../../ps2/veronica/prog/camera.h"
#include "../../../ps2/veronica/prog/njplus.h"
#include "../../../ps2/veronica/prog/ps2_dummy.h"
#include "../../../ps2/veronica/prog/main.h"
#include "../../../ps2/veronica/prog/ps2_NaMatrix.h"
#include <math.h>
#include <SDL3/SDL.h>
#include "../../../../pc/include/pc_platform.h"
#include "../../../../pc/src/pc_os.h"

// 100% matching!
void bhInitCamera() {
    npSetMemory((unsigned char*)&cam, 0x4AC, 0);
    cam.flg = 0;
    cam.ln = 0x100;
    cam.pers = 0x2000;
    cam.ncut = 0;
    cam.ocut = -1;
    cam.ocflg = 0;
    cam.attr = 0;
    cam.mtx = cmmat;
    cam.mtxb = (cmmat + 0x1);
    njUnitMatrix(cam.mtx);
    njUnitMatrix(cam.mtxb);
}

// 100% matching
void bhControlCamera() {
    NJS_VECTOR pos = {0.0, 0.0, -1.0f};
    NJS_VECTOR ps;
    
    
    njSetPerspective(cam.pers);
    njSetMatrix(0,  cmat);
    njTranslate(0, 0, 0, -cam.ln);
    
    njRotateZ(0, cam.az);
    njRotateX(0, cam.ax);
    njRotateY(0, cam.ay);
    
    njTranslate(0, -(cam.px + cam.ofx),-(cam.py + cam.ofy), -(cam.pz + cam.ofz));
    njGetMatrix(cam.mtx);
    njUnitMatrix(0);
    
    njRotateY(0, cam.ay);
    njRotateX(0, cam.ax);
    njRotateZ(0, cam.az);
    
    njCalcVector(0, &pos, (NJS_VECTOR*)&cam.vx);
    cam.vx = -cam.vx;
    cam.vy = -cam.vy;
    
    njUnitMatrix(0);
    njTranslate(0, (cam.px + cam.ofx), (cam.py + cam.ofy), (cam.pz + cam.ofz));
    
    njRotateY(0, cam.ay);
    njRotateX(0, cam.ax);
    njRotateZ(0, cam.az);

    ps.y = 0;
    ps.x = 0;
    ps.z = -cam.ln;
    njCalcPoint(0, &ps, (NJS_VECTOR*)&cam.wpx);
}

// 100% matching
void bhMakeCameraVector() {
    NJS_VECTOR pos = {0, 0, -1.0f};
    
    njUnitMatrix(0);
    njRotateY(0, cam.ay);
    njRotateX(0, cam.ax);
    njRotateZ(0, cam.az);
    njCalcVector(0, &pos, (NJS_VECTOR*)(&cam.vx));
    cam.vx = -cam.vx;
    cam.vy = -cam.vy;
}

// 100% matching!
void bhGetCameraPosition()
{
    NJS_POINT3 ps;

    njUnitMatrix(NULL);
    
    njTranslate(NULL, cam.px + cam.ofx, cam.py + cam.ofy, cam.pz + cam.ofz);
    
    njRotateY(NULL, cam.ay);
    njRotateX(NULL, cam.ax);
    njRotateZ(NULL, cam.az);

    ps.y = 0;
    ps.x = 0;
    ps.z = -cam.ln;

    njCalcPoint(NULL, &ps, (NJS_POINT3*)&cam.wpx);
}


/* Free debug camera.
 * The original CAM_WORK position/angles continue to be updated by gameplay.
 * This code only replaces cam.mtx after the normal camera has been calculated.
 * F1 is handled by pc_platform.c; movement is applied once per main game loop.
 */
static int pc_debug_camera_active;
static int pc_debug_camera_initialized;
static double pc_debug_camera_last_time;
static float pc_debug_camera_x, pc_debug_camera_y, pc_debug_camera_z;
static float pc_debug_camera_lens;
static int pc_debug_camera_ax, pc_debug_camera_ay, pc_debug_camera_az;
static float pc_debug_camera_mouse_x, pc_debug_camera_mouse_y;
static int pc_debug_camera_speed = 500;
static int pc_debug_camera_fast_speed = 2000;
static int pc_debug_camera_sensitivity = 15;
static int pc_debug_camera_settings_loaded;
static int pc_debug_camera_saved_game_vectors;
static NJS_MATRIX pc_debug_camera_saved_view_matrix;
static NJS_MATRIX pc_debug_camera_saved_view_matrix_b;
static float pc_debug_camera_saved_vx, pc_debug_camera_saved_vy, pc_debug_camera_saved_vz;
static float pc_debug_camera_saved_wpx, pc_debug_camera_saved_wpy, pc_debug_camera_saved_wpz;

static int pcDebugCameraSignedAngle(int value)
{
    unsigned int angle = (unsigned int)value & 0xFFFFu;
    return (angle & 0x8000u) ? (int)angle - 65536 : (int)angle;
}

int bhDebugCameraToggle(void)
{
    pc_debug_camera_active = !pc_debug_camera_active;
    pc_debug_camera_initialized = 0;
    pc_debug_camera_mouse_x = 0.0f;
    pc_debug_camera_mouse_y = 0.0f;
    pc_debug_camera_last_time = pcOsTime();

    if (!pc_debug_camera_active)
        bhDebugCameraRestoreGameplayCamera();

    pcLog("debug camera: %s", pc_debug_camera_active ? "enabled" : "disabled");
    return pc_debug_camera_active;
}

int bhDebugCameraActive(void)
{
    return pc_debug_camera_active;
}

void bhDebugCameraMouseMotion(float xrel, float yrel)
{
    if (pc_debug_camera_active)
    {
        pc_debug_camera_mouse_x += xrel;
        pc_debug_camera_mouse_y += yrel;
    }
}

void bhDebugCameraRestoreGameplayCamera(void)
{
    if (!pc_debug_camera_saved_game_vectors)
        return;

    if (cam.mtx != NULL)
        njCopyMatrix(cam.mtx, &pc_debug_camera_saved_view_matrix);
    if (cam.mtxb != NULL)
        njCopyMatrix(cam.mtxb, &pc_debug_camera_saved_view_matrix_b);

    cam.vx = pc_debug_camera_saved_vx;
    cam.vy = pc_debug_camera_saved_vy;
    cam.vz = pc_debug_camera_saved_vz;
    cam.wpx = pc_debug_camera_saved_wpx;
    cam.wpy = pc_debug_camera_saved_wpy;
    cam.wpz = pc_debug_camera_saved_wpz;
    pc_debug_camera_saved_game_vectors = 0;
}

void bhDebugCameraUpdate(void)
{
    const bool* keys;
    NJS_MATRIX rotation;
    NJS_MATRIX debug_view;
    NJS_MATRIX camera_world;
    NJS_VECTOR local_move;
    NJS_VECTOR world_move;
    NJS_VECTOR forward;
    NJS_VECTOR view_direction;
    NJS_POINT3 lens_offset;
    NJS_POINT3 world_eye;
    double now;
    float dt;
    float mouse_x, mouse_y;
    float speed;
    float move_length;
    float yaw_scale;
    float vertical_move;
    int yaw_delta;
    int pitch_delta;
    int fast;

    if (!pc_debug_camera_active || cam.mtx == NULL || cmat == NULL)
        return;

    now = pcOsTime();

    if (!pc_debug_camera_initialized)
    {
        /* Copy the active game's camera pivot, orientation and lens so enabling F1 does not jump. */
        pc_debug_camera_x = cam.px + cam.ofx;
        pc_debug_camera_y = cam.py + cam.ofy;
        pc_debug_camera_z = cam.pz + cam.ofz;
        pc_debug_camera_lens = cam.ln;
        pc_debug_camera_ax = pcDebugCameraSignedAngle(cam.ax);
        pc_debug_camera_ay = pcDebugCameraSignedAngle(cam.ay);
        pc_debug_camera_az = pcDebugCameraSignedAngle(cam.az);
        pc_debug_camera_last_time = now;
        pc_debug_camera_initialized = 1;
    }

    dt = (float)(now - pc_debug_camera_last_time);
    pc_debug_camera_last_time = now;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.10f) dt = 0.10f;

    if (!pc_debug_camera_settings_loaded)
    {
        pc_debug_camera_speed = pcIniGetInt("debug_camera_speed", 500);
        pc_debug_camera_fast_speed = pcIniGetInt("debug_camera_fast_speed", 2000);
        pc_debug_camera_sensitivity = pcIniGetInt("debug_camera_mouse_sensitivity", 15);
        if (pc_debug_camera_speed < 1) pc_debug_camera_speed = 1;
        if (pc_debug_camera_fast_speed < 1) pc_debug_camera_fast_speed = 1;
        if (pc_debug_camera_sensitivity < 1) pc_debug_camera_sensitivity = 1;
        pc_debug_camera_settings_loaded = 1;
    }

    mouse_x = pc_debug_camera_mouse_x;
    mouse_y = pc_debug_camera_mouse_y;
    pc_debug_camera_mouse_x = 0.0f;
    pc_debug_camera_mouse_y = 0.0f;

    /* Sensitivity is hundredths of a degree per pixel; default 15 = 0.15 degrees/pixel. */
    yaw_scale = (float)pc_debug_camera_sensitivity * (65536.0f / 36000.0f);
    yaw_delta = (int)(mouse_x * yaw_scale);
    pitch_delta = (int)(mouse_y * yaw_scale);
    pc_debug_camera_ay = (int)(((unsigned int)pc_debug_camera_ay + (unsigned int)yaw_delta) & 0xFFFFu);
    pc_debug_camera_ax -= pitch_delta;
    if (pc_debug_camera_ax > 16000) pc_debug_camera_ax = 16000;
    if (pc_debug_camera_ax < -16000) pc_debug_camera_ax = -16000;

    keys = SDL_GetKeyboardState(NULL);
    local_move.x = (keys[SDL_SCANCODE_D] ? 1.0f : 0.0f) -
                   (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f);
    local_move.y = 0.0f;
    local_move.z = (keys[SDL_SCANCODE_S] ? 1.0f : 0.0f) -
                   (keys[SDL_SCANCODE_W] ? 1.0f : 0.0f);
    vertical_move = (keys[SDL_SCANCODE_SPACE] ? 1.0f : 0.0f) -
                    ((keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL]) ? 1.0f : 0.0f);

    move_length = sqrtf(local_move.x * local_move.x + local_move.z * local_move.z);
    if (move_length > 1.0f)
    {
        local_move.x /= move_length;
        local_move.z /= move_length;
    }

    njUnitMatrix(&rotation);
    njRotateY(&rotation, (Angle)pc_debug_camera_ay);
    njRotateX(&rotation, (Angle)pc_debug_camera_ax);
    njRotateZ(&rotation, (Angle)pc_debug_camera_az);
    njCalcVector(&rotation, &local_move, &world_move);
    world_move.y += vertical_move;

    move_length = sqrtf(world_move.x * world_move.x +
                        world_move.y * world_move.y +
                        world_move.z * world_move.z);
    if (move_length > 1.0f)
    {
        world_move.x /= move_length;
        world_move.y /= move_length;
        world_move.z /= move_length;
    }

    fast = keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT];
    speed = (float)(fast ? pc_debug_camera_fast_speed : pc_debug_camera_speed);
    pc_debug_camera_x += world_move.x * speed * dt;
    pc_debug_camera_y += world_move.y * speed * dt;
    pc_debug_camera_z += world_move.z * speed * dt;

    /* Match bhControlCamera's original transform order, replacing only its position/angles. */
    njSetMatrix(&debug_view, cmat);
    njTranslate(&debug_view, 0.0f, 0.0f, -pc_debug_camera_lens);
    njRotateZ(&debug_view, (Angle)pc_debug_camera_az);
    njRotateX(&debug_view, (Angle)pc_debug_camera_ax);
    njRotateY(&debug_view, (Angle)pc_debug_camera_ay);
    njTranslate(&debug_view, -pc_debug_camera_x, -pc_debug_camera_y, -pc_debug_camera_z);

    /* Keep the camera-derived world position and direction consistent for camera-facing effects. */
    njUnitMatrix(&camera_world);
    njTranslate(&camera_world, pc_debug_camera_x, pc_debug_camera_y, pc_debug_camera_z);
    njRotateY(&camera_world, (Angle)pc_debug_camera_ay);
    njRotateX(&camera_world, (Angle)pc_debug_camera_ax);
    njRotateZ(&camera_world, (Angle)pc_debug_camera_az);

    lens_offset.x = 0.0f;
    lens_offset.y = 0.0f;
    lens_offset.z = -pc_debug_camera_lens;
    njCalcPoint(&camera_world, &lens_offset, &world_eye);

    /* Rendering helpers use these values, but gameplay must see the original camera next loop. */
    if (!pc_debug_camera_saved_game_vectors)
    {
        njCopyMatrix(&pc_debug_camera_saved_view_matrix, cam.mtx);
        if (cam.mtxb != NULL)
            njCopyMatrix(&pc_debug_camera_saved_view_matrix_b, cam.mtxb);
        pc_debug_camera_saved_vx = cam.vx;
        pc_debug_camera_saved_vy = cam.vy;
        pc_debug_camera_saved_vz = cam.vz;
        pc_debug_camera_saved_wpx = cam.wpx;
        pc_debug_camera_saved_wpy = cam.wpy;
        pc_debug_camera_saved_wpz = cam.wpz;
        pc_debug_camera_saved_game_vectors = 1;
    }

    njCopyMatrix(cam.mtx, &debug_view);
    cam.wpx = world_eye.x;
    cam.wpy = world_eye.y;
    cam.wpz = world_eye.z;

    forward.x = 0.0f;
    forward.y = 0.0f;
    forward.z = -1.0f;
    njCalcVector(&camera_world, &forward, &view_direction);
    cam.vx = -view_direction.x;
    cam.vy = -view_direction.y;
    cam.vz = view_direction.z;
}
