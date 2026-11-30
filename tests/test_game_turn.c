/*
 * test_game_turn.c — тесты завершения и перехода хода (клавиша SPACE),
 * окончания партии и прототипа ИИ компьютера.
 *
 * Проверяются:
 *   - SPACE в ход игрока при наличии юнитов, которые еще не делали ходов
 *     (запас шагов не уменьшался с начала хода, g_steps == g_steps_turn):
 *     открывается модальное окно "Действительно завершить ход?" с кнопками
 *     "Ок" и "Отмена";
 *   - окно рисуется поверх карты (пиксельная проверка центра экрана);
 *   - клики мимо кнопок при открытом окне съедаются: объекты под окном
 *     не выбираются;
 *   - ESC и кнопка "Отмена" закрывают окно: ход игрока продолжается,
 *     выбор и режим перемещения сохраняются, кнопка "Завершить ход"
 *     возвращается в панель HUD;
 *   - кнопка "Ок" передает ход компьютеру: после паузы прототип ИИ
 *     (cpu_turn_think — пока ничего не делает) возвращает ход игроку,
 *     юниты компьютера не двигаются, запас шагов игрока сброшен;
 *   - SPACE в ход компьютера игнорируется;
 *   - SPACE при всех сходивших юнитах передает ход без подтверждения;
 *   - окончание партии перед переходом инициативы: если у компьютера
 *     не осталось юнитов со здоровьем больше 0 — окно победы; если
 *     трупы только у игрока — окно поражения (повстанцы победили);
 *     ход при этом не передается, по кнопке "Ок" игра возвращается
 *     в главное меню (g_quit — тот же механизм, что у выхода по ESC).
 *
 * Сборка (из корня репозитория):
 *   cc -std=c99 -O2 -Wall -I<SDL2 inc> -Isrc \
 *      tests/test_game_turn.c src/nav.c src/inventory.c src/inventory_ui.c \
 *      src/objects.c src/map.c src/font.c src/ui.c src/readconfig.c \
 *      src/utf8_win1251.c -o build/test_game_turn -l:libSDL2-2.0.so.0 -lm
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include <SDL.h>

#include "readconfig.h"
#include "utf8_win1251.h"
#include "font.h"
#include "ui.h"
#include "objects.h"
#include "map.h"
#include "nav.h"
#include "inventory.h"
#include "inventory_ui.h"
#include "game.h"

/* --- трюк: открыть static-определения двух модулей в этот TU --- */
#define static
#include "portable_posix.c" /* доступ к g_renderer (чтение пикселей)      */
#include "game.c"           /* доступ к g_turn, g_steps, g_steps_turn,
                               g_confirm_open, g_gameover_open и т.д.    */
#undef static

#define TEST_MAP_PATH "/tmp/lrebel_turntest.map"

/* ------------------------------------------------------------- помощники */

/* один кадр игры: разобрать события, обработать ввод и нарисовать */
static void frame(void)
{
    plat_poll_events();
    game_frame(0.016f);
}

static void push_key(int sym, int scancode)
{
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_KEYDOWN;
    ev.key.keysym.sym = sym;
    ev.key.keysym.scancode = (SDL_Scancode)scancode;
    ev.key.repeat = 0;
    SDL_PushEvent(&ev);
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_KEYUP;
    ev.key.keysym.sym = sym;
    ev.key.keysym.scancode = (SDL_Scancode)scancode;
    SDL_PushEvent(&ev);
}

static void push_mouse_motion(int x, int y)
{
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_MOUSEMOTION;
    ev.motion.x = x;
    ev.motion.y = y;
    SDL_PushEvent(&ev);
}

static void push_mouse_button(int button, int down, int x, int y)
{
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    ev.button.button = (Uint8)button;
    ev.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    ev.button.clicks = 1;
    ev.button.x = x;
    ev.button.y = y;
    SDL_PushEvent(&ev);
}

/* клик левой кнопкой в точке (движение + нажатие + отпускание за 1 кадр) */
static void click_left(int x, int y)
{
    push_mouse_motion(x, y);
    push_mouse_button(SDL_BUTTON_LEFT, 1, x, y);
    push_mouse_button(SDL_BUTTON_LEFT, 0, x, y);
    frame();
}

/* Снимок прямоугольника экрана (для сравнения "до/после"): пиксели
 * текущего кадра запоминаются в буфер. */
static unsigned char g_snap[512 * 512 * 4];
static int g_snap_w = 0, g_snap_h = 0;

static void snapshot_region(int x, int y, int w, int h)
{
    SDL_Rect rect = { x, y, w, h };
    assert(w > 0 && h > 0 && w <= 512 && h <= 512);
    if (SDL_RenderReadPixels(g_renderer, &rect, SDL_PIXELFORMAT_RGBA32,
                             g_snap, w * 4) != 0) {
        fprintf(stderr, "SDL_RenderReadPixels: %s\n", SDL_GetError());
        exit(1);
    }
    g_snap_w = w;
    g_snap_h = h;
}

/* Отличается ли тот же прямоугольник экрана от снимка snapshot_region. */
static int region_differs(int x, int y, int w, int h)
{
    static unsigned char cur[512 * 512 * 4];
    SDL_Rect rect = { x, y, w, h };
    assert(w == g_snap_w && h == g_snap_h);
    if (SDL_RenderReadPixels(g_renderer, &rect, SDL_PIXELFORMAT_RGBA32,
                             cur, w * 4) != 0) {
        fprintf(stderr, "SDL_RenderReadPixels: %s\n", SDL_GetError());
        exit(1);
    }
    return memcmp(cur, g_snap, (size_t)w * (size_t)h * 4) != 0;
}

/* клик по центру кнопки по её индексу в общем массиве */
static void click_button(int idx)
{
    assert(idx >= 0 && idx < ui_buttons_count);
    click_left(ui_buttons[idx].x + ui_buttons[idx].w / 2,
               ui_buttons[idx].y + ui_buttons[idx].h / 2);
}

/* экран 1024x768: тайл 24px, камера на юните игрока (18.5, 15.5) */
const float tpx = 24.0f;
/* экранная координата центра ячейки (cx, cy) */
#define CELL_CX(cx) ((int)(((cx) + 0.5f - g_cam.x) * tpx) + 512)
#define CELL_CY(cy) ((int)(((cy) + 0.5f - g_cam.y) * tpx) + 384)

/* дождаться возврата хода игроку (пауза хода компьютера) */
static void wait_player_turn(void)
{
    for (int k = 0; k < 200 && g_turn == GAME_SIDE_CPU; k++)
        frame();
    assert(g_turn == GAME_SIDE_PLAYER);
}

int main(void)
{
    SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);

    /* --- тестовая карта 64x64: юнит игрока (18,15), юнит компьютера
     *     (24,15); камера при старте центрируется на юните игрока --- */
    game_map tm;
    assert(map_init(&tm, 64, 64) == 0);
    for (int i = 0; i < 64 * 64; i++)
        tm.layers[0][i] = (unsigned short)MAP_TILE_ID(MAP_SURFACE_ROW, 1);
    assert(map_object_add(&tm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_SPETSNAZ,
                          18.0f, 15.0f, 0) == 0);
    assert(map_object_add(&tm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_REBELS,
                          24.0f, 15.0f, 0) == 1);
    assert(map_save(&tm, TEST_MAP_PATH) == 0);
    map_free(&tm);

    /* --- стартовая загрузка (как в main.c) --- */
    config *cfg = config_load("config/main.cfg");
    assert(cfg);
    char chartable[512];
    assert(utf8_to_win1251(config_get(cfg, "font", "chartable", ""),
                           chartable, sizeof(chartable)) >= 0);
    config_free(cfg);
    assert(objects_load("config/objects.cfg") == 0);
    assert(plat_init(1024, 768, "test") == 0);
    assert(font_init(chartable, "img/font.png") == 0);
    assert(ui_init("config/windows.cfg") == 0);
    assert(game_init(TEST_MAP_PATH) == 0);
    frame();

    printf("== 1. исходное состояние: ход игрока, окна не открыты ==\n");
    assert(g_turn == GAME_SIDE_PLAYER);
    assert(g_confirm_open == 0 && g_gameover_open == 0);
    assert(g_steps[0] == g_steps_turn[0]);   /* юнит еще не делал ходов  */
    assert(g_steps[0] >= 1);

    printf("== 2. SPACE при неходивших юнитах — окно подтверждения ==\n");
    push_key(' ', SDL_SCANCODE_SPACE);
    frame();
    assert(g_confirm_open == 1);
    assert(g_turn == GAME_SIDE_PLAYER);      /* ход еще не передан       */
    assert(ui_buttons_count == 2);           /* "Ок" и "Отмена", модально */
    assert(strcmp(ui_buttons[g_btn_confirm_ok].caption, g_txt_btn_ok) == 0);
    assert(strcmp(ui_buttons[g_btn_confirm_cancel].caption,
                  g_txt_btn_cancel) == 0);
    /* окно действительно нарисовано: прямоугольник окна (в центре экрана)
     * отличается от карты без окна — снимок до закрытия (сравнение в п.4) */
    int dwx, dwy, dww, dwh;
    confirm_rect(&dwx, &dwy, &dww, &dwh);
    snapshot_region(dwx, dwy, dww, dwh);

    printf("== 3. клик мимо кнопок при открытом окне не выбирает объект ==\n");
    click_left(CELL_CX(24), CELL_CY(15));    /* по юниту компьютера      */
    click_left(CELL_CX(18), CELL_CY(15));    /* по своему юниту          */
    assert(g_selected == -1);                /* клики съедены (модально) */
    assert(g_confirm_open == 1);

    printf("== 4. ESC закрывает окно подтверждения (как \"Отмена\") ==\n");
    push_key(27, SDL_SCANCODE_ESCAPE);
    frame();
    assert(g_confirm_open == 0);
    assert(g_turn == GAME_SIDE_PLAYER);
    assert(g_btn_end_turn >= 0);             /* кнопка HUD восстановлена */
    frame();
    assert(region_differs(dwx, dwy, dww, dwh)); /* окно исчезло с экрана */

    printf("== 5. \"Отмена\" закрывает окно, состояние игры сохраняется ==\n");
    click_left(CELL_CX(18), CELL_CY(15));    /* выбрать свой юнит        */
    assert(g_selected == 0);
    push_key('j', SDL_SCANCODE_J);
    frame();
    assert(g_move_mode == 1);
    push_key(' ', SDL_SCANCODE_SPACE);
    frame();
    assert(g_confirm_open == 1);
    assert(g_move_mode == 1);                /* режим перемещения жив    */
    click_button(g_btn_confirm_cancel);
    assert(g_confirm_open == 0);
    assert(g_turn == GAME_SIDE_PLAYER);
    assert(g_selected == 0);                 /* выбор сохранился         */
    assert(g_move_mode == 1);                /* режим сохранился         */
    push_key('j', SDL_SCANCODE_J);           /* выключить режим обратно  */
    frame();
    assert(g_move_mode == 0);

    printf("== 6. SPACE, \"Ок\": ход компьютеру, прототип ИИ, возврат ==\n");
    push_key(' ', SDL_SCANCODE_SPACE);
    frame();
    assert(g_confirm_open == 1);
    click_button(g_btn_confirm_ok);
    assert(g_confirm_open == 0);
    assert(g_turn == GAME_SIDE_CPU);
    push_key(' ', SDL_SCANCODE_SPACE);       /* SPACE в ход компьютера   */
    frame();
    assert(g_confirm_open == 0);             /* ...игнорируется          */
    assert(g_turn == GAME_SIDE_CPU);
    wait_player_turn();                      /* пауза, cpu_turn_think    */
    /* прототип ИИ ничего не делает: юниты компьютера не двигаются */
    assert(g_map.objects[1].x == 24.0f && g_map.objects[1].y == 15.0f);
    {   /* шаги юнита игрока сброшены на новый ход */
        int expected = objects_char_steps(&g_map.objects[0].stats, 0.0f);
        assert(g_steps[0] == expected);
        assert(g_steps_turn[0] == expected);
    }

    printf("== 7. все юниты сходили — SPACE передает ход без окна ==\n");
    g_steps[0] = g_steps_turn[0] - 1;        /* юнит «сделал ход»        */
    assert(player_has_unmoved_units() == 0);
    push_key(' ', SDL_SCANCODE_SPACE);
    frame();
    assert(g_confirm_open == 0);
    assert(g_turn == GAME_SIDE_CPU);
    wait_player_turn();

    printf("== 8. победа: у компьютера не осталось живых юнитов ==\n");
    g_map.objects[1].stats.health = 0;       /* юнит компьютера — труп   */
    g_steps[0] = g_steps_turn[0] - 1;        /* свой юнит уже сходил     */
    assert(side_alive(GAME_SIDE_CPU) == 0);
    push_key(' ', SDL_SCANCODE_SPACE);
    frame();
    assert(g_confirm_open == 0);             /* без подтверждения        */
    assert(g_gameover_open == 1);            /* окно результата партии   */
    assert(g_gameover_win == 1);             /* победа игрока            */
    assert(g_turn == GAME_SIDE_PLAYER);      /* ход НЕ передается        */
    assert(ui_buttons_count == 1);
    assert(strcmp(ui_buttons[g_btn_gameover_ok].caption, g_txt_btn_ok) == 0);
    /* снимок окна победы — сравнение с окном поражения в п.9 */
    int gwx, gwy, gww, gwh;
    gameover_rect(&gwx, &gwy, &gww, &gwh);
    snapshot_region(gwx, gwy, gww, gwh);
    click_button(g_btn_gameover_ok);
    assert(g_quit == 1);                     /* выход в главное меню     */

    /* перезапуск игры (как повторный запуск из главного меню) */
    game_shutdown();
    assert(game_init(TEST_MAP_PATH) == 0);
    assert(g_quit == 0);                     /* game_init сбросил флаг   */
    frame();

    printf("== 9. поражение: у игрока только трупы ==\n");
    g_map.objects[0].stats.health = 0;       /* юнит игрока — труп       */
    assert(player_has_unmoved_units() == 0); /* трупы не считаются       */
    assert(side_alive(GAME_SIDE_PLAYER) == 0);
    push_key(' ', SDL_SCANCODE_SPACE);
    frame();
    assert(g_confirm_open == 0);
    assert(g_gameover_open == 1);
    assert(g_gameover_win == 0);             /* повстанцы победили       */
    assert(g_turn == GAME_SIDE_PLAYER);
    frame();
    assert(region_differs(gwx, gwy, gww, gwh)); /* другой текст в окне   */
    click_button(g_btn_gameover_ok);
    assert(g_quit == 1);

    game_shutdown();
    printf("test_game_turn: все проверки пройдены\n");
    return 0;
}
