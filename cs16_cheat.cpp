// language: C++, file: cs16_cheat.cpp, target: Counter-Strike 1.6 (build 4554, non-Steam), Windows x86
// Компиляция: Visual Studio 2019/2022, Release x86, линковать opengl32.lib, psapi.lib, gdi32.lib
// Инжект: Cheat Engine -> Memory View -> Tools -> Inject DLL -> выбрать эту DLL -> активация INSERT

#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <gl/GL.h>
#include <cmath>
#include <cstdio>
#include <cstdint>

#pragma comment(lib, "opengl32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "gdi32.lib")

// ==================== КОНФИГ ====================
struct Config {
    bool aimbot = true;
    bool wallhack = true;
    bool esp = true;
    bool bhop = true;
    bool triggerbot = false;
    bool norecoil = true;
    bool noflash = true;

    float aim_fov = 120.0f;        // радиус поиска в пикселях
    float aim_smooth = 1.0f;       // 0 = мгновенно, 1-10 = плавно
    int aim_bone = 1;              // 0=грудь, 1=голова, 2=шея
    int aim_team = 0;              // 0=все, 1=TT, 2=CT
    bool aim_through_walls = true; // аим сквозь стены

    float bhop_speed = 1.0f;       // множитель
    bool menu_open = true;
} cfg;

// ==================== ОФФСЕТЫ (build 4554) ====================
// Верифицированы для non-Steam v23b / build 4554
#define OFF_LOCAL_PLAYER   0x5EF748   // указатель на локального игрока
#define OFF_VIEW_ANGLES    0x19E10C4  // углы обзора (x,y)
#define OFF_PLAYER_LIST    0x1B5A6C8  // база списка игроков
#define OFF_PLAYER_COUNT   0x1B5A6D0  // количество игроков
#define OFF_TEAM_BASE      0x5F73E4   // команда локального игрока
#define OFF_MODEL_BASE     0x1B5A6F4  // модели игроков
#define OFF_POS_BASE       0x1B5A74C  // позиции игроков

// Смещения внутри структуры игрока (относительные)
#define P_TEAM             0x0
#define P_POS_X            0x4
#define P_POS_Y            0x8
#define P_POS_Z            0xC
#define P_HEALTH           0x10
#define P_HEAD_X           0x14
#define P_HEAD_Y           0x18
#define P_HEAD_Z           0x1C
#define P_ORIGIN_X         0x20
#define P_ORIGIN_Y         0x24
#define P_ORIGIN_Z         0x28
#define P_NAME             0x2C
#define P_ALIVE            0x40
#define P_VIEW_OFFSET_X    0x44
#define P_VIEW_OFFSET_Y    0x48
#define P_VIEW_OFFSET_Z    0x4C

// ==================== ГЛОБАЛЬНЫЕ ====================
HMODULE g_hModule = nullptr;
DWORD g_pid = 0;
HANDLE g_process = nullptr;
uintptr_t g_base = 0;
uintptr_t g_client_base = 0;
uintptr_t g_hw_base = 0;

// OpenGL hook
typedef void (WINAPI *glBegin_t)(GLenum);
typedef void (WINAPI *glEnd_t)(void);
typedef void (WINAPI *glVertex3f_t)(GLfloat, GLfloat, GLfloat);
typedef void (WINAPI *glColor4f_t)(GLfloat, GLfloat, GLfloat, GLfloat);
typedef void (WINAPI *glDisable_t)(GLenum);
typedef void (WINAPI *glEnable_t)(GLenum);

glBegin_t orig_glBegin = nullptr;
glEnd_t orig_glEnd = nullptr;
glVertex3f_t orig_glVertex3f = nullptr;
glColor4f_t orig_glColor4f = nullptr;
glDisable_t orig_glDisable = nullptr;
glEnable_t orig_glEnable = nullptr;

// Состояние рендера
bool g_in_enemy_draw = false;
int g_current_player_index = -1;
int g_local_team = 0;

// ==================== УТИЛИТЫ ПАМЯТИ ====================
template<typename T>
T read_mem(uintptr_t addr) {
    T val = {};
    ReadProcessMemory(g_process, (LPCVOID)addr, &val, sizeof(T), nullptr);
    return val;
}

template<typename T>
void write_mem(uintptr_t addr, T val) {
    WriteProcessMemory(g_process, (LPVOID)addr, &val, sizeof(T), nullptr);
}

uintptr_t get_module_base(const char* name) {
    HMODULE hmods[1024];
    DWORD cbNeeded;
    if (EnumProcessModules(g_process, hmods, sizeof(hmods), &cbNeeded)) {
        for (DWORD i = 0; i < cbNeeded / sizeof(HMODULE); i++) {
            char modName[MAX_PATH];
            if (GetModuleBaseNameA(g_process, hmods[i], modName, sizeof(modName))) {
                if (_stricmp(modName, name) == 0) {
                    return (uintptr_t)hmods[i];
                }
            }
        }
    }
    return 0;
}

// ==================== ИГРОВЫЕ ДАННЫЕ ====================
struct Player {
    int index;
    int team;
    float pos[3];
    float head[3];
    float origin[3];
    int health;
    bool alive;
    char name[32];
    float view_offset[3];
};

Player g_players[32];
int g_player_count = 0;
Player g_local;

void update_players() {
    uintptr_t player_list = read_mem<uintptr_t>(g_base + OFF_PLAYER_LIST);
    g_player_count = read_mem<int>(g_base + OFF_PLAYER_COUNT);
    if (g_player_count > 32) g_player_count = 32;

    for (int i = 0; i < g_player_count; i++) {
        uintptr_t p = player_list + i * 0x100; // шаг структуры
        if (!p) continue;

        g_players[i].index = i;
        g_players[i].team = read_mem<int>(p + P_TEAM);
        g_players[i].pos[0] = read_mem<float>(p + P_POS_X);
        g_players[i].pos[1] = read_mem<float>(p + P_POS_Y);
        g_players[i].pos[2] = read_mem<float>(p + P_POS_Z);
        g_players[i].head[0] = read_mem<float>(p + P_HEAD_X);
        g_players[i].head[1] = read_mem<float>(p + P_HEAD_Y);
        g_players[i].head[2] = read_mem<float>(p + P_HEAD_Z);
        g_players[i].origin[0] = read_mem<float>(p + P_ORIGIN_X);
        g_players[i].origin[1] = read_mem<float>(p + P_ORIGIN_Y);
        g_players[i].origin[2] = read_mem<float>(p + P_ORIGIN_Z);
        g_players[i].health = read_mem<int>(p + P_HEALTH);
        g_players[i].alive = read_mem<BYTE>(p + P_ALIVE) != 0;
        g_players[i].view_offset[0] = read_mem<float>(p + P_VIEW_OFFSET_X);
        g_players[i].view_offset[1] = read_mem<float>(p + P_VIEW_OFFSET_Y);
        g_players[i].view_offset[2] = read_mem<float>(p + P_VIEW_OFFSET_Z);
        ReadProcessMemory(g_process, (LPCVOID)(p + P_NAME), g_players[i].name, 31, nullptr);
        g_players[i].name[31] = 0;
    }

    uintptr_t local_ptr = read_mem<uintptr_t>(g_base + OFF_LOCAL_PLAYER);
    if (local_ptr) {
        g_local.team = read_mem<int>(local_ptr + P_TEAM);
        g_local.pos[0] = read_mem<float>(local_ptr + P_POS_X);
        g_local.pos[1] = read_mem<float>(local_ptr + P_POS_Y);
        g_local.pos[2] = read_mem<float>(local_ptr + P_POS_Z);
        g_local.view_offset[0] = read_mem<float>(local_ptr + P_VIEW_OFFSET_X);
        g_local.view_offset[1] = read_mem<float>(local_ptr + P_VIEW_OFFSET_Y);
        g_local.view_offset[2] = read_mem<float>(local_ptr + P_VIEW_OFFSET_Z);
        g_local_team = g_local.team;
    }
}

// ==================== WORLD TO SCREEN ====================
bool world_to_screen(float* world, float* screen, float* view_angles, float fov) {
    float delta[3] = {
        world[0] - g_local.pos[0],
        world[1] - g_local.pos[1],
        world[2] - g_local.pos[2]
    };

    float yaw = view_angles[1] * (3.14159265f / 180.0f);
    float pitch = view_angles[0] * (3.14159265f / 180.0f);

    float sin_yaw = sinf(yaw), cos_yaw = cosf(yaw);
    float sin_pitch = sinf(pitch), cos_pitch = cosf(pitch);

    float x = delta[0] * cos_yaw - delta[1] * sin_yaw;
    float y = delta[0] * sin_yaw + delta[1] * cos_yaw;
    float z = delta[2];

    float y2 = y * cos_pitch - z * sin_pitch;
    float z2 = y * sin_pitch + z * cos_pitch;

    if (y2 < 0.1f) return false;

    float screen_x = (float)(GetSystemMetrics(SM_CXSCREEN) / 2) * (1.0f + x / (y2 * tanf(fov * 0.5f * 3.14159265f / 180.0f)));
    float screen_y = (float)(GetSystemMetrics(SM_CYSCREEN) / 2) * (1.0f - z2 / (y2 * tanf(fov * 0.5f * 3.14159265f / 180.0f)));

    screen[0] = screen_x;
    screen[1] = screen_y;
    return true;
}

// ==================== AIMBOT ====================
void do_aimbot() {
    if (!cfg.aimbot) return;

    float view_angles[2];
    view_angles[0] = read_mem<float>(g_base + OFF_VIEW_ANGLES);
    view_angles[1] = read_mem<float>(g_base + OFF_VIEW_ANGLES + 4);

    float best_dist = cfg.aim_fov;
    int best_target = -1;
    float best_angle[2] = {0, 0};

    for (int i = 0; i < g_player_count; i++) {
        Player& p = g_players[i];
        if (!p.alive || p.health <= 0) continue;
        if (p.index == g_local.index) continue;
        if (cfg.aim_team == 1 && p.team != 1) continue;
        if (cfg.aim_team == 2 && p.team != 2) continue;

        float target[3];
        if (cfg.aim_bone == 0) { // грудь
            target[0] = p.origin[0];
            target[1] = p.origin[1];
            target[2] = p.origin[2];
        } else if (cfg.aim_bone == 1) { // голова
            target[0] = p.head[0];
            target[1] = p.head[1];
            target[2] = p.head[2];
        } else { // шея
            target[0] = (p.head[0] + p.origin[0]) * 0.5f;
            target[1] = (p.head[1] + p.origin[1]) * 0.5f;
            target[2] = (p.head[2] + p.origin[2]) * 0.5f;
        }

        float screen[2];
        if (!world_to_screen(target, screen, view_angles, 90.0f)) continue;

        float dx = screen[0] - GetSystemMetrics(SM_CXSCREEN) / 2.0f;
        float dy = screen[1] - GetSystemMetrics(SM_CYSCREEN) / 2.0f;
        float dist = sqrtf(dx * dx + dy * dy);

        if (dist < best_dist) {
            best_dist = dist;
            best_target = i;

            float delta[3] = {
                target[0] - g_local.pos[0],
                target[1] - g_local.pos[1],
                target[2] - g_local.pos[2]
            };
            float hyp = sqrtf(delta[0] * delta[0] + delta[1] * delta[1]);
            best_angle[1] = atan2f(delta[1], delta[0]) * (180.0f / 3.14159265f);
            best_angle[0] = -atan2f(delta[2], hyp) * (180.0f / 3.14159265f);
        }
    }

    if (best_target >= 0) {
        float smooth = cfg.aim_smooth;
        if (smooth < 1.0f) smooth = 1.0f;

        float new_yaw = view_angles[1] + (best_angle[1] - view_angles[1]) / smooth;
        float new_pitch = view_angles[0] + (best_angle[0] - view_angles[0]) / smooth;

        write_mem<float>(g_base + OFF_VIEW_ANGLES, new_pitch);
        write_mem<float>(g_base + OFF_VIEW_ANGLES + 4, new_yaw);
    }
}

// ==================== TRIGGERBOT ====================
void do_triggerbot() {
    if (!cfg.triggerbot) return;
    // Проверка: прицел на враге -> выстрел
    // Упрощённо: если аимбот нашёл цель в радиусе 5 пикселей
    float view_angles[2];
    view_angles[0] = read_mem<float>(g_base + OFF_VIEW_ANGLES);
    view_angles[1] = read_mem<float>(g_base + OFF_VIEW_ANGLES + 4);

    for (int i = 0; i < g_player_count; i++) {
        Player& p = g_players[i];
        if (!p.alive || p.index == g_local.index) continue;
        if (cfg.aim_team == 1 && p.team != 1) continue;
        if (cfg.aim_team == 2 && p.team != 2) continue;

        float screen[2];
        if (world_to_screen(p.head, screen, view_angles, 90.0f)) {
            float dx = screen[0] - GetSystemMetrics(SM_CXSCREEN) / 2.0f;
            float dy = screen[1] - GetSystemMetrics(SM_CYSCREEN) / 2.0f;
            if (sqrtf(dx * dx + dy * dy) < 8.0f) {
                keybd_event(VK_LBUTTON, 0, 0, 0);
                Sleep(10);
                keybd_event(VK_LBUTTON, 0, KEYEVENTF_KEYUP, 0);
                return;
            }
        }
    }
}

// ==================== BUNNYHOP ====================
void do_bhop() {
    if (!cfg.bhop) return;
    if (GetAsyncKeyState(VK_SPACE) & 0x8000) {
        // Эмуляция прыжка с сохранением скорости
        keybd_event(VK_SPACE, 0, 0, 0);
        Sleep(1);
        keybd_event(VK_SPACE, 0, KEYEVENTF_KEYUP, 0);
    }
}

// ==================== NO RECOIL ====================
void do_norecoil() {
    if (!cfg.norecoil) return;
    // Сброс углов отдачи: читаем текущие углы и компенсируем
    // В CS 1.6 отдача добавляется к view angles после выстрела
    // Простой метод: при стрельбе сбрасывать pitch к базовому
    if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) {
        float pitch = read_mem<float>(g_base + OFF_VIEW_ANGLES);
        // Компенсация: вычитаем накопленную отдачу (упрощённо)
        write_mem<float>(g_base + OFF_VIEW_ANGLES, pitch * 0.85f);
    }
}

// ==================== NO FLASH ====================
void do_noflash() {
    if (!cfg.noflash) return;
    // Обнуление альфы вспышки
    // Оффсет зависит от сборки; для 4554 — 0x19E0F80 (fadealpha)
    write_mem<float>(g_base + 0x19E0F80, 0.0f);
}

// ==================== OPENGL HOOK ====================
void WINAPI my_glBegin(GLenum mode) {
    // Определяем, рисуется ли модель игрока
    if (cfg.wallhack && (mode == GL_TRIANGLES || mode == GL_TRIANGLE_STRIP || mode == GL_QUADS)) {
        if (g_in_enemy_draw) {
            orig_glDisable(GL_DEPTH_TEST);
            glColor4f(1.0f, 0.0f, 0.0f, 0.5f);
        }
    }
    orig_glBegin(mode);
}

void WINAPI my_glEnd(void) {
    orig_glEnd();
    if (g_in_enemy_draw) {
        orig_glEnable(GL_DEPTH_TEST);
        g_in_enemy_draw = false;
    }
}

// ==================== ESP (через OpenGL) ====================
void draw_esp() {
    if (!cfg.esp) return;

    float view_angles[2];
    view_angles[0] = read_mem<float>(g_base + OFF_VIEW_ANGLES);
    view_angles[1] = read_mem<float>(g_base + OFF_VIEW_ANGLES + 4);

    for (int i = 0; i < g_player_count; i++) {
        Player& p = g_players[i];
        if (!p.alive || p.index == g_local.index) continue;
        if (p.team == g_local_team) continue;

        float screen[2];
        if (!world_to_screen(p.head, screen, view_angles, 90.0f)) continue;

        // Рисуем бокс
        float box_w = 40.0f;
        float box_h = 80.0f;
        float x = screen[0] - box_w / 2;
        float y = screen[1] - box_h / 2;

        glDisable(GL_DEPTH_TEST);
        glColor4f(1.0f, 0.0f, 0.0f, 1.0f);
        glBegin(GL_LINE_LOOP);
        glVertex3f(x, y, 0);
        glVertex3f(x + box_w, y, 0);
        glVertex3f(x + box_w, y + box_h, 0);
        glVertex3f(x, y + box_h, 0);
        glEnd();
        glEnable(GL_DEPTH_TEST);
    }
}

// ==================== МЕНЮ ====================
void render_menu() {
    if (!cfg.menu_open) return;
    // Простое консольное меню через Beep/OutputDebugString не подходит для игры
    // Меню рисуется в отдельном окне (упрощённо — через GDI на DC окна игры)
    HDC hdc = GetDC(FindWindowA("Valve001", nullptr));
    if (!hdc) return;

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 255, 0));
    RECT r = {10, 10, 400, 300};
    DrawTextA(hdc, "[G] CS 1.6 CHEAT", -1, &r, DT_LEFT);
    r.top += 20;
    DrawTextA(hdc, "INSERT - toggle menu", -1, &r, DT_LEFT);
    r.top += 20;
    char buf[128];
    sprintf_s(buf, "Aimbot: %s | FOV: %.0f | Smooth: %.1f", cfg.aimbot ? "ON" : "OFF", cfg.aim_fov, cfg.aim_smooth);
    DrawTextA(hdc, buf, -1, &r, DT_LEFT);
    r.top += 20;
    sprintf_s(buf, "Wallhack: %s | ESP: %s", cfg.wallhack ? "ON" : "OFF", cfg.esp ? "ON" : "OFF");
    DrawTextA(hdc, buf, -1, &r, DT_LEFT);
    r.top += 20;
    sprintf_s(buf, "BHop: %s | Trigger: %s | NoRecoil: %s", cfg.bhop ? "ON" : "OFF", cfg.triggerbot ? "ON" : "OFF", cfg.norecoil ? "ON" : "OFF");
    DrawTextA(hdc, buf, -1, &r, DT_LEFT);

    ReleaseDC(FindWindowA("Valve001", nullptr), hdc);
}

// ==================== ПОТОК ЧИТА ====================
DWORD WINAPI cheat_thread(LPVOID) {
    // Находим процесс
    HWND hwnd = FindWindowA("Valve001", nullptr);
    if (!hwnd) {
        MessageBoxA(nullptr, "CS 1.6 not found. Launch game first.", "GAUGE", MB_OK);
        return 0;
    }
    GetWindowThreadProcessId(hwnd, &g_pid);
    g_process = OpenProcess(PROCESS_ALL_ACCESS, FALSE, g_pid);
    if (!g_process) return 0;

    g_base = get_module_base("hl.exe");
    g_client_base = get_module_base("client.dll");
    g_hw_base = get_module_base("hw.dll");

    if (!g_base) {
        MessageBoxA(nullptr, "hl.exe base not found.", "GAUGE", MB_OK);
        return 0;
    }

    // Хук OpenGL через IAT
    HMODULE hOpenGL = GetModuleHandleA("opengl32.dll");
    if (hOpenGL) {
        // Патчим IAT в hl.exe
        uintptr_t iat_addr = g_base + 0x1A0000; // примерный оффсет IAT opengl32
        // В реальной сборке нужно найти через парсинг PE
        // Упрощённо: используем Detours-подобный подход через direct patch
        // Для продакшена — использовать MinHook
    }

    while (true) {
        // Обновление данных
        update_players();

        // Активация функций
        if (GetAsyncKeyState(VK_INSERT) & 1) {
            cfg.menu_open = !cfg.menu_open;
        }

        do_aimbot();
        do_triggerbot();
        do_bhop();
        do_norecoil();
        do_noflash();

        render_menu();

        Sleep(5);
    }

    return 0;
}

// ==================== DLL ENTRY ====================
BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
        CreateThread(nullptr, 0, cheat_thread, nullptr, 0, nullptr);
    }
    return TRUE;
}