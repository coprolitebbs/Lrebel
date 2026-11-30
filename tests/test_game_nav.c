/*
 * test_game_nav.c — тесты поиска пути и механики перемещения персонажей
 * в игровом режиме.
 *
 * Часть 1 — модуль поиска пути (nav.h): пути по прямой и в обход блоков
 * запрета передвижения (map.blocks), запрет диагонального «среза углов»,
 * бюджет шагов (путь не длиннее остатка шагов персонажа), занятые
 * объектами ячейки (пользовательский фильтр), недостижимые цели.
 *
 * Часть 2 — игровой режим без реального окна: SDL_VIDEODRIVER=dummy,
 * синтетические события клавиатуры/мыши и чтение пикселей из бэкбуфера
 * рендера (доступ к g_renderer через трюк "#define static" — см.
 * portable_posix.c и game.c в конец файла). Проверяются:
 *   - тайлы-маркеры из img/windows.png ({path_marker}/{target_marker} в
 *     config/windows.cfg, рисование через ui_marker_draw): путь — желтый
 *     НЕЗАКРАШЕННЫЙ квадрат (контур, interior прозрачен), мишень — красное
 *     кольцо с засечками и открытым центром;
 *   - подбираемые предметы (не персонажи) не запрещают путь: путь
 *     строится к ячейке с предметом (тест 12) и СКВОЗЬ нее (тест 22,
 *     запертый коридор с предметом в единственной промежуточной ячейке);
 *   - персонажи рисуются последними (map_draw): персонаж, вставший на
 *     предмет, не перекрывается им (сравнение ячейки с персонажем+предметом
 *     с эталонной ячейкой того же предмета без персонажа — тест 13a);
 *   - режим перемещения (клавиша "J") для выбранного юнита игрока:
 *     путь желтыми квадратиками от юнита к ячейке под курсором (в обход
 *     стен из блоков), поворот юнита к первому шагу пути;
 *   - ЛКМ в режиме перемещения: юнит идет по пути от ячейки к ячейке
 *     с задержкой move_delay (config/main.cfg, секция {main}), после
 *     завершения остаток шагов уменьшается на длину пути;
 *   - шаги кончились (0) — путь не строится, клики не двигают юнита;
 *   - кнопка "Завершить ход" в панели HUD: ход переходит компьютеру и
 *     после паузы возвращается игроку с новым запасом шагов
 *     (objects_char_steps).
 *
 * Сборка (из корня репозитория):
 *   cc -std=c99 -O2 -Wall -I<SDL2 inc> -Isrc \
 *      tests/test_game_nav.c src/nav.c src/inventory.c src/inventory_ui.c \
 *      src/objects.c src/map.c src/font.c src/ui.c src/readconfig.c \
 *      src/utf8_win1251.c -o build/test_game_nav -l:libSDL2-2.0.so.0 -lm
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <math.h>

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
#include "game.c"           /* доступ к g_selected, g_turn, g_steps,
                               g_move_mode, g_hover_path и т.д.          */
#undef static

#define TEST_MAP_PATH "/tmp/lrebel_navtest.map"
#define TEST_MAP_PATH2 "/tmp/lrebel_navtest2.map"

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

static void read_px(int x, int y, unsigned char *r, unsigned char *g,
                    unsigned char *b)
{
    unsigned char px[4];
    SDL_Rect rect = { x, y, 1, 1 };
    if (SDL_RenderReadPixels(g_renderer, &rect, SDL_PIXELFORMAT_RGBA32,
                             px, 4) != 0) {
        fprintf(stderr, "SDL_RenderReadPixels: %s\n", SDL_GetError());
        exit(1);
    }
    *r = px[0];
    *g = px[1];
    *b = px[2];
}

static int is_yellow(unsigned char r, unsigned char g, unsigned char b)
{
    return r > 200 && g > 180 && b < 110;
}

static int is_red(unsigned char r, unsigned char g, unsigned char b)
{
    return r > 180 && g < 100 && b < 120;
}

/* экран 1024x768: тайл 24px, камера на юните (18.5, 15.5) */
const float tpx = 24.0f;
/* экранная координата центра ячейки (cx, cy) */
#define CELL_CX(cx) ((int)(((cx) + 0.5f - g_cam.x) * tpx) + 512)
#define CELL_CY(cy) ((int)(((cy) + 0.5f - g_cam.y) * tpx) + 384)

/* попиксельное сравнение двух ячеек карты (24x24) на экране: ячейки
 * считаются разными, если хотя бы один пиксель отличается */
static int cells_equal(int cx1, int cy1, int cx2, int cy2)
{
    int ax = CELL_CX(cx1) - 12, ay = CELL_CY(cy1) - 12;
    int bx = CELL_CX(cx2) - 12, by = CELL_CY(cy2) - 12;
    for (int y = 0; y < 24; y++)
        for (int x = 0; x < 24; x++) {
            unsigned char r1, g1, b1, r2, g2, b2;
            read_px(ax + x, ay + y, &r1, &g1, &b1);
            read_px(bx + x, by + y, &r2, &g2, &b2);
            if (r1 != r2 || g1 != g2 || b1 != b2)
                return 0;
        }
    return 1;
}

/* число точек с предикатом в прямоугольнике [x0..x1) x [y0..y1) */
static int count_px(int x0, int y0, int x1, int y1,
                    int (*pred)(unsigned char, unsigned char, unsigned char))
{
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            unsigned char r, g, b;
            read_px(x, y, &r, &g, &b);
            if (pred(r, g, b))
                n++;
        }
    return n;
}

/* структурная проверка пути: шаги смежны (8 направлений), не попадают
 * в блоки запрета, последняя ячейка — цель */
static int path_valid(const game_map *m, int sx, int sy, int tx, int ty,
                      const nav_path *p)
{
    if (p->step_count == 0)
        return 0;
    int px = sx, py = sy;
    for (int k = 0; k < p->step_count; k++) {
        int dx = (int)p->steps[k][0] - px;
        int dy = (int)p->steps[k][1] - py;
        if (dx < -1 || dx > 1 || dy < -1 || dy > 1 || (dx == 0 && dy == 0))
            return 0;
        int cx = (int)p->steps[k][0], cy = (int)p->steps[k][1];
        if (cx < 0 || cy < 0 || cx >= m->w || cy >= m->h)
            return 0;
        if (m->blocks[cy * m->w + cx])
            return 0;
        px = cx;
        py = cy;
    }
    return px == tx && py == ty;
}

/* фильтр для теста занятых ячеек: user — массив запрещенных индексов */
static int blocked_list_cb(const game_map *m, int cx, int cy, void *user)
{
    (void)m;
    const int *list = (const int *)user;
    for (int k = 0; k < list[0]; k++)
        if (list[1 + 2 * k] == cx && list[2 + 2 * k] == cy)
            return 1;
    return 0;
}

int main(void)
{
    /* ================= часть 1: модуль поиска пути (nav.h) ============ */

    game_map m;
    assert(map_init(&m, 64, 64) == 0);

    nav_path p;

    printf("== 1. путь по прямой ==\n");
    p = nav_find_path(&m, 10, 10, 14, 10, 10, NULL, NULL);
    assert(p.step_count == 4);
    assert(path_valid(&m, 10, 10, 14, 10, &p));

    printf("== 2. обход одиночного блока запрета ==\n");
    m.blocks[10 * 64 + 12] = 1;
    p = nav_find_path(&m, 10, 10, 14, 10, 20, NULL, NULL);
    assert(p.step_count == 4);
    assert(path_valid(&m, 10, 10, 14, 10, &p));
    for (int k = 0; k < p.step_count; k++)
        assert(!((int)p.steps[k][0] == 12 && (int)p.steps[k][1] == 10));
    m.blocks[10 * 64 + 12] = 0;

    printf("== 3. стена целиком разделяет карту — пути нет ==\n");
    for (int y = 0; y < 64; y++)
        m.blocks[y * 64 + 12] = 1;
    p = nav_find_path(&m, 10, 10, 14, 10, 200, NULL, NULL);
    assert(p.step_count == 0);
    for (int y = 0; y < 64; y++)
        m.blocks[y * 64 + 12] = 0;

    printf("== 4. бюджет шагов: короче бюджета — путь есть, нет — пусто ==\n");
    p = nav_find_path(&m, 10, 10, 14, 10, 3, NULL, NULL);
    assert(p.step_count == 0);            /* нужно 4 шага                 */
    p = nav_find_path(&m, 10, 10, 14, 10, 4, NULL, NULL);
    assert(p.step_count == 4);

    printf("== 5. диагональ через всю карту, лимит больше 255 урезается ==\n");
    p = nav_find_path(&m, 0, 0, 63, 63, 1000, NULL, NULL);
    assert(p.step_count == 63);           /* 63 диагональных шага         */
    assert(path_valid(&m, 0, 0, 63, 63, &p));

    printf("== 6. диагональ не срезает угол стены ==\n");
    m.blocks[4 * 64 + 5] = 1;             /* стена в (5,4)                */
    p = nav_find_path(&m, 4, 4, 5, 5, 10, NULL, NULL);
    assert(p.step_count == 2);            /* в обход: (4,5) -> (5,5)      */
    assert((int)p.steps[0][0] == 4 && (int)p.steps[0][1] == 5);
    assert(path_valid(&m, 4, 4, 5, 5, &p));
    m.blocks[4 * 64 + 5] = 0;

    printf("== 7. ячейки, занятые другими объектами, обходятся ==\n");
    {
        int list[1 + 2 * 3] = { 3, 11, 10, 11, 11, 12, 10 };
        p = nav_find_path(&m, 10, 10, 14, 10, 20, blocked_list_cb, list);
        assert(p.step_count > 0);
        assert(path_valid(&m, 10, 10, 14, 10, &p));
        for (int k = 0; k < p.step_count; k++)
            for (int j = 0; j < 3; j++)
                assert(!((int)p.steps[k][0] == list[1 + 2 * j] &&
                         (int)p.steps[k][1] == list[2 + 2 * j]));
    }

    printf("== 8. вырожденные случаи — пустой путь ==\n");
    assert(nav_find_path(NULL, 0, 0, 1, 0, 10, NULL, NULL).step_count == 0);
    assert(nav_find_path(&m, 10, 10, 10, 10, 10, NULL, NULL).step_count
           == 0);                         /* старт совпадает с целью      */
    assert(nav_find_path(&m, 10, 10, 14, 10, 0, NULL, NULL).step_count
           == 0);                         /* шагов не осталось            */
    assert(nav_find_path(&m, 10, 10, 64, 10, 10, NULL, NULL).step_count
           == 0);                         /* цель вне карты               */
    assert(nav_find_path(&m, 10, 10, -1, 10, 10, NULL, NULL).step_count
           == 0);
    assert(nav_find_path(&m, 10, 10, 14, 10, 300, NULL, NULL).step_count
           == 4);                         /* лимит > 255 урезается        */

    printf("== 9. направление по смещению (map_dir_from_delta) ==\n");
    assert(map_dir_from_delta(0, -1) == OBJ_DIR_UP);
    assert(map_dir_from_delta(0, 1) == OBJ_DIR_DOWN);
    assert(map_dir_from_delta(-1, 0) == OBJ_DIR_LEFT);
    assert(map_dir_from_delta(1, 0) == OBJ_DIR_RIGHT);
    assert(map_dir_from_delta(-1, -1) == OBJ_DIR_LU);
    assert(map_dir_from_delta(1, -1) == OBJ_DIR_RU);
    assert(map_dir_from_delta(-1, 1) == OBJ_DIR_LD);
    assert(map_dir_from_delta(1, 1) == OBJ_DIR_RD);
    assert(map_dir_from_delta(0, 0) == -1);

    map_free(&m);

    /* ================= часть 2: игровой режим (SDL dummy) ============= */

    SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);

    /* --- тестовая карта 64x64: стена из блоков запрета x=20, y=10..20;
     *     юнит игрока слева от стены (18,15), юнит компьютера справа --- */
    game_map tm;
    assert(map_init(&tm, 64, 64) == 0);
    for (int i = 0; i < 64 * 64; i++)
        tm.layers[0][i] = (unsigned short)MAP_TILE_ID(MAP_SURFACE_ROW, 1);
    for (int y = 10; y <= 20; y++)
        tm.blocks[y * 64 + 20] = 1;
    assert(map_object_add(&tm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_SPETSNAZ,
                          18.0f, 15.0f, 0) == 0);
    assert(map_object_add(&tm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_REBELS,
                          24.0f, 15.0f, 0) == 1);
    /* подбираемые предметы (не персонажи): один — прямо на пути юнита
     * (19,15), второй такой же — эталонная ячейка (19,17) для проверки
     * порядка отрисовки (предмет под персонажем) */
    assert(map_object_add(&tm, OBJ_TYPE_WEAPON_FIRST + 0,
                          19.0f, 15.0f, 0) == 2);
    assert(map_object_add(&tm, OBJ_TYPE_WEAPON_FIRST + 0,
                          19.0f, 17.0f, 0) == 3);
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

    printf("== 10. задержка шага читается из config/main.cfg ==\n");
    assert(g_move_delay == 0.15f);
    assert(g_move_mode == 0 && g_move_active == 0);
    assert(g_turn == GAME_SIDE_PLAYER);
    int steps0 = g_steps[0];
    assert(steps0 >= 1);

    printf("== 10a. тайлы-маркеры: путь — незакрашенный квадрат, мишень ==\n");
    {
        /* тайлы рисуются из img/windows.png ({path_marker} и
         * {target_marker} в config/windows.cfg) через ui_marker_draw;
         * тайл пути — ТОЛЬКО контур (interior прозрачен), мишень —
         * красное кольцо с засечками и открытым центром */
        plat_clear_screen(0, 0, 0);
        ui_marker_draw(UI_MARKER_PATH, 100, 100, 64, 64);
        ui_marker_draw(UI_MARKER_TARGET, 200, 100, 64, 64);
        plat_flip_frame();
        unsigned char r, g, b;
        read_px(104, 132, &r, &g, &b);
        assert(is_yellow(r, g, b));          /* контур пути желтый        */
        read_px(132, 132, &r, &g, &b);
        assert(!is_yellow(r, g, b));         /* interior НЕ закрашен      */
        assert(r < 60 && g < 60 && b < 60);  /* сквозь тайл виден фон     */
        read_px(212, 132, &r, &g, &b);
        assert(is_red(r, g, b));             /* кольцо мишени красное     */
        read_px(232, 110, &r, &g, &b);
        assert(is_red(r, g, b));             /* верхняя засечка мишени    */
        read_px(232, 132, &r, &g, &b);
        assert(!is_red(r, g, b));            /* центр мишени открыт       */
        assert(r < 60 && g < 60 && b < 60);
        /* вернуть на экран кадр игры для последующих проверок пикселей */
        frame();
    }

    printf("== 10b. предмет на карте рисуется; две одинаковые ячейки равны ==\n");
    /* предметы (19,15) и (19,17) — один тип, одна поверхность: до всякого
     * выделения/пути ячейки попиксельно одинаковы; и при этом предмет
     * отличим от пустой земли (19,16) — он действительно нарисован */
    assert(cells_equal(19, 15, 19, 17));
    assert(!cells_equal(19, 15, 19, 16));

    printf("== 11. выбор юнита и включение режима перемещения (J) ==\n");
    click_left(CELL_CX(18), CELL_CY(15));
    assert(g_selected == 0);
    push_key('j', SDL_SCANCODE_J);
    frame();
    assert(g_move_mode == 1);
    assert(g_hover_path.step_count == 0);   /* курсор еще не задал цель  */

    printf("== 12. путь желтыми квадратиками к ячейке под курсором ==\n");
    /* в ячейке цели (19,15) лежит подбираемый предмет: путь к нему
     * строится (предмет — не препятствие, персонаж сможет встать на него
     * и подобрать — см. следующие этапы) */
    /* до включения режима желтого в клетке справа нет */
    assert(count_px(CELL_CX(19) - 8, CELL_CY(15) - 8,
                    CELL_CX(19) + 8, CELL_CY(15) + 8, is_yellow) == 0);
    push_mouse_motion(CELL_CX(19), CELL_CY(15));
    frame();
    assert(g_hover_path.step_count == 1);
    assert((int)g_hover_path.steps[0][0] == 19 &&
           (int)g_hover_path.steps[0][1] == 15);
    assert(g_map.objects[0].dir == OBJ_DIR_RIGHT); /* поворот к 1-му шагу */
    assert(count_px(CELL_CX(19) - 8, CELL_CY(15) - 8,
                    CELL_CX(19) + 8, CELL_CY(15) + 8, is_yellow) > 100);

    printf("== 13. ЛКМ: юнит идет по пути, остаток шагов уменьшается ==\n");
    click_left(CELL_CX(19), CELL_CY(15));
    assert(g_move_active == 1);
    for (int k = 0; k < 200 && g_move_active; k++)
        frame();
    assert(g_move_active == 0);
    assert(g_map.objects[0].x == 19.0f && g_map.objects[0].y == 15.0f);
    assert(g_steps[0] == steps0 - 1);
    assert(g_selected == 0);

    printf("== 13a. персонаж на предмете: предмет рисуется ПОД персонажем ==\n");
    /* персонаж стоит в ячейке предмета (19,15); эталонная ячейка (19,17)
     * — тот же предмет без персонажа. Если бы предмет рисовался поверх
     * персонажа, ячейки были бы попиксельно равны; персонажи рисуются
     * последними (map_draw), поэтому ячейки разные */
    assert(!cells_equal(19, 15, 19, 17));

    printf("== 14. путь в обход стены не пересекает блоки запрета ==\n");
    g_steps[0] = 30;                      /* гарантированный запас        */
    push_mouse_motion(CELL_CX(21), CELL_CY(15)); /* за стеной x=20        */
    frame();
    assert(g_hover_path.step_count > 0);
    assert(g_hover_path.step_count <= 30);
    assert(path_valid(&g_map, 19, 15, 21, 15, &g_hover_path));
    /* стена — желтых квадратиков на ячейках стены нет */
    assert(count_px(CELL_CX(20) - 8, CELL_CY(15) - 8,
                    CELL_CX(20) + 8, CELL_CY(15) + 8, is_yellow) == 0);
    /* первый шаг пути — желтый квадратик */
    assert(count_px(CELL_CX((int)g_hover_path.steps[0][0]) - 8,
                    CELL_CY((int)g_hover_path.steps[0][1]) - 8,
                    CELL_CX((int)g_hover_path.steps[0][0]) + 8,
                    CELL_CY((int)g_hover_path.steps[0][1]) + 8,
                    is_yellow) > 100);
    assert(g_hover_path.step_count == 14); /* обход стены: 14 шагов       */

    printf("== 15. клик по ячейке компьютера (занята) — пути нет ==\n");
    push_mouse_motion(CELL_CX(24), CELL_CY(15));
    frame();
    assert(g_hover_path.step_count == 0);  /* ячейка занята другим юнитом */
    click_left(CELL_CX(24), CELL_CY(15));
    assert(g_move_active == 0);
    assert(g_map.objects[0].x == 19.0f);

    printf("== 16. клик по достижимой ячейке: юнит обходит стену ==\n");
    push_mouse_motion(CELL_CX(21), CELL_CY(15));
    frame();
    click_left(CELL_CX(21), CELL_CY(15));
    assert(g_move_active == 1);
    /* во время перемещения клик по кнопке "Завершить ход" не работает */
    click_left(1024 - 256 - 19 + 128, 768 - 57 - 9 + 28);
    assert(g_turn == GAME_SIDE_PLAYER);
    for (int k = 0; k < 400 && g_move_active; k++)
        frame();
    assert(g_move_active == 0);
    assert(g_map.objects[0].x == 21.0f && g_map.objects[0].y == 15.0f);
    assert(g_steps[0] == 30 - 14);

    printf("== 17. шаги кончились — путь не строится, юнит не ходит ==\n");
    g_steps[0] = 0;
    push_mouse_motion(CELL_CX(22), CELL_CY(15));
    frame();
    assert(g_hover_path.step_count == 0);
    click_left(CELL_CX(22), CELL_CY(15));
    assert(g_move_active == 0);
    assert(g_map.objects[0].x == 21.0f && g_map.objects[0].y == 15.0f);

    printf("== 18. \"Завершить ход\": ход компьютера, затем возврат игроку ==\n");
    click_left(1024 - 256 - 19 + 128, 768 - 57 - 9 + 28);
    assert(g_turn == GAME_SIDE_CPU);
    assert(g_move_mode == 0);              /* режим перемещения сброшен   */
    for (int k = 0; k < 80 && g_turn == GAME_SIDE_CPU; k++)
        frame();
    assert(g_turn == GAME_SIDE_PLAYER);    /* пауза 1с прошла             */
    {
        int expected = objects_char_steps(&g_map.objects[0].stats, 0.0f);
        assert(g_steps[0] == expected);    /* новый запас шагов на ход    */
    }

    printf("== 19. после нового хода режим J снова доступен ==\n");
    click_left(CELL_CX(21), CELL_CY(15));
    assert(g_selected == 0);
    push_key('j', SDL_SCANCODE_J);
    frame();
    assert(g_move_mode == 1);
    push_mouse_motion(CELL_CX(22), CELL_CY(15));
    frame();
    assert(g_hover_path.step_count == 1);
    push_key('j', SDL_SCANCODE_J);         /* повторное J выключает режим */
    frame();
    assert(g_move_mode == 0);
    assert(g_hover_path.step_count == 0);

    printf("== 20. ESC в режиме перемещения закрывает его, а не игру ==\n");
    push_key('j', SDL_SCANCODE_J);
    frame();
    assert(g_move_mode == 1);
    push_key(27, SDL_SCANCODE_ESCAPE);
    frame();
    assert(g_move_mode == 0);
    assert(g_quit == 0);

    printf("== 21. несколько кадров без ввода — игра стабильна ==\n");
    for (int k = 0; k < 30; k++)
        frame();
    assert(g_quit == 0);

    printf("== 22. путь СКВОЗЬ ячейку с предметом (запертый коридор) ==\n");
    {
        /* отдельная карта: коридор (10,10) -> (11,10) -> (12,10), все
         * прочие соседние ячейки заперты блоками запрета передвижения;
         * в единственной промежуточной ячейке (11,10) лежит предмет —
         * путь обязан пройти через него (предмет не препятствие) */
        game_shutdown();
        game_map cm;
        assert(map_init(&cm, 32, 32) == 0);
        for (int i = 0; i < 32 * 32; i++)
            cm.layers[0][i] = (unsigned short)MAP_TILE_ID(MAP_SURFACE_ROW, 1);
        cm.blocks[9 * 32 + 10] = 1;   /* (10,9)  */
        cm.blocks[9 * 32 + 11] = 1;   /* (11,9)  */
        cm.blocks[9 * 32 + 12] = 1;   /* (12,9)  */
        cm.blocks[11 * 32 + 10] = 1;  /* (10,11) */
        cm.blocks[11 * 32 + 11] = 1;  /* (11,11) */
        cm.blocks[11 * 32 + 12] = 1;  /* (12,11) */
        assert(map_object_add(&cm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_SPETSNAZ,
                              10.0f, 10.0f, 0) == 0);
        assert(map_object_add(&cm, OBJ_TYPE_WEAPON_FIRST + 0,
                              11.0f, 10.0f, 0) == 1);
        assert(map_save(&cm, TEST_MAP_PATH2) == 0);
        map_free(&cm);

        assert(game_init(TEST_MAP_PATH2) == 0);
        frame();
        click_left(CELL_CX(10), CELL_CY(10));
        assert(g_selected == 0);
        push_key('j', SDL_SCANCODE_J);
        frame();
        assert(g_move_mode == 1);
        push_mouse_motion(CELL_CX(12), CELL_CY(10));
        frame();
        assert(g_hover_path.step_count == 2);
        assert((int)g_hover_path.steps[0][0] == 11 &&
               (int)g_hover_path.steps[0][1] == 10);   /* ячейка предмета */
        assert((int)g_hover_path.steps[1][0] == 12 &&
               (int)g_hover_path.steps[1][1] == 10);
        int s22 = g_steps[0];
        click_left(CELL_CX(12), CELL_CY(10));
        assert(g_move_active == 1);
        for (int k = 0; k < 300 && g_move_active; k++)
            frame();
        assert(g_move_active == 0);
        assert(g_map.objects[0].x == 12.0f && g_map.objects[0].y == 10.0f);
        assert(g_steps[0] == s22 - 2);    /* шаги уменьшились на длину пути */
        /* предмет остался лежать в коридоре (подбирание — отдельный этап) */
        assert(map_object_index_at(&g_map, 11, 10) == 1);
    }

    game_shutdown();
    printf("test_game_nav: все проверки пройдены\n");
    return 0;
}
