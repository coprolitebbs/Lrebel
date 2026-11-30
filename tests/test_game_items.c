/*
 * test_game_items.c — тесты выбора объектов и окна инвентаря с сеткой
 * "Предметы на земле".
 *
 * Проверяются:
 *   - приоритет выбора персонажа над подбираемыми предметами: если
 *     персонаж стоит на предмете (или нескольких), ЛКМ выбирает
 *     персонажа, даже если предметы стоят раньше него в списке
 *     объектов карты; предмет вне ячейки персонажа выбирается как
 *     раньше;
 *   - map_object_add_item: добавляет предмет в занятую ячейку
 *     (предметы складываются и лежат под персонажем), отказывает
 *     персонажам и координатам вне карты;
 *   - окно инвентаря в игре: открывается на весь экран, слева сетка
 *     инвентаря, справа — "Предметы на земле" (геометрия раскладки);
 *   - сетка земли наполняется предметами из ячейки выбранного юнита;
 *   - подбор предмета (перенос в инвентарь + закрытие окна): предмет
 *     исчезает с земли — удаляется из списка объектов карты;
 *   - выбрасывание предмета (добавление в сетку земли + закрытие):
 *     предмет появляется в списке объектов карты в ячейке юнита;
 *   - после синхронизации выбранный юнит остается выбранным (индекс
 *     объекта переищется после смещения списка).
 *
 * Сборка (из корня репозитория):
 *   cc -std=c99 -O2 -Wall -I<SDL2 inc> -Isrc \
 *      tests/test_game_items.c src/nav.c src/inventory.c src/inventory_ui.c \
 *      src/objects.c src/map.c src/font.c src/ui.c src/readconfig.c \
 *      src/utf8_win1251.c -o build/test_game_items -l:libSDL2-2.0.so.0 -lm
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
#include "game.c"           /* доступ к g_selected, g_ground_inv,
                               ground_inventory_build и т.д.             */
#undef static

#define TEST_MAP_PATH "/tmp/lrebel_itemstest.map"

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

/* экран 1024x768: тайл 24px, камера на юните игрока (18.5, 15.5) */
const float tpx = 24.0f;
/* экранная координата центра ячейки (cx, cy) */
#define CELL_CX(cx) ((int)(((cx) + 0.5f - g_cam.x) * tpx) + 512)
#define CELL_CY(cy) ((int)(((cy) + 0.5f - g_cam.y) * tpx) + 384)

/* Число подбираемых предметов в ячейке (cx, cy) и их типы (или -1). */
static int items_at_cell(int cx, int cy, int types[], int max)
{
    int n = 0;
    for (int i = 0; i < g_map.object_count; i++) {
        const map_object *o = &g_map.objects[i];
        if (is_unit_type(o->type))
            continue;
        if ((int)floorf(o->x) != cx || (int)floorf(o->y) != cy)
            continue;
        if (n < max)
            types[n] = o->type;
        n++;
    }
    return n;
}

int main(void)
{
    SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);

    /* --- тестовая карта 64x64. Порядок объектов (индексы сохраняются
     *     при загрузке): [0] предмет A (18,15), [1] предмет B (18,15),
     *     [2] юнит игрока (18,15) — стоит на обоих предметах,
     *     [3] предмет C (20,10), [4] юнит компьютера (24,15).
     *     Предметы раньше юнита в списке — так проверяется приоритет
     *     выбора персонажа. Юнит добавляется в массив вручную: и
     *     map_object_add, и map_object_add_item персонажей не ставят,
     *     а занятая предметами ячейка обычному map_object_add запрещена */
    game_map tm;
    assert(map_init(&tm, 64, 64) == 0);
    for (int i = 0; i < 64 * 64; i++)
        tm.layers[0][i] = (unsigned short)MAP_TILE_ID(MAP_SURFACE_ROW, 1);
    /* предметы: тип 0 и 1 — первые описания config/objects.cfg */
    assert(map_object_add(&tm, OBJ_TYPE_WEAPON_FIRST + 0,
                          18.0f, 15.0f, 0) == 0);
    assert(map_object_add_item(&tm, OBJ_TYPE_WEAPON_FIRST + 1,
                               18.0f, 15.0f) == 1);
    {   /* юнит поверх предметов */
        map_object *u = &tm.objects[tm.object_count++];
        memset(u, 0, sizeof(*u));
        u->type = OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_SPETSNAZ;
        u->x = 18.0f;
        u->y = 15.0f;
        u->dir = OBJ_DIR_DOWN;
        u->stats.health = 50;
        u->max_health = 50;
    }
    assert(map_object_add(&tm, OBJ_TYPE_WEAPON_FIRST + 2,
                          20.0f, 10.0f, 0) == 3);
    assert(map_object_add(&tm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_REBELS,
                          24.0f, 15.0f, 0) == 4);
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

    printf("== 1. map_object_add_item: предметы складываются в ячейку ==\n");
    {   /* еще один предмет в занятую ячейку */
        int before = g_map.object_count;
        int idx = map_object_add_item(&g_map, OBJ_TYPE_WEAPON_FIRST,
                                      18.0f, 15.0f);
        assert(idx == before);
        assert(g_map.object_count == before + 1);
        /* персонажей и координаты вне карты map_object_add_item не берет */
        assert(map_object_add_item(&g_map, OBJ_TYPE_CHAR_FIRST,
                                   30.0f, 30.0f) == -1);
        assert(map_object_add_item(&g_map, OBJ_TYPE_WEAPON_FIRST,
                                   -1.0f, 0.0f) == -1);
        assert(map_object_add_item(&g_map, OBJ_TYPE_WEAPON_FIRST,
                                   100.0f, 0.0f) == -1);
        assert(g_map.object_count == before + 1);
        int types[8];
        assert(items_at_cell(18, 15, types, 8) == 3); /* A, B и новый */
        map_object_remove_index(&g_map, idx); /* убрать вспомогательный */
    }

    printf("== 2. приоритет выбора: персонаж важнее предметов в ячейке ==\n");
    click_left(CELL_CX(18), CELL_CY(15));
    assert(g_selected == 2);    /* юнит [2], а не предметы [0]/[1]        */
    click_left(CELL_CX(20), CELL_CY(10));
    assert(g_selected == 3);    /* предмет C без персонажа выбирается     */
    click_left(CELL_CX(24), CELL_CY(15));
    assert(g_selected == 4);    /* юнит компьютера                        */

    printf("== 3. инвентарь на весь экран, справа сетка земли ==\n");
    click_left(CELL_CX(18), CELL_CY(15));    /* выбрать свой юнит        */
    assert(g_selected == 2);
    push_key('i', SDL_SCANCODE_I);
    frame();
    assert(inventory_ui_is_open());
    assert(g_ground_unit == 2);
    {   /* геометрия: две сетки 15x15, окно 1024x768 -> ячейка 32px,
         * инвентарь при x=16, земля при x=528 */
        inventory_ui_layout lay;
        inventory_ui_get_layout(&lay, 0, 0, 1024, 768);
        assert(lay.has_ground == 1);
        assert(lay.cell == 32);
        assert(lay.grid_px == 15 * 32);
        assert(lay.grid_x == 16);
        assert(lay.gnd_x == 16 + 15 * 32 + 32);
        assert(lay.gnd_y == lay.grid_y);
        assert(lay.wp_y == lay.grid_y + lay.grid_px + 12);
    }
    /* сетка земли: предметы A и B из ячейки юнита */
    assert(inventory_used_count(&g_ground_inv) == 2);
    assert(g_ground_inv.items_arr[0].proto == objects_desc(0));
    assert(g_ground_inv.items_arr[1].proto == objects_desc(1));

    printf("== 4. подбор предмета: перенос в инвентарь, предмет пропадает\n"
           "      с земли при закрытии окна ==\n");
    inventory *pinv = map_object_inventory(&g_map, g_selected);
    assert(pinv);
    assert(inventory_used_count(pinv) == 0);
    {   /* перенос первого предмета земли в инвентарь игрока (как
         * перетаскивание мышью в inventory_ui) */
        inventory_item *it = &g_ground_inv.items_arr[0];
        assert(inventory_transfer(pinv, NULL, &g_ground_inv, it,
                                  5, 5, 0) == 0);
    }
    assert(inventory_used_count(pinv) == 1);
    assert(inventory_used_count(&g_ground_inv) == 1);
    push_key('i', SDL_SCANCODE_I);           /* закрыть окно (синхронизация) */
    frame();
    assert(!inventory_ui_is_open());
    assert(g_ground_unit == -1);
    {   /* в ячейке остался только предмет B (тип 1) */
        int types[8];
        int n = items_at_cell(18, 15, types, 8);
        assert(n == 1);
        assert(types[0] == OBJ_TYPE_WEAPON_FIRST + 1);
    }
    assert(inventory_used_count(pinv) == 1);
    assert(pinv->items_arr[0].proto == objects_desc(0));
    /* выбранный юнит остался выбранным (индекс переищен) */
    assert(g_selected >= 0 && g_selected < g_map.object_count);
    assert(is_unit_type(g_map.objects[g_selected].type));
    assert((int)g_map.objects[g_selected].x == 18);
    assert((int)g_map.objects[g_selected].y == 15);

    printf("== 5. выбрасывание предмета: появляется на земле и в списке\n"
           "      объектов карты ==\n");
    push_key('i', SDL_SCANCODE_I);           /* снова открыть окно       */
    frame();
    assert(inventory_ui_is_open());
    assert(inventory_used_count(&g_ground_inv) == 1);
    {   /* положить предмет из инвентаря обратно на землю (как
         * перетаскивание на сетку "Предметы на земле") */
        inventory_item *it = &pinv->items_arr[0];
        assert(inventory_transfer(&g_ground_inv, NULL, pinv, it,
                                  2, 2, 0) == 0);
        assert(inventory_used_count(pinv) == 0);
        assert(inventory_used_count(&g_ground_inv) == 2);
    }
    push_key('i', SDL_SCANCODE_I);           /* закрыть окно             */
    frame();
    {   /* в ячейке снова два предмета: B (тип 1) и вернувшийся A (тип 0) */
        int types[8];
        int n = items_at_cell(18, 15, types, 8);
        assert(n == 2);
        int t0 = -1, t1 = -1;
        for (int k = 0; k < n; k++) {
            if (types[k] == OBJ_TYPE_WEAPON_FIRST + 0) t0 = 1;
            if (types[k] == OBJ_TYPE_WEAPON_FIRST + 1) t1 = 1;
        }
        assert(t0 == 1 && t1 == 1);
    }
    assert(inventory_used_count(pinv) == 0);
    assert(is_unit_type(g_map.objects[g_selected].type));
    assert((int)g_map.objects[g_selected].x == 18);

    printf("== 6. закрытие по ESC тоже синхронизирует землю ==\n");
    push_key('i', SDL_SCANCODE_I);
    frame();
    assert(inventory_ui_is_open());
    {   /* забрать предмет с земли через transfer_find (первое место) */
        int c, r, rot;
        assert(inventory_transfer_find(pinv, NULL, &g_ground_inv,
                                       &g_ground_inv.items_arr[0],
                                       &c, &r, &rot) == 0);
    }
    push_key(27, SDL_SCANCODE_ESCAPE);       /* ESC закрывает окно       */
    frame();
    assert(!inventory_ui_is_open());
    {   /* предметов в ячейке стало на один меньше (1 из 2) */
        int types[8];
        assert(items_at_cell(18, 15, types, 8) == 1);
    }

    game_shutdown();
    printf("test_game_items: все проверки пройдены\n");
    return 0;
}
