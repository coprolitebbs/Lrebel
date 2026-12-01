/*
 * test_game_shot.c — тесты этапа "стрельба": прототипы выстрелов
 * ({shotN} в config/objects.cfg), формулы попадания и урона и полный
 * цикл выстрела в игре.
 *
 * Проверяются:
 *   - загрузка прототипов выстрелов: секции {shot1}..{shot10} — тайл
 *     летящего снаряда в img/gtiles.png (ряд 23: колонка 1 — пуля
 *     пистолетов/винтовок/пулемета, 2 — шар плазмы, 3 — ракета,
 *     4 — шар огня), дальность в шагах (32; огнемет — 14), базовый
 *     урон, скорость полета;
 *   - привязка shot=N: каждый вид оружия ссылается на свой элемент
 *     массива прототипов, у не-оружия выстрела нет (shot_index = -1);
 *   - objects_shot_hit_chance: Меткость стрелка, низкая Мораль
 *     снижает шанс, прицельный выстрел точнее навскидку, с дистанцией
 *     шанс падает; accuracy 0 — всегда 0; эталонный меткий стрелок в
 *     упор — 100 (гарантированное попадание для игрового теста);
 *   - objects_shot_damage: базовый урон минус Броня цели, минимум 1
 *     при base_damage > 0, base_damage <= 0 — урона нет;
 *   - игровой цикл: ЛКМ в режиме стрельбы (N) по ячейке с живым юнитом
 *     противника производит выстрел — списываются шаги, стрелок
 *     поворачивается к цели, снаряд летит (тайл прототипа), при
 *     попадании цель теряет здоровье; здоровье обнулилось — юнит
 *     рисуется трупом (dir = OBJ_DIR_CORPSE); по трупу выстрел не
 *     производится; на цели дальше дальности или в нераскрытой ячейке
 *     выстрела нет; при нехватке шагов выстрела нет; промах урона не
 *     наносит.
 *
 * Сборка (из корня репозитория):
 *   cc -std=c99 -O2 -Wall -I<SDL2 inc> -Isrc \
 *      tests/test_game_shot.c src/nav.c src/inventory.c src/inventory_ui.c \
 *      src/objects.c src/map.c src/font.c src/ui.c src/readconfig.c \
 *      src/utf8_win1251.c -o build/test_game_shot -l:libSDL2-2.0.so.0 -lm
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

/* --- трюк: открыть static-определения game.c в этот TU --- */
#define static
#include "portable_posix.c" /* здесь же stb_image.h: stbi_load/stbi_image_free */
#include "game.c"           /* g_shots, g_steps, g_shoot_mode, g_fog...  */
#undef static

#define TEST_MAP_PATH "/tmp/lrebel_shottest2.map"

/* ------------------------------------------------------------- помощники */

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

static void click_left(int x, int y)
{
    push_mouse_motion(x, y);
    push_mouse_button(SDL_BUTTON_LEFT, 1, x, y);
    push_mouse_button(SDL_BUTTON_LEFT, 0, x, y);
    frame();
}

/* экран 1024x768: тайл 24px, камера на юните игрока (30.5, 30.5) */
const float tpx = 24.0f;
#define CELL_CX(cx) ((int)(((cx) + 0.5f - g_cam.x) * tpx) + 512)
#define CELL_CY(cy) ((int)(((cy) + 0.5f - g_cam.y) * tpx) + 384)

/* Число выстрелов в полете. */
static int shots_active(void)
{
    int n = 0;
    for (int i = 0; i < GAME_SHOTS_MAX; i++)
        if (g_shots[i].used)
            n++;
    return n;
}

/* Прокрутить кадры, пока все выстрелы не долетят (не больше limit). */
static void wait_shots_done(int limit)
{
    for (int k = 0; k < limit && shots_active() > 0; k++)
        frame();
    assert(shots_active() == 0);
}

/* Раскрыть ячейку (cx, cy) в тумане войны игрока. */
static void reveal_cell(int cx, int cy)
{
    g_fog[GAME_SIDE_PLAYER][cy * g_map.w + cx] = 1;
}

int main(void)
{
    SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);

    /* --- тестовая карта 64x64. Порядок объектов: [0] юнит игрока
     *     (30,30), [1] юнит компьютера (31,30 — рядом), [2] юнит
     *     компьютера (45,30 — за пределами видимости, 15 шагов),
     *     [3] юнит компьютера (63,30 — 33 шага, дальше дальности 32). --- */
    game_map tm;
    assert(map_init(&tm, 64, 64) == 0);
    for (int i = 0; i < 64 * 64; i++)
        tm.layers[0][i] = (unsigned short)MAP_TILE_ID(MAP_SURFACE_ROW, 1);
    assert(map_object_add(&tm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_SPETSNAZ,
                          30.0f, 30.0f, 0) == 0);
    assert(map_object_add(&tm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_REBELS,
                          31.0f, 30.0f, 0) == 1);
    assert(map_object_add(&tm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_REBELS,
                          45.0f, 30.0f, 0) == 2);
    assert(map_object_add(&tm, OBJ_TYPE_CHAR_FIRST + CHAR_FACTION_REBELS,
                          63.0f, 30.0f, 0) == 3);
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

    printf("== 1. прототипы выстрелов {shotN} в config/objects.cfg ==\n");
    {
        assert(objects_shot_count() == 10);
        assert(objects_shot(-1) == NULL);
        assert(objects_shot(10) == NULL);
        /* ряд тайла летящих выстрелов — 23 img/gtiles.png */
        for (int i = 0; i < 10; i++) {
            const shot_desc *sd = objects_shot(i);
            assert(sd);
            assert(sd->tile_row == 23);
            assert(sd->flight_speed > 0.0f);
        }
        /* пуля у пистолетов, винтовок и пулемета (0..6) */
        for (int i = 0; i <= 6; i++)
            assert(objects_shot(i)->tile_col == 1);
        /* плазмомет — шар плазмы, ракетница — ракета, огнемет — огонь */
        assert(objects_shot(7)->tile_col == 2);
        assert(objects_shot(8)->tile_col == 3);
        assert(objects_shot(9)->tile_col == 4);
        /* дальность: 32 шага у всего, кроме огнемета — 14 */
        for (int i = 0; i <= 8; i++)
            assert(objects_shot(i)->range_steps == 32);
        assert(objects_shot(9)->range_steps == 14);
        /* базовый урон прототипов — по балансу оружия */
        int dmg[10] = { 8, 10, 12, 9, 14, 35, 18, 30, 60, 25 };
        for (int i = 0; i < 10; i++)
            assert(objects_shot(i)->damage == dmg[i]);
        /* привязка shot=N: каждый вид оружия — свой элемент массива */
        for (int i = 0; i < 10; i++)
            assert(objects_desc(i)->shot_index == i);
        /* не-оружие выстрела не имеет */
        assert(objects_desc(10)->cls == OBJ_CLASS_AMMO);
        assert(objects_desc(10)->shot_index == -1);
        /* тайлы выстрелов физически нарисованы в атласе (не пустые) */
        {
            int iw, ih, nc;
            unsigned char *data =
                stbi_load("img/gtiles.png", &iw, &ih, &nc, 0);
            assert(data);
            assert(iw == 1024 && ih == 1024);
            for (int i = 0; i < 10; i++) {
                const shot_desc *sd = objects_shot(i);
                int bx = (sd->tile_col - 1) * MAP_TILE_PX;
                int by = (sd->tile_row - 1) * MAP_TILE_PX;
                int colored = 0;
                for (int y = 0; y < MAP_TILE_PX && !colored; y++)
                    for (int x = 0; x < MAP_TILE_PX; x++) {
                        const unsigned char *p =
                            data + ((by + y) * iw + bx + x) * nc;
                        if (p[0] > 40 || p[1] > 40 || p[2] > 40) {
                            colored = 1;
                            break;
                        }
                    }
                assert(colored); /* тайл выстрела нарисован */
            }
            stbi_image_free(data);
        }
    }

    printf("== 2. objects_shot_hit_chance: Меткость, Мораль, режим ==\n");
    {
        map_char_stats st;
        memset(&st, 0, sizeof(st));

        assert(objects_shot_hit_chance(NULL, 0, 1, 32) == 0);
        st.accuracy = 0; st.morale = 50;
        assert(objects_shot_hit_chance(&st, 0, 1, 32) == 0); /* слепой    */

        /* эталонный меткий стрелок в упор — гарантированное попадание */
        st.accuracy = 100; st.morale = 100;
        assert(objects_shot_hit_chance(&st, 0, 1, 32) == 100);
        assert(objects_shot_hit_chance(&st, 1, 1, 32) == 100);

        /* низкая Мораль снижает шанс (Меткость 50, в упор) */
        st.accuracy = 50;
        st.morale = 50;
        int c_mid = objects_shot_hit_chance(&st, 0, 1, 32);   /* ~49      */
        st.morale = 0;
        int c_low = objects_shot_hit_chance(&st, 0, 1, 32);   /* ~37      */
        st.morale = 100;
        int c_hi = objects_shot_hit_chance(&st, 0, 1, 32);
        assert(c_low < c_mid && c_mid < c_hi);

        /* прицельный выстрел точнее навскидку */
        st.morale = 50;
        int c_snap = objects_shot_hit_chance(&st, 0, 8, 32);
        int c_aim = objects_shot_hit_chance(&st, 1, 8, 32);
        assert(c_aim > c_snap);

        /* с дистанцией шанс падает: в упор больше, чем на пределе */
        int c_near = objects_shot_hit_chance(&st, 0, 1, 32);
        int c_far = objects_shot_hit_chance(&st, 0, 32, 32);
        assert(c_near > c_far);
        assert(c_far == 25);          /* 50 * 0.5 на предельной дальности */
    }

    printf("== 3. objects_shot_damage: урон минус Броня ==\n");
    {
        assert(objects_shot_damage(8, 0) == 8);
        assert(objects_shot_damage(8, 3) == 5);
        assert(objects_shot_damage(60, 10) == 50);
        assert(objects_shot_damage(8, 100) == 1);  /* Броня не гасит всё  */
        assert(objects_shot_damage(25, 25) == 1);
        assert(objects_shot_damage(0, 0) == 0);
        assert(objects_shot_damage(-5, 0) == 0);
    }

    printf("== 4. игровой цикл: выстрел по противнику ==\n");
    {
        /* выбор юнита игрока, детерминированные параметры */
        click_left(CELL_CX(30), CELL_CY(30));
        assert(g_selected == 0);
        g_map.objects[0].stats.speed = 50;
        g_map.objects[0].stats.morale = 100;   /* шанс попадания 100      */
        g_map.objects[0].stats.accuracy = 100;
        /* цели без Брони (по умолчанию она случайна) и с запасом
         * здоровья, чтобы урон не обрезался нулем */
        for (int i = 1; i <= 3; i++) {
            g_map.objects[i].stats.armor = 0;
            g_map.objects[i].stats.health = 40;
            g_map.objects[i].max_health = 40;
        }
        /* цель [1]: здоровье 20, Броня 0 (без брони — чистый урон 8) */
        g_map.objects[1].stats.health = 20;
        g_map.objects[1].max_health = 20;
        g_map.objects[1].stats.armor = 0;
        /* выдаем пистолет (прототип выстрела {shot1}) и назначаем
         * основным */
        inventory *pinv = map_object_inventory(&g_map, 0);
        assert(pinv);
        assert(inventory_add_item(pinv, objects_desc(0), NULL) == 0);
        pinv->selected_weapon = &pinv->items_arr[0];

        /* режим стрельбы навскидку */
        push_key('n', SDL_SCANCODE_N);
        frame();
        assert(g_shoot_mode == SHOOT_MODE_SNAP);

        int steps0 = g_steps[g_selected];
        assert(steps0 > 3);

        /* ЛКМ по юниту противника в соседней ячейке (31,30): выстрел */
        click_left(CELL_CX(31), CELL_CY(30));
        assert(shots_active() == 1);
        assert(g_shots[0].used == 1);
        assert(g_shots[0].proto == 0);         /* {shot1} пистолета       */
        assert(g_shots[0].target == 1);
        assert(g_shots[0].hit == 1);           /* шанс 100 — попадание    */
        /* стрелок повернулся к цели (цель справа) */
        assert(g_map.objects[0].dir == OBJ_DIR_RIGHT);
        /* шаги списаны сразу: реальная стоимость режима навскидку */
        int cost = shoot_mode_cost(SHOOT_MODE_SNAP);
        assert(cost >= 1);
        assert(g_steps[g_selected] == steps0 - cost);

        /* выбор не изменился (клик в режиме стрельбы) */
        assert(g_selected == 0);

        /* полет: снаряд долетает, цель теряет 8 здоровья */
        wait_shots_done(200);
        assert(g_map.objects[1].stats.health == 12);
        assert(g_map.objects[1].dir != OBJ_DIR_CORPSE); /* еще жив       */

        /* второй и третий выстрелы: 12 -> 4 -> 0 (труп) */
        click_left(CELL_CX(31), CELL_CY(30));
        assert(shots_active() == 1);
        wait_shots_done(200);
        assert(g_map.objects[1].stats.health == 4);
        click_left(CELL_CX(31), CELL_CY(30));
        assert(shots_active() == 1);
        wait_shots_done(200);
        assert(g_map.objects[1].stats.health == 0);
        assert(g_map.objects[1].dir == OBJ_DIR_CORPSE); /* рисуется трупом */

        /* по трупу выстрел не производится */
        click_left(CELL_CX(31), CELL_CY(30));
        assert(shots_active() == 0);
    }

    printf("== 5. ограничения: шаги, дальность, туман войны ==\n");
    {
        /* юнит [2] в (45,30): 15 шагов, в пределах дальности пистолета,
         * но вне радиуса видимости — раскрываем ячейку вручную */
        reveal_cell(45, 30);
        assert(g_map.objects[2].stats.health > 0);

        /* нехватка шагов: 1 шаг < стоимости выстрела */
        g_steps[g_selected] = 1;
        click_left(CELL_CX(45), CELL_CY(30));
        assert(shots_active() == 0);

        /* шагов хватает: выстрел летит (промах — Меткость 0) */
        g_map.objects[0].stats.accuracy = 0;
        g_steps[g_selected] = 20;
        click_left(CELL_CX(45), CELL_CY(30));
        assert(shots_active() == 1);
        assert(g_shots[0].hit == 0);           /* шанс 0 — промах         */
        int hp_before = g_map.objects[2].stats.health;
        wait_shots_done(300);
        assert(g_map.objects[2].stats.health == hp_before); /* без урона  */

        /* дальность: юнит [3] в (63,30) — 33 шага > 32, выстрела нет
         * (ячейку раскрываем, шаги возвращаем) */
        reveal_cell(63, 30);
        g_map.objects[0].stats.accuracy = 100;
        g_steps[g_selected] = 20;
        click_left(CELL_CX(63), CELL_CY(30));
        assert(shots_active() == 0);

        /* в нераскрытой ячейке цели нет — выстрела нет */
        g_fog[GAME_SIDE_PLAYER][30 * g_map.w + 45] = 0;
        g_steps[g_selected] = 20;
        click_left(CELL_CX(45), CELL_CY(30));
        assert(shots_active() == 0);
        reveal_cell(45, 30); /* вернуть для следующих проверок           */

        /* клик по своему юниту и по пустой ячейке — без выстрела */
        g_steps[g_selected] = 20;
        click_left(CELL_CX(30), CELL_CY(30));
        assert(shots_active() == 0);
        click_left(CELL_CX(35), CELL_CY(28));
        assert(shots_active() == 0);
    }

    printf("== 6. дальность огнемета (14 шагов) ==\n");
    {
        /* меняем основное оружие на огнемет: прототип выстрела {shot10} */
        inventory *pinv = map_object_inventory(&g_map, 0);
        assert(inventory_add_item(pinv, objects_desc(9), NULL) == 0);
        pinv->selected_weapon = &pinv->items_arr[1];
        assert(selected_weapon_desc() == objects_desc(9));

        /* цель [2] в (45,30): 15 шагов — дальше 14, выстрела нет */
        g_map.objects[0].stats.accuracy = 100;
        g_steps[g_selected] = 20;
        click_left(CELL_CX(45), CELL_CY(30));
        assert(shots_active() == 0);

        /* подвигаем цель на 2 шага (32,30) — в пределах 14 шагов
         * огнемета, шанс попадания 100 (меткий стрелок почти в упор) */
        g_map.objects[2].x = 32.0f;
        g_map.objects[2].y = 30.0f;
        reveal_cell(32, 30);
        click_left(CELL_CX(32), CELL_CY(30));
        assert(shots_active() == 1);
        assert(g_shots[0].proto == 9);         /* {shot10} шар огня       */
        assert(g_shots[0].hit == 1);
        int hp_before = g_map.objects[2].stats.health;
        wait_shots_done(300);
        assert(g_map.objects[2].stats.health ==
               hp_before - objects_shot(9)->damage);
    }

    printf("== 7. прицельный режим (B) и окно описания ==\n");
    {
        /* прицельная стрельба: стоимость выше, выстрел тоже работает */
        inventory *pinv = map_object_inventory(&g_map, 0);
        pinv->selected_weapon = &pinv->items_arr[0];   /* пистолет       */
        push_key('b', SDL_SCANCODE_B);
        frame();
        assert(g_shoot_mode == SHOOT_MODE_AIMED);
        int hp_before = g_map.objects[2].stats.health;
        g_steps[g_selected] = 20;
        click_left(CELL_CX(32), CELL_CY(30));
        assert(shots_active() == 1);
        wait_shots_done(300);
        assert(g_map.objects[2].stats.health ==
               hp_before - objects_shot(0)->damage);
        /* окно описания юнита и оружия не падает */
        push_key('p', SDL_SCANCODE_P);
        frame();
        push_key('p', SDL_SCANCODE_P);
        frame();
    }

    game_shutdown();
    printf("test_game_shot: все проверки пройдены\n");
    return 0;
}
