/*
 * test_game_shoot.c — тесты этапа "ходы за действия с оружием":
 * стоимости операций с оружием, режимы стрельбы и подбор предметов
 * за шаг.
 *
 * Проверяются:
 *   - objects_action_steps: реальная стоимость действия из базовой —
 *     высокая Скорость уменьшает стоимость (0.5 при 100), низкая
 *     Мораль увеличивает (1.25 при 0), при 50/50 равна базовой;
 *     base_steps <= 0 -> 0, st == NULL -> база без поправок;
 *   - стоимости выстрелов в описаниях оружия из config/objects.cfg:
 *     пистолеты (до 3 кг) — 3/4/2 (навскидку/прицельно/перезарядка),
 *     винтовки (3..6 кг) — 4/5/3, тяжелое (от 6 кг) — 6/7/5
 *     (ключи steps_quick_shot/steps_aimed_shot/steps_reload);
 *   - режимы стрельбы: N — навскидку, B — прицельная; включаются
 *     только у выбранного юнита игрока с выбранным основным оружием,
 *     взаимоисключимы друг с другом и с режимом перемещения (J),
 *     сбрасываются в начале хода игрока (game_turn_begin);
 *   - прицел-курсор: в режиме стрельбы на ячейке под курсором рисуется
 *     красный прицел ({target_marker} img/windows.png); клик в режиме
 *     стрельбы не меняет выбор объекта;
 *   - подбор предмета тратит 1 шаг: перетаскивание предмета с земли в
 *     инвентарь уменьшает остаток шагов и обновляет надпись внизу
 *     окна ("Осталось шагов: N"); на нуле шагов подбор запрещен —
 *     предмет остается на земле (при закрытии окна остается в списке
 *     объектов карты), внизу окна показывается "Нет шагов: предмет
 *     не поднят"; подбор оружия в слот основного оружия тоже тратит
 *     шаг; выбрасывание на землю шагов не стоит.
 *
 * Сборка (из корня репозитория):
 *   cc -std=c99 -O2 -Wall -I<SDL2 inc> -Isrc \
 *      tests/test_game_shoot.c src/nav.c src/inventory.c src/inventory_ui.c \
 *      src/objects.c src/map.c src/font.c src/ui.c src/readconfig.c \
 *      src/utf8_win1251.c -o build/test_game_shoot -l:libSDL2-2.0.so.0 -lm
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
#include "game.c"           /* доступ к g_selected, g_steps, g_shoot_mode,
                               g_move_mode, game_turn_begin и т.д.       */
#undef static

#define TEST_MAP_PATH "/tmp/lrebel_shoottest.map"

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

/* перетаскивание мышью: нажать в (x0,y0), перенести в (x1,y1), отпустить */
static void drag_left(int x0, int y0, int x1, int y1)
{
    push_mouse_motion(x0, y0);
    push_mouse_button(SDL_BUTTON_LEFT, 1, x0, y0);
    frame();
    push_mouse_motion(x1, y1);
    frame();
    push_mouse_button(SDL_BUTTON_LEFT, 0, x1, y1);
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

/* число красных точек (тайл прицела 232,36,48) в прямоугольнике */
static int count_red(int x0, int y0, int x1, int y1)
{
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            unsigned char r, g, b;
            read_px(x, y, &r, &g, &b);
            if (r > 150 && g < 110 && b < 110)
                n++;
        }
    return n;
}

/* Windows-1251 строки для сравнения с надписями интерфейса */
static char msg_steps5[64];     /* "Осталось шагов: 5"                */
static char msg_steps4[64];     /* "Осталось шагов: 4"                */
static char msg_no_steps[64];   /* "Нет шагов: предмет не поднят"     */
static void init_expected_strings(void)
{
    utf8_to_win1251("Осталось шагов: 5", msg_steps5, sizeof(msg_steps5));
    utf8_to_win1251("Осталось шагов: 4", msg_steps4, sizeof(msg_steps4));
    utf8_to_win1251("Нет шагов: предмет не поднят",
                    msg_no_steps, sizeof(msg_no_steps));
}

/* экран 1024x768: тайл 24px, камера на юните игрока (30.5, 30.5) */
const float tpx = 24.0f;
/* экранная координата центра ячейки (cx, cy) */
#define CELL_CX(cx) ((int)(((cx) + 0.5f - g_cam.x) * tpx) + 512)
#define CELL_CY(cy) ((int)(((cy) + 0.5f - g_cam.y) * tpx) + 384)

/* Число подбираемых предметов в ячейке (cx, cy) — типы в types[]. */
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

    /* --- тестовая карта 64x64. Порядок объектов: [0] юнит игрока
     *     (30,30), [1] предмет A (30,30 — под юнитом), [2] предмет B
     *     (там же), [3] юнит компьютера (45,45). --- */
    game_map tm;
    assert(map_init(&tm, 64, 64) == 0);
    for (int i = 0; i < 64 * 64; i++)
        tm.layers[0][i] = (unsigned short)MAP_TILE_ID(MAP_SURFACE_ROW, 1);
    assert(map_object_add(&tm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_SPETSNAZ,
                          30.0f, 30.0f, 0) == 0);
    assert(map_object_add_item(&tm, OBJ_TYPE_WEAPON_FIRST + 0,
                               30.0f, 30.0f) == 1);
    assert(map_object_add_item(&tm, OBJ_TYPE_WEAPON_FIRST + 1,
                               30.0f, 30.0f) == 2);
    assert(map_object_add(&tm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_REBELS,
                          45.0f, 45.0f, 0) == 3);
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
    init_expected_strings();
    frame();

    printf("== 1. objects_action_steps: Скорость и Мораль ==\n");
    {
        map_char_stats st;
        memset(&st, 0, sizeof(st));

        st.speed = 50; st.morale = 50;      /* эталонный боец: база      */
        assert(objects_action_steps(&st, 3) == 3);
        assert(objects_action_steps(&st, 4) == 4);
        st.speed = 100; st.morale = 50;     /* высокая Скорость дешевле  */
        assert(objects_action_steps(&st, 3) == 2);   /* 3*0.5 = 1.5 -> 2 */
        assert(objects_action_steps(&st, 4) == 2);   /* 4*0.5 = 2.0 -> 2 */
        st.speed = 0; st.morale = 50;       /* низкая Скорость дороже    */
        assert(objects_action_steps(&st, 3) == 5);   /* 3*1.5 = 4.5 -> 5 */
        st.speed = 50; st.morale = 0;       /* низкая Мораль дороже      */
        assert(objects_action_steps(&st, 3) == 4);   /* 3*1.25 = 3.75->4 */
        assert(objects_action_steps(&st, 2) == 3);   /* 2*1.25 = 2.5 -> 3*/
        st.speed = 50; st.morale = 100;     /* высокая Мораль дешевле    */
        assert(objects_action_steps(&st, 3) == 2);   /* 3*0.75 = 2.25->2 */
        st.speed = 90; st.morale = 80;      /* ветеран                   */
        assert(objects_action_steps(&st, 3) == 2);   /* 3*0.6*0.85=1.53  */
        st.speed = 0; st.morale = 0;        /* худший боец               */
        assert(objects_action_steps(&st, 1) == 2);   /* 1.875 -> 2       */
        assert(objects_action_steps(NULL, 7) == 7);  /* без параметров   */
        assert(objects_action_steps(&st, 0) == 0);   /* бесплатное - 0   */
        /* механика шагов за ход не изменилась */
        st.speed = 50; st.endurance = 50; st.morale = 50;
        assert(objects_char_steps(&st, 0.0f) == 38); /* 50*0.75 = 37.5  */
    }

    printf("== 2. стоимости выстрелов в config/objects.cfg ==\n");
    {
        /* пистолеты (до 3 кг): 3/4/2 */
        assert(objects_desc(0)->weight_kg < 3.0f);
        assert(objects_desc(0)->steps_quick_shot == 3);
        assert(objects_desc(0)->steps_aimed_shot == 4);
        assert(objects_desc(0)->steps_reload == 2);
        assert(objects_desc(3)->steps_quick_shot == 3);
        assert(objects_desc(3)->steps_reload == 2);
        /* винтовки (3..6 кг): 4/5/3 */
        assert(objects_desc(4)->weight_kg >= 3.0f);
        assert(objects_desc(4)->steps_quick_shot == 4);
        assert(objects_desc(4)->steps_aimed_shot == 5);
        assert(objects_desc(4)->steps_reload == 3);
        assert(objects_desc(5)->steps_quick_shot == 4);
        /* тяжелое (от 6 кг): 6/7/5 */
        assert(objects_desc(6)->weight_kg >= OBJECT_WEAPON_HEAVY_KG);
        assert(objects_desc(6)->steps_quick_shot == 6);
        assert(objects_desc(6)->steps_aimed_shot == 7);
        assert(objects_desc(6)->steps_reload == 5);
        assert(objects_desc(9)->steps_reload == 5);
        /* не оружие — стоимости 0 */
        assert(objects_desc(10)->cls == OBJ_CLASS_AMMO);
        assert(objects_desc(10)->steps_quick_shot == 0);
        assert(objects_desc(10)->steps_reload == 0);
    }

    printf("== 3. режимы стрельбы: N/B, взаимосвязь с J, сброс хода ==\n");
    {   /* юнит без основного оружия: N/B не включаются */
        click_left(CELL_CX(30), CELL_CY(30));
        assert(g_selected == 0);
        /* задаем эталонные Скорость и Мораль для детерминизма
         * (map_object_add дает случайные из диапазонов фракции) */
        g_map.objects[0].stats.speed = 50;
        g_map.objects[0].stats.morale = 50;
        push_key('n', SDL_SCANCODE_N);
        frame();
        assert(g_shoot_mode == SHOOT_MODE_NONE);
        /* выдаем юниту пистолет и назначаем основным */
        inventory *pinv = map_object_inventory(&g_map, 0);
        assert(pinv);
        assert(inventory_add_item(pinv, objects_desc(0), NULL) == 0);
        pinv->selected_weapon = &pinv->items_arr[0];
        push_key('n', SDL_SCANCODE_N);
        frame();
        assert(g_shoot_mode == SHOOT_MODE_SNAP);
        assert(g_move_mode == 0);
        /* B переключает на прицельную стрельбу */
        push_key('b', SDL_SCANCODE_B);
        frame();
        assert(g_shoot_mode == SHOOT_MODE_AIMED);
        /* реальная стоимость: эталонный боец платит базовые 3/4 */
        assert(shoot_mode_cost(SHOOT_MODE_SNAP) == 3);
        assert(shoot_mode_cost(SHOOT_MODE_AIMED) == 4);
        /* повторное B выключает режим */
        push_key('b', SDL_SCANCODE_B);
        frame();
        assert(g_shoot_mode == SHOOT_MODE_NONE);
        /* J включает перемещение, N выключает его обратно */
        push_key('j', SDL_SCANCODE_J);
        frame();
        assert(g_move_mode == 1 && g_shoot_mode == SHOOT_MODE_NONE);
        push_key('n', SDL_SCANCODE_N);
        frame();
        assert(g_move_mode == 0 && g_shoot_mode == SHOOT_MODE_SNAP);
        /* сброс в начале нового хода игрока */
        game_turn_begin(GAME_SIDE_PLAYER);
        assert(g_shoot_mode == SHOOT_MODE_NONE && g_move_mode == 0);
    }

    printf("== 4. прицел-курсор и клики в режиме стрельбы ==\n");
    {   /* включаем навскидку и ведем курсор к ячейке (32,30) */
        push_key('n', SDL_SCANCODE_N);
        frame();
        int sx = CELL_CX(32), sy = CELL_CY(30);
        push_mouse_motion(sx, sy);
        frame();
        assert(count_red(sx, sy, sx + (int)tpx, sy + (int)tpx) > 0);
        /* клик в режиме стрельбы не меняет выбор (юнит остается выбран);
         * ячейка (45,30) — вне кнопки "Завершить ход" в панели HUD и без
         * объектов: без режима стрельбы клик снял бы выделение */
        click_left(CELL_CX(45), CELL_CY(30));
        assert(g_selected == 0);
        push_key('n', SDL_SCANCODE_N);   /* выключить режим              */
        frame();
        assert(g_shoot_mode == SHOOT_MODE_NONE);
    }

    printf("== 5. подбор предмета тратит 1 шаг ==\n");
    {
        inventory *pinv = map_object_inventory(&g_map, g_selected);
        assert(inventory_used_count(pinv) == 1);   /* выданный пистолет   */
        int types[8];
        assert(items_at_cell(30, 30, types, 8) == 2); /* предметы A и B  */
        g_steps[g_selected] = 5;
        push_key('i', SDL_SCANCODE_I);
        frame();
        assert(inventory_ui_is_open());
        /* внизу окна — остаток шагов */
        assert(inventory_ui_message() != NULL);
        assert(strcmp(inventory_ui_message(), msg_steps5) == 0);

        /* геометрия окна: сетки 15x15 по 32px (как в test_game_items) */
        inventory_ui_layout lay;
        inventory_ui_get_layout(&lay, 0, 0, 1024, 768);
        assert(lay.has_ground == 1 && lay.cell == 32);

        /* сетка земли: A в (0,0)-(1,0), B в (2,0)-(3,0) (пистолеты 2x1);
         * перетаскиваем A в инвентарь (клетка 5,5): подбор стоит 1 шаг */
        drag_left(lay.gnd_x + 16, lay.gnd_y + 16,
                  lay.grid_x + 5 * 32 + 16, lay.grid_y + 5 * 32 + 16);
        assert(inventory_used_count(pinv) == 2);   /* пистолет + A        */
        assert(g_steps[g_selected] == 4);
        assert(inventory_used_count(&g_ground_inv) == 1); /* B на земле   */
        assert(inventory_ui_message() != NULL);
        assert(strcmp(inventory_ui_message(), msg_steps4) == 0);

        /* на нуле шагов подбор запрещен: B остается на земле, внизу
         * окна — сообщение об отказе, шаги не уходят в минус */
        g_steps[g_selected] = 0;
        drag_left(lay.gnd_x + 2 * 32 + 16, lay.gnd_y + 16,
                  lay.grid_x + 6 * 32 + 16, lay.grid_y + 6 * 32 + 16);
        assert(inventory_used_count(pinv) == 2);   /* B не переложился    */
        assert(inventory_used_count(&g_ground_inv) == 1);
        assert(g_steps[g_selected] == 0);
        assert(inventory_ui_message() != NULL);
        assert(strcmp(inventory_ui_message(), msg_no_steps) == 0);

        /* подбор оружия B в слот основного оружия тоже тратит шаг:
         * пистолет уже лежит в (0,0)-(1,0), A — в (5,5)-(6,5), поэтому
         * B ложится на первое свободное место (2,0)-(3,0) инвентаря */
        g_steps[g_selected] = 1;
        drag_left(lay.gnd_x + 2 * 32 + 16, lay.gnd_y + 16,
                  lay.wp_x + lay.wp_w / 2, lay.wp_y + lay.wp_h / 2);
        assert(g_steps[g_selected] == 0);
        assert(pinv->selected_weapon == inventory_item_at(pinv, 2, 0));
        assert(inventory_used_count(&g_ground_inv) == 0); /* B поднят     */
        assert(inventory_used_count(pinv) == 3);

        /* выбрасывание A на землю шагов НЕ стоит */
        g_steps[g_selected] = 2;
        inventory_item *it = inventory_item_at(pinv, 5, 5);
        assert(it && it->proto == objects_desc(0)); /* A лежит в (5,5)    */
        (void)it;
        drag_left(lay.grid_x + 5 * 32 + 16, lay.grid_y + 5 * 32 + 16,
                  lay.gnd_x + 3 * 32 + 16, lay.gnd_y + 3 * 32 + 16);
        assert(g_steps[g_selected] == 2);
        assert(inventory_used_count(&g_ground_inv) == 1); /* A на земле   */
        assert(inventory_used_count(pinv) == 2);

        /* закрытие окна: подобранные предметы исчезли с земли,
         * выброшенный A вернулся в ячейку юнита */
        push_key('i', SDL_SCANCODE_I);
        frame();
        assert(!inventory_ui_is_open());
        assert(items_at_cell(30, 30, types, 8) == 1);
        assert(types[0] == OBJ_TYPE_WEAPON_FIRST + 0); /* A, не B         */
        assert(g_steps[g_selected] == 2);
        /* выбранный юнит остался выбранным */
        assert(g_selected == 0);
    }

    printf("== 6. окно описания юнита не падает со стоимостями ==\n");
    {   /* у юнита выбрано оружие: окно описания показывает стоимости */
        push_key('p', SDL_SCANCODE_P);
        frame();
        push_key('p', SDL_SCANCODE_P);
        frame();
    }

    game_shutdown();
    printf("test_game_shoot: все проверки пройдены\n");
    return 0;
}
