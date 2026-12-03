// LibreboxPlayer: the windowed executable. Plays standalone, hosts a game it
// also plays in (--server), or joins one (--connect). Dedicated servers use
// LibreboxServer (server_main.cpp) instead, which has no window or renderer.
#include <raylib.h>
#include "raymath.h"
#include "Renderer.h"
#include "Game.h"
#include "bootstrap/CrashHandler.h"
#include "bootstrap/EngineHost.h"
#include "core/logging/Logging.h"
#include "core/runtime/Clock.h"
#include "instances/InstanceTypes.h"
#include "subsystems/networking/Replication.h"
#include "icon.h"
#include "icon_ico_file.h"
#include "preloaded_scripts.h"
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// avoid Win32 name collisions
#define WIN32_LEAN_AND_MEAN
#define CloseWindow Win32CloseWindow
#define ShowCursor  Win32ShowCursor
#include <windows.h>
#undef DrawText
#undef CloseWindow
#undef ShowCursor

static Camera3D g_camera{};

// yaw/pitch state
static float gYaw = 0.0f;
static float gPitch = 0.0f;
static bool gMouseLook = false;
static Vector2 gMouseLookAnchor{0.0f, 0.0f};
constexpr float MOUSE_LOOK_SENSITIVITY = 0.003f; // radians per pixel
static int gTargetFPS = 0;
static engine::Options gOptions;

// raylib's own messages go through the engine logger so they look the same.
static void RaylibLog(int level, const char* fmt, va_list args) {
    logging::Level mapped = level >= LOG_ERROR ? logging::Level::Error
                          : level == LOG_WARNING ? logging::Level::Warning
                          : level <= LOG_DEBUG ? logging::Level::Debug
                          : logging::Level::Info;
    logging::VLog(mapped, fmt, args);
}

static int LoaderMenu(int padding = 38, int gap = 10,
                      int headerHeight = 90, int instrToOptionsGap = 100) {
    int choice = 0;
    int selected = 0;

    const char* options[] = {
        "visual-darkhouse.lua",
        "visual-tempform.lua",
        "visual-sphere.lua",
        "part_example.lua"
    };
    const int optionCount = 4;

    while (!WindowShouldClose()) {
        if (IsKeyPressed(KEY_DOWN)) selected = (selected + 1) % optionCount;
        if (IsKeyPressed(KEY_UP))   selected = (selected - 1 + optionCount) % optionCount;

        BeginDrawing();
        ClearBackground(BLACK);

        // header bar
        DrawRectangle(0, 0, GetScreenWidth(), headerHeight, WHITE);
        DrawText("Librebox Engine Demo", padding, headerHeight/2 - 20, 40, BLACK);

        // instructions
        int instrY = headerHeight + 20;
        DrawText("WASD to move, E/Q up/down, hold right mouse to look", padding, instrY, 20, GRAY);
        DrawText("Use UP/DOWN to select, ENTER or (1-4) to confirm", padding, instrY + 30, 20, GRAY);
        DrawText("Press F11 to full-screen in-game", padding, instrY + 60, 20, GRAY);

        // options start after instructions + adjustable gap
        int baseY = instrY + 45 + instrToOptionsGap;
        int boxW = 400;
        int boxH = 50;
        for (int i = 0; i < optionCount; i++) {
            int y = baseY + i * (boxH + gap);
            Color bg = (i == selected) ? DARKGRAY : RAYWHITE;
            Color fg = (i == selected) ? YELLOW   : BLACK;

            DrawRectangle(padding, y, boxW, boxH, bg);
            DrawText(TextFormat("(%d) %s", i+1, options[i]),
                     padding + 15, y + (boxH/2 - 10), 28, fg);
        }

        int creditsY = baseY + optionCount * (boxH + gap) + 40;
        DrawText("Made by Librebox Developers", padding, creditsY, 20, RED);

        EndDrawing();

        if (IsKeyPressed(KEY_ONE))   { choice = 1; break; }
        if (IsKeyPressed(KEY_TWO))   { choice = 2; break; }
        if (IsKeyPressed(KEY_THREE)) { choice = 3; break; }
        if (IsKeyPressed(KEY_FOUR))  { choice = 4; break; }
        if (IsKeyPressed(KEY_ENTER)) { choice = selected + 1; break; }
    }
    return choice;
}

static void Stage_CreateWindow() {
    const char* title = gOptions.mode == engine::RunMode::Server ? "Librebox Server 1.0.0"
                      : gOptions.mode == engine::RunMode::Client ? "Librebox Player 1.0.0 (online)"
                      : "Librebox Player 1.0.0";
    InitWindow(1280, 720, title);

    // setup icons
    Image icon = {
        .data = icon_data,
        .width = icon_data_width,
        .height = icon_data_height,
        .mipmaps = 1,
        .format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8
    };

    SetWindowIcon(icon);
    HICON hIcon = CreateIconFromResourceEx(
        (PBYTE)icon_ico,
        (DWORD)icon_ico_len,
        TRUE,
        0x00030000,
        0, 0,
        LR_DEFAULTCOLOR
    );

    if (hIcon) {
        HWND hwnd = GetActiveWindow();
        SendMessage(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
        SendMessage(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
    }


    LOGI("Raylib window initialized");
}

static void Stage_Initialization() {
    Stage_CreateWindow();

    int selected = 0;
    if (gOptions.paths.empty() && gOptions.mode == engine::RunMode::Standalone) {
        selected = LoaderMenu();
    }

    if (!engine::Start(gOptions)) {
        engine::RequestQuit();
        return;
    }

    const unsigned char* data = nullptr;
    size_t length = 0;
    switch (selected) {
        case 1: data = preloaded_script_1; length = preloaded_script_1_len; break;
        case 2: data = preloaded_script_2; length = preloaded_script_2_len; break;
        case 3: data = preloaded_script_3; length = preloaded_script_3_len; break;
        case 4: data = preloaded_script_4; length = preloaded_script_4_len; break;
        default: break;
    }
    if (data && length) {
        engine::RunScriptSource("preloaded", std::string(reinterpret_cast<const char*>(data), length));
        LOGI("Scheduled preloaded script %d", selected);
    }

    g_camera = {};
    g_camera.up = {0.0f, 1.0f, 0.0f};
    g_camera.fovy = 70.0f;
    g_camera.projection = CAMERA_PERSPECTIVE;
    if (g_game && g_game->workspace && g_game->workspace->camera) {
        g_camera.position = g_game->workspace->camera->Position;
        g_camera.target   = g_game->workspace->camera->Target;
    } else {
        g_camera.position = {0, 2, -5};
        g_camera.target   = {0, 2, 0};
    }

    // yaw/pitch from the initial camera
    Vector3 forward = Vector3Normalize(Vector3Subtract(g_camera.target, g_camera.position));
    gYaw   = atan2f(forward.z, forward.x);
    gPitch = asinf(Clamp(forward.y, -1.0f, 1.0f));
}

static void Stage_Run() {
    LOGI("Stage: Run loop begin");

    while (!WindowShouldClose() && !engine::QuitRequested()) {
        const double now = engine::Now();
        const double dt  = GetFrameTime();

        engine::Tick(now, dt);

        // --- Input and camera ---
        float moveSpeed = 25.0f * dt;
        float rotSpeed  = 2.0f * dt;

        // Hold right mouse to look around. The cursor is captured while held
        // and put back where it was on release, so it appears not to move.
        if (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
            gMouseLookAnchor = GetMousePosition();
            DisableCursor();
            gMouseLook = true;
        }
        if (gMouseLook) {
            if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) {
                Vector2 mouseDelta = GetMouseDelta();
                gYaw   += mouseDelta.x * MOUSE_LOOK_SENSITIVITY;
                gPitch -= mouseDelta.y * MOUSE_LOOK_SENSITIVITY;
            } else {
                EnableCursor();
                SetMousePosition((int)gMouseLookAnchor.x, (int)gMouseLookAnchor.y);
                gMouseLook = false;
            }
        }

        // yaw/pitch (arrow keys still work)
        if (IsKeyDown(KEY_RIGHT)) gYaw   += rotSpeed;
        if (IsKeyDown(KEY_LEFT))  gYaw   -= rotSpeed;
        if (IsKeyDown(KEY_UP))    gPitch += rotSpeed;
        if (IsKeyDown(KEY_DOWN))  gPitch -= rotSpeed;
        const float kMaxPitch = DEG2RAD*89.0f;
        gPitch = Clamp(gPitch, -kMaxPitch, kMaxPitch);

        // rebuild basis
        Vector3 forward = {
            cosf(gPitch)*cosf(gYaw),
            sinf(gPitch),
            cosf(gPitch)*sinf(gYaw)
        };
        Vector3 worldUp = {0,1,0};
        Vector3 right   = Vector3CrossProduct(worldUp, forward);
        if (Vector3LengthSqr(right) < 1e-6f) right = Vector3{1,0,0};
        right = Vector3Normalize(right);
        Vector3 up      = Vector3CrossProduct(forward, right);

        // movement
        Vector3 delta = {0};
        if (IsKeyDown(KEY_W)) delta = Vector3Add(delta, Vector3Scale(forward, moveSpeed));
        if (IsKeyDown(KEY_S)) delta = Vector3Subtract(delta, Vector3Scale(forward, moveSpeed));
        if (IsKeyDown(KEY_D)) delta = Vector3Subtract(delta, Vector3Scale(right,   moveSpeed));
        if (IsKeyDown(KEY_A)) delta = Vector3Add(delta, Vector3Scale(right,   moveSpeed));
        if (IsKeyDown(KEY_E)) delta = Vector3Add(delta, Vector3Scale(worldUp, moveSpeed));
        if (IsKeyDown(KEY_Q)) delta = Vector3Subtract(delta, Vector3Scale(worldUp, moveSpeed));

        g_camera.position = Vector3Add(g_camera.position, delta);
        g_camera.target   = Vector3Add(g_camera.position, forward);
        g_camera.up       = up;

        // --- Multiplayer: show where we are, F / left click throws a block ---
        const Vector3Game camPos = Vector3Game::fromRay(g_camera.position);
        const Vector3Game camLook = Vector3Game::fromRay(forward);
        const bool fire = IsKeyPressed(KEY_F) || IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
        const engine::RunMode mode = engine::CurrentOptions().mode;
        if (mode == engine::RunMode::Server && g_game && g_game->workspace) {
            engine::Server().SetHostView(*g_game->workspace, camPos, camLook);
            if (fire) engine::Server().Fire(*g_game->workspace, camPos, camLook);
        } else if (mode == engine::RunMode::Client && g_game && g_game->workspace) {
            engine::Client().Update(*g_game->workspace, now, dt, camPos, camLook);
            if (fire) engine::Client().Fire(camPos, camLook);
        }

        RenderFrame(g_camera);
    }

    LOGI("Stage: Run loop end");
}

static void Cleanup() {
    engine::Stop();
    if (IsWindowReady()) CloseWindow();
}

static void PrintUsage() {
    LOGI("Usage: LibreboxPlayer [script.lua] [options]");
    LOGI("  --server                host a game you also play in");
    LOGI("  --connect <host[:port]> join a server");
    LOGI("  --target-fps <n>        cap the frame rate");
    engine::PrintSharedUsage();
    LOGI("For a dedicated server with no window, use LibreboxServer.");
}

int main(int argc, char** argv) {
    // Unbuffered so logs survive the process being killed or piped to a file.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    SetTraceLogCallback(RaylibLog);

    for (int i = 1; i < argc; i++) {
        std::string error;
        if (engine::ParseSharedOption(argc, argv, i, gOptions, error)) {
            if (!error.empty()) {
                LOGE("%s", error.c_str());
                return EXIT_FAILURE;
            }
        } else if (std::strcmp(argv[i], "--target-fps") == 0 && i + 1 < argc) {
            gTargetFPS = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--server") == 0) {
            gOptions.mode = engine::RunMode::Server;
        } else if (std::strcmp(argv[i], "--headless") == 0) {
            LOGE("--headless has moved: run LibreboxServer instead");
            return EXIT_FAILURE;
        } else if (std::strcmp(argv[i], "--connect") == 0 && i + 1 < argc) {
            gOptions.mode = engine::RunMode::Client;
            std::string target = argv[++i];
            auto colon = target.rfind(':');
            if (colon != std::string::npos) {
                int port = std::atoi(target.c_str() + colon + 1);
                if (port <= 0 || port > 65535) {
                    LOGE("Invalid port in '%s'", target.c_str());
                    return EXIT_FAILURE;
                }
                gOptions.port = static_cast<uint16_t>(port);
                target.resize(colon);
            }
            gOptions.connectHost = target;
        } else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            PrintUsage();
            return 0;
        } else if (argv[i][0] != '-') {
            // A bare script path, e.g. dragging a .lua onto the exe.
            gOptions.paths.push_back(argv[i]);
        } else {
            LOGE("Unknown option '%s' (see --help)", argv[i]);
            return EXIT_FAILURE;
        }
    }

    if (!engine::ValidatePaths(gOptions)) return EXIT_FAILURE;

    LOGI("-----------------------------");
    LOGI(gOptions.mode == engine::RunMode::Server ? "Librebox Player (hosting)" : "Librebox Player");
    LOGI("License: MIT license");
    LOGI("Author: Librebox Developers");
    LOGI("-----------------------------");

    engine::InstallQuitHandlers(engine::RequestQuit);
    engine::InstallCrashHandlers();

    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    std::atexit(&Cleanup);

    Stage_Initialization();
    if (engine::QuitRequested()) return EXIT_FAILURE;

    if (gTargetFPS > 0) {
        SetTargetFPS(gTargetFPS);
        LOGI("Target FPS set to %d", gTargetFPS);
    }

    Stage_Run();
    return 0;
}
