/*
 * game.c — игровой режим: см. game.h.
 *
 * Отрисовка — через portable_posix.h (изображения, примитивы, мигающие
 * рамки), шрифт (font.h), типовые окна и кнопки (ui.h); карта (map.h),
 * описания объектов и персонажей (objects.h), поиск пути (nav.h).
 * Надписи хранятся в Windows-1251 и собираются один раз при game_init.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "portable_posix.h"
#include "utf8_win1251.h"
#include "readconfig.h"
#include "font.h"
#include "ui.h"
#include "objects.h"
#include "map.h"
#include "nav.h"
#include "inventory.h"
#include "inventory_ui.h"
#include "game.h"

#define GAME_CFG        "config/editor.cfg" /* общий реестр с редактором  */
#define MAIN_CFG        "config/main.cfg"   /* окно и скорость хода       */
#define GTILES_PATH     "img/gtiles.png"
#define HUDIMG_PATH     "img/hudimages.png" /* тайлы HUD/персонажей        */
#define MAP_DIR         "maps"

#define GAME_KEY_ESC    27  /* ASCII-код клавиши ESC                 */
#define GAME_KEY_SPACE  ' ' /* ASCII-код клавиши SPACE (SDLK_SPACE)  */

/* Пауза хода компьютера, секунд: прототип ИИ (cpu_turn_think) выполняется
 * мгновенно, ход возвращается игроку после этой задержки (чтобы смену
 * хода было видно). */
#define GAME_CPU_TURN_PAUSE 1.0f

/* --- стороны: у каждой стороны свой "туман войны" --- */
enum { GAME_SIDE_PLAYER = 0, GAME_SIDE_CPU, GAME_SIDE_COUNT };

/* --------------------------------------------------------------- состояние */

static plat_image *g_tiles = NULL;
static plat_image *g_hudimg = NULL; /* атлас img/hudimages.png             */
static game_map    g_map;
static camera      g_cam;
static char        g_map_path[256];

/* "туман войны": отдельный массив раскрытых ячеек на каждую сторону;
 * 1 — ячейка раскрыта (раскрытое не сбрасывается никогда) */
static unsigned char *g_fog[GAME_SIDE_COUNT];

static int g_units[GAME_SIDE_COUNT];   /* юниты сторон при старте карты */
static int g_turn = GAME_SIDE_PLAYER;  /* первый ход — за игроком       */

static int g_selected  = -1;           /* выбранный объект (индекс)     */
static int g_info_open = 0;            /* открыто окно описания (P)     */
static int g_quit      = 0;            /* выход из игрового режима      */

/* Индексы кнопок общего массива (используются в разных разделах файла):
 * крестик окна описания и кнопка "Завершить ход" в панели HUD. */
static int g_btn_info_close = -1;
static int g_btn_end_turn   = -1;

static unsigned g_last_ticks = 0;

/* --------------------------------------------- последовательность ходов */

/* Осталось шагов у каждого объекта карты на текущий ход: сбрасывается
 * в начале хода стороны (game_turn_begin) через objects_char_steps,
 * уменьшается на длину пройденного пути. У не-персонажей — 0. */
static int g_steps[MAP_OBJECTS_MAX];

/* Запас шагов каждого юнита на НАЧАЛО текущего хода (эталон): юнит, еще
 * не делавший ходов, имеет g_steps[i] == g_steps_turn[i]. Нужно для
 * проверки при завершении хода по SPACE: если у игрока есть такие юниты
 * — сначала окно подтверждения "Действительно завершить ход?". */
static int g_steps_turn[MAP_OBJECTS_MAX];

/* Пауза хода компьютера: после завершения хода игрока ход возвращается
 * игроку через GAME_CPU_TURN_PAUSE секунд. */
static float g_turn_timer = 0.0f;

/* ------------------------- завершение хода и конец партии ------------- */

/* Окно подтверждения завершения хода (SPACE): открывается, если у игрока
 * есть юниты, которые еще не делали ходов (запас шагов не уменьшался).
 * "Отмена" (или ESC) закрывает окно — игрок продолжает делать ход;
 * "Ок" передает ход компьютеру (end_turn_to_cpu). Пока окно открыто,
 * игра модальна: клавиши и клики мимо кнопок игнорируются. */
static int g_confirm_open       = 0;
static int g_btn_confirm_ok     = -1;
static int g_btn_confirm_cancel = -1;

/* Окно результата партии (победа/поражение): открывается перед переходом
 * инициативы хода, если у одной из сторон не осталось юнитов со здоровьем
 * больше 0. Кнопка "Ок" возвращает в главное меню (выход из игрового
 * режима — g_quit). */
static int g_gameover_open   = 0;
static int g_gameover_win    = 0; /* 1 — победа игрока, 0 — поражение */
static int g_btn_gameover_ok = -1;

/* ----------------------------------- перемещение персонажа (клавиша J) */

/* Режим перемещения выбранного персонажа: от него к ячейке под курсором
 * рисуется путь желтыми квадратиками; ЛКМ проводит персонажа по пути. */
static int g_move_mode = 0;

/* --------------------------------- режимы стрельбы (клавиши N и B) --- */

/* Режим стрельбы выбранного персонажа: 0 — нет, 1 — стрельба навскидку
 * (клавиша N), 2 — прицельная стрельба (клавиша B). Режимы
 * взаимоисключимы: включение стрельбы выключает режим перемещения
 * (и наоборот); курсор на карте меняется на красный прицел
 * ({target_marker} img/windows.png, ui_marker_draw UI_MARKER_TARGET).
 * Стоимость выстрела для конкретного персонажа — objects_action_steps
 * (Скорость уменьшает, низкая Мораль увеличивает) от базовой стоимости
 * оружия (steps_quick_shot/steps_aimed_shot config/objects.cfg).
 * Сам выстрел (выбор цели, попадание) — следующий этап; пока режим
 * включает прицел и показывает стоимость. */
enum {
    SHOOT_MODE_NONE = 0,
    SHOOT_MODE_SNAP,   /* выстрел навскидку (N)      */
    SHOOT_MODE_AIMED   /* прицельная стрельба (B)    */
};
static int g_shoot_mode = SHOOT_MODE_NONE;

/* -------------------------------------- летящие выстрелы (N/B) ------- */

/* Выстрел в полете: генерируется по ЛКМ в режиме стрельбы по живому
 * юниту противника (шагов стрелка хватает, цель не труп, цель в
 * раскрытой из тумана войны ячейке, дистанция не больше дальности
 * выстрела). Попадание решается при старте по шансу objects_shot_
 * hit_chance (Меткость стрелка с поправкой низкой Морали, множитель
 * прицельного режима и падение с дистанцией); при промахе снаряд
 * летит мимо цели со случайным смещением, при попадании — в цель, и
 * по прибытию наносит урон objects_shot_damage (базовый урон прото-
 * типа выстрела минус Броня цели). Здоровье цели обнулилось — юнит
 * рисуется трупом (dir = OBJ_DIR_CORPSE, тайл трупа строки фракции).
 * Тайл летящего снаряда берется из прототипа выстрела ({shotN} в
 * config/objects.cfg: ряд/колонка в img/gtiles.png, дальность, урон,
 * скорость полета) и поворачивается по вектору полета. */
#define GAME_SHOTS_MAX 8

typedef struct game_shot {
    int   used;    /* слот занят                                          */
    int   proto;   /* индекс прототипа выстрела (objects_shot)            */
    int   target;  /* индекс объекта-цели                                 */
    float x, y;    /* текущая позиция центра снаряда, клетки карты        */
    float dx, dy;  /* единичный вектор полета                             */
    float angle;   /* угол полета для поворота тайла, градусов            */
    float dist;    /* длина полета, клеток                                */
    float traveled;/* пройдено клеток                                     */
    float speed;   /* скорость полета, клеток/сек (из прототипа)          */
    int   hit;     /* 1 — попадание (решено при старте полета)            */
} game_shot;

static game_shot g_shots[GAME_SHOTS_MAX];

/* Путь под курсором мыши (пересчитывается при смене ячейки курсора):
 * длина не больше остатка шагов выбранного персонажа. */
static nav_path g_hover_path;
static int g_hover_computed = 0;      /* путь посчитан для (g_hover_cx,cy) */
static int g_hover_cx, g_hover_cy;    /* ячейка курсора для g_hover_path   */

/* Перемещение по пути (анимация): персонаж идет от ячейки к ячейке с
 * задержкой g_move_delay (config/main.cfg, секция {main}, move_delay).
 * После завершения остаток шагов уменьшается на длину пути. */
static int   g_move_active = 0;       /* персонаж идет по пути             */
static int   g_move_unit   = -1;      /* индекс идущего объекта            */
static nav_path g_move_path;          /* путь, по которому идет            */
static int   g_move_next   = 0;       /* индекс следующего шага пути       */
static float g_move_timer  = 0.0f;    /* время с начала текущего шага, сек */
static float g_move_from_x, g_move_from_y; /* ячейка начала текущего шага  */
static float g_move_delay  = 0.15f;   /* задержка шага, сек (config)       */

/* --- строки интерфейса (Windows-1251) --- */
static char g_txt_turn_player[32];  /* "игрок"                             */
static char g_txt_turn_cpu[32];     /* "компьютер"                         */
static char g_fmt_turn[64];         /* "Ход: %s"                           */
static char g_fmt_units[96];        /* "Юниты: игрок %d | компьютер %d"    */
static char g_fmt_selected[128];    /* "Выбран: %s"                        */
static char g_txt_hint[160];        /* подсказка управления                */
static char g_fmt_ctrl[64];         /* "Управление: %s"                    */
static char g_fmt_vis[80];          /* "Дальность видимости: %d"           */
static char g_fmt_damage[64];       /* "Повреждение: %d"                   */
static char g_fmt_range[64];        /* "Дальность: %d шагов"               */
static char g_fmt_reload[96];       /* "Перезарядка (в ходах): %d"         */
static char g_fmt_mag[64];          /* "Магазин: %d"                       */
static char g_fmt_count[64];        /* "В наборе: %d из %d"                */
static char g_fmt_weight[64];       /* "Вес: %.1f кг"                      */
static char g_fmt_health[64];       /* "Здоровье: %d/%d"                   */
static char g_fmt_speed[64];        /* "Скорость: %d"                      */
static char g_fmt_endurance[80];    /* "Выносливость: %d"                  */
static char g_fmt_accuracy[64];     /* "Меткость: %d"                      */
static char g_fmt_morale[64];       /* "Мораль: %d"                        */
static char g_fmt_armor[64];        /* "Броня: %d"                         */
static char g_fmt_steps[64];        /* "Шагов за ход: %d"                  */
static char g_fmt_commander[64];    /* "Командир: %s"                      */
static char g_txt_yes[16], g_txt_no[16]; /* "да"/"нет"                     */
static char g_txt_class[OBJ_CLASS_COUNT][32]; /* "Тип: оружие" и т.п.     */
static char g_txt_btn_close[16];    /* глиф-крестик окна описания          */
static char g_txt_btn_end_turn[32]; /* надпись кнопки "Завершить ход"      */
static char g_fmt_steps_left[80];   /* "Осталось шагов: %d"                */
static char g_fmt_mode_move[48];    /* "Режим: перемещение"                */
static char g_fmt_mode_snap[64];    /* "Режим: навскидку (%d шагов)"       */
static char g_fmt_mode_aim[64];     /* "Режим: прицельно (%d шагов)"       */
static char g_fmt_snap_cost[64];    /* "Навскидку: %d шагов"               */
static char g_fmt_aim_cost[64];     /* "Прицельно: %d шагов"               */
static char g_fmt_reload_steps[64]; /* "Перезарядка: %d шагов"             */
static char g_txt_confirm[48];      /* "Действительно завершить ход?"      */
static char g_txt_btn_ok[16];       /* надпись кнопки "Ок"                 */
static char g_txt_btn_cancel[16];   /* надпись кнопки "Отмена"             */
static char g_txt_win[48];          /* "Победа! Все противники уничтожены" */
static char g_txt_lose[48];         /* "Поражение. Повстанцы победили"     */

static void init_strings(void)
{
    utf8_to_win1251("игрок", g_txt_turn_player, sizeof(g_txt_turn_player));
    utf8_to_win1251("компьютер", g_txt_turn_cpu, sizeof(g_txt_turn_cpu));
    utf8_to_win1251("Ход: %s", g_fmt_turn, sizeof(g_fmt_turn));
    utf8_to_win1251("Юниты: игрок %d | компьютер %d",
                    g_fmt_units, sizeof(g_fmt_units));
    utf8_to_win1251("Выбран: %s", g_fmt_selected, sizeof(g_fmt_selected));
    utf8_to_win1251("WASD камера | ЛКМ выбор | J ходьба | N/B стрельба "
                    "| I инвентарь | P описание | SPACE конец хода | ESC меню",
                    g_txt_hint, sizeof(g_txt_hint));
    utf8_to_win1251("Управление: %s", g_fmt_ctrl, sizeof(g_fmt_ctrl));
    utf8_to_win1251("Дальность видимости: %d", g_fmt_vis, sizeof(g_fmt_vis));
    utf8_to_win1251("Повреждение: %d", g_fmt_damage, sizeof(g_fmt_damage));
    utf8_to_win1251("Дальность: %d шагов", g_fmt_range, sizeof(g_fmt_range));
    utf8_to_win1251("Перезарядка (в ходах): %d",
                    g_fmt_reload, sizeof(g_fmt_reload));
    utf8_to_win1251("Магазин: %d", g_fmt_mag, sizeof(g_fmt_mag));
    utf8_to_win1251("В наборе: %d из %d", g_fmt_count, sizeof(g_fmt_count));
    utf8_to_win1251("Вес: %.1f кг", g_fmt_weight, sizeof(g_fmt_weight));
    utf8_to_win1251("Здоровье: %d/%d", g_fmt_health, sizeof(g_fmt_health));
    utf8_to_win1251("Скорость: %d", g_fmt_speed, sizeof(g_fmt_speed));
    utf8_to_win1251("Выносливость: %d", g_fmt_endurance,
                    sizeof(g_fmt_endurance));
    utf8_to_win1251("Меткость: %d", g_fmt_accuracy, sizeof(g_fmt_accuracy));
    utf8_to_win1251("Мораль: %d", g_fmt_morale, sizeof(g_fmt_morale));
    utf8_to_win1251("Броня: %d", g_fmt_armor, sizeof(g_fmt_armor));
    utf8_to_win1251("Шагов за ход: %d", g_fmt_steps, sizeof(g_fmt_steps));
    utf8_to_win1251("Осталось шагов: %d", g_fmt_steps_left,
                    sizeof(g_fmt_steps_left));
    utf8_to_win1251("Режим: перемещение", g_fmt_mode_move,
                    sizeof(g_fmt_mode_move));
    utf8_to_win1251("Режим: навскидку (%d шагов)", g_fmt_mode_snap,
                    sizeof(g_fmt_mode_snap));
    utf8_to_win1251("Режим: прицельно (%d шагов)", g_fmt_mode_aim,
                    sizeof(g_fmt_mode_aim));
    utf8_to_win1251("Навскидку: %d шагов", g_fmt_snap_cost,
                    sizeof(g_fmt_snap_cost));
    utf8_to_win1251("Прицельно: %d шагов", g_fmt_aim_cost,
                    sizeof(g_fmt_aim_cost));
    utf8_to_win1251("Перезарядка: %d шагов", g_fmt_reload_steps,
                    sizeof(g_fmt_reload_steps));
    utf8_to_win1251("Командир: %s", g_fmt_commander, sizeof(g_fmt_commander));
    utf8_to_win1251("да", g_txt_yes, sizeof(g_txt_yes));
    utf8_to_win1251("нет", g_txt_no, sizeof(g_txt_no));
    utf8_to_win1251("Тип: оружие", g_txt_class[OBJ_CLASS_WEAPON],
                    sizeof(g_txt_class[0]));
    utf8_to_win1251("Тип: боеприпас", g_txt_class[OBJ_CLASS_AMMO],
                    sizeof(g_txt_class[0]));
    utf8_to_win1251("Тип: аптечка", g_txt_class[OBJ_CLASS_MEDKIT],
                    sizeof(g_txt_class[0]));
    utf8_to_win1251("Тип: поверап", g_txt_class[OBJ_CLASS_POWERUP],
                    sizeof(g_txt_class[0]));
    utf8_to_win1251("X", g_txt_btn_close, sizeof(g_txt_btn_close));
    utf8_to_win1251("Завершить ход", g_txt_btn_end_turn,
                    sizeof(g_txt_btn_end_turn));
    utf8_to_win1251("Действительно завершить ход?", g_txt_confirm,
                    sizeof(g_txt_confirm));
    utf8_to_win1251("Ок", g_txt_btn_ok, sizeof(g_txt_btn_ok));
    utf8_to_win1251("Отмена", g_txt_btn_cancel, sizeof(g_txt_btn_cancel));
    utf8_to_win1251("Победа! Все противники уничтожены", g_txt_win,
                    sizeof(g_txt_win));
    utf8_to_win1251("Поражение. Повстанцы победили", g_txt_lose,
                    sizeof(g_txt_lose));
}

/* ------------------------------------------------------------ юниты/стороны */

static int is_unit_type(int type)
{
    return type >= OBJ_TYPE_CHAR_FIRST &&
           type < OBJ_TYPE_CHAR_FIRST + OBJ_TYPE_CHAR_COUNT;
}

/* Сторона юнита: по флагу player типа персонажа (config/editor.cfg).
 * Юниты на карте пока не связаны с конкретными описаниями {characterN}
 * (поле is_player в character_desc), поэтому «управляется игроком»
 * определяется флагом player типа персонажа; при связывании юнитов
 * с описаниями сюда добавится чтение objects_character(...)->is_player. */
static int unit_side(int type)
{
    return map_char_types[type].player ? GAME_SIDE_PLAYER : GAME_SIDE_CPU;
}

/* Дальность видимости юнита. Юниты на карте пока не связаны с конкретными
 * персонажами {characterN} из config/objects.cfg, поэтому у всех юнитов
 * дефолтная дальность (12); при связывании значение будет браться из
 * objects_character(...)->vis_range. */
static int unit_vis_range(void)
{
    return CHAR_DEFAULT_VIS_RANGE;
}

/* ------------------------------------------------------- "туман войны" */

/* Рейтингрейсинг "тумана войны": из центра ячейки юнита во все стороны
 * выходят лучи; каждый шаг луча раскрывает ячейку, в которой луч находится.
 * Если по трассировке луча встречается блок запрета передвижения
 * (m->blocks), то сама ячейка блока раскрывается (ее видно), но луч
 * дальше не идет — раскрытие тумана за блоком не распространяется.
 * Флаги раскрытых ячеек никогда не сбрасываются. */
#define FOG_RAY_COUNT 720   /* лучей по кругу из юнита               */
#define FOG_RAY_STEP  0.35f /* шаг трассировки, элементов карты      */

static void fog_reveal(unsigned char *fog, const game_map *m,
                       float ux, float uy, int radius)
{
    if (!fog || !m || m->w < 1 || m->h < 1 || radius <= 0)
        return;
    float fx = ux + 0.5f;   /* центр ячейки юнита */
    float fy = uy + 0.5f;
    float max_dist = (float)radius;
    for (int a = 0; a < FOG_RAY_COUNT; a++) {
        float ang = (float)a * (2.0f * 3.14159265f / (float)FOG_RAY_COUNT);
        float dx = cosf(ang) * FOG_RAY_STEP;
        float dy = sinf(ang) * FOG_RAY_STEP;
        float x = fx, y = fy;
        float dist = 0.0f;
        while (dist <= max_dist) {
            int cx = (int)floorf(x), cy = (int)floorf(y);
            if (cx < 0 || cy < 0 || cx >= m->w || cy >= m->h)
                break;                    /* луч вышел за пределы карты */
            int cell = cy * m->w + cx;
            fog[cell] = 1;
            if (m->blocks[cell])
                break;                    /* блок запрета — луч остановлен */
            x += dx;
            y += dy;
            dist += FOG_RAY_STEP;
        }
    }
}

/* Начало хода стороны: раскрытие тумана войны вокруг всех юнитов стороны
 * и сброс их запаса шагов на число шагов, вычисленное для каждого
 * персонажа из его параметров и веса снаряжения (objects_char_steps,
 * механика Rebel Star DOS). Вызывается при старте карты для обеих сторон
 * и в начале каждого нового хода игрока или компьютера. */
static void game_turn_begin(int side)
{
    for (int i = 0; i < g_map.object_count; i++) {
        const map_object *o = &g_map.objects[i];
        if (!is_unit_type(o->type) || unit_side(o->type) != side)
            continue;
        fog_reveal(g_fog[side], &g_map, o->x, o->y, unit_vis_range());
        /* сброс шагов на начало хода; вес — из инвентаря персонажа */
        inventory *inv = map_object_inventory(&g_map, i);
        g_steps[i] = objects_char_steps(&o->stats,
                                        inventory_weight_kg(inv));
        g_steps_turn[i] = g_steps[i]; /* юнит еще не делал ходов в ходу */
    }
    if (side == GAME_SIDE_PLAYER) {
        /* новый ход игрока: режимы перемещения и стрельбы сброшены,
         * путь под курсором устарел (пересчитается после включения
         * режима клавишей J) */
        g_move_mode = 0;
        g_shoot_mode = SHOOT_MODE_NONE;
        g_hover_computed = 0;
        g_hover_path.step_count = 0;
    }
}

/* -------------------------------- завершение хода и конец партии ------ */

static void hud_add_end_turn_button(void); /* кнопка HUD (раздел HUD)     */
static void end_turn_to_cpu(void);         /* передача хода компьютеру    */
static void cb_gameover_ok(void);          /* кнопка "Ок" окна результата */
static void move_mode_off(void);           /* выключение режима J         */
static void shoot_mode_off(void);          /* выключение режимов N/B      */

/* Живые юниты стороны (здоровье больше 0; трупы не считаются). Использу-
 * ется для проверки окончания партии перед переходом инициативы хода. */
static int side_alive(int side)
{
    for (int i = 0; i < g_map.object_count; i++) {
        const map_object *o = &g_map.objects[i];
        if (is_unit_type(o->type) && unit_side(o->type) == side &&
            o->stats.health > 0)
            return 1;
    }
    return 0;
}

/* Есть ли у игрока юниты, которые еще не делали ходов в текущем ходу
 * (запас шагов остался равным запасу на начало хода; трупы не
 * учитываются). Используется при завершении хода по SPACE. */
static int player_has_unmoved_units(void)
{
    for (int i = 0; i < g_map.object_count; i++) {
        const map_object *o = &g_map.objects[i];
        if (!is_unit_type(o->type) || unit_side(o->type) != GAME_SIDE_PLAYER)
            continue;
        if (o->stats.health <= 0)
            continue;
        if (g_steps[i] == g_steps_turn[i])
            return 1;
    }
    return 0;
}

/* Открыто ли модальное окно (подтверждение завершения хода или результат
 * партии): пока оно открыто, игра "заморожена" — клавиатура, мышь, камера
 * и смена хода не работают. */
static int dialog_open(void)
{
    return g_confirm_open || g_gameover_open;
}

/* Ход компьютера: "обдумывание" ходов и выполнение шагов юнитов,
 * управляемых CPU. Пока — прототип: ничего не делает, и после паузы
 * ход возвращается игроку. В дальнейшем сюда впишется логика ИИ
 * (выбор действий, перемещения и атаки юнитов компьютера). */
static void cpu_turn_think(void)
{
    /* TODO: логика выполнения ходов юнитов компьютера */
}

/* Геометрия окна подтверждения завершения хода: центр экрана, 2/5 ширины
 * и 1/5 высоты экрана. Общая для confirm_open (кнопки) и отрисовки. */
static void confirm_rect(int *wx, int *wy, int *ww, int *wh)
{
    int sw = plat_screen_width();
    int sh = plat_screen_height();
    *ww = sw * 2 / 5;
    *wh = sh / 5;
    *wx = (sw - *ww) / 2;
    *wy = (sh - *wh) / 2;
}

/* Геометрия окна результата партии: центр экрана, половина ширины и
 * четверть высоты экрана. */
static void gameover_rect(int *wx, int *wy, int *ww, int *wh)
{
    int sw = plat_screen_width();
    int sh = plat_screen_height();
    *ww = sw / 2;
    *wh = sh / 4;
    *wx = (sw - *ww) / 2;
    *wy = (sh - *wh) / 2;
}

/* Закрытие окна подтверждения без завершения хода ("Отмена", ESC):
 * игрок продолжает делать ход; кнопка HUD восстанавливается (общий
 * массив кнопок был очищен при открытии окна). */
static void confirm_close(void)
{
    g_confirm_open = 0;
    g_btn_confirm_ok = -1;
    g_btn_confirm_cancel = -1;
    ui_buttons_clear();
    hud_add_end_turn_button();
}

static void cb_confirm_cancel(void)
{
    confirm_close();
}

/* "Ок": ход завершается и передается компьютеру; кнопка HUD
 * восстанавливается — она видна и в ход компьютера, как и раньше. */
static void cb_confirm_ok(void)
{
    g_confirm_open = 0;
    g_btn_confirm_ok = -1;
    g_btn_confirm_cancel = -1;
    ui_buttons_clear();
    hud_add_end_turn_button();
    end_turn_to_cpu();
}

/* Открытие окна подтверждения: модально — в общем массиве остаются
 * только кнопки этого окна ("Ок" и "Отмена"); кнопка HUD убирается
 * (SPACE не работает при открытых окнах описания/инвентаря, поэтому
 * больше ничего восстанавливать не нужно). */
static void confirm_open(void)
{
    g_confirm_open = 1;
    ui_buttons_clear();
    g_btn_end_turn = -1;

    int wx, wy, ww, wh;
    confirm_rect(&wx, &wy, &ww, &wh);
    int bw = ww * 2 / 5;         /* ширина кнопки                        */
    int bh = wh / 4;             /* высота кнопки                        */
    int gap = ww / 10;           /* промежуток между кнопками            */
    int by = wy + wh - bh - bh / 2;
    int x0 = wx + (ww - (bw * 2 + gap)) / 2;
    g_btn_confirm_ok = ui_button_add(x0, by, bw, bh, g_txt_btn_ok,
                                     cb_confirm_ok);
    g_btn_confirm_cancel = ui_button_add(x0 + bw + gap, by, bw, bh,
                                         g_txt_btn_cancel,
                                         cb_confirm_cancel);
}

/* Кнопка "Ок" окна результата партии: выход в главное меню — game_run
 * завершается, и управление возвращается главному циклу (main.c). */
static void cb_gameover_ok(void)
{
    g_quit = 1;
}

/* Окно результата партии: победа (win != 0) или поражение (win == 0).
 * Партия завершена: в общем массиве остается только кнопка "Ок". */
static void game_over_show(int win)
{
    g_gameover_open = 1;
    g_gameover_win = win ? 1 : 0;
    move_mode_off();
    shoot_mode_off();
    ui_buttons_clear();
    g_btn_end_turn = -1;
    g_btn_confirm_ok = -1;
    g_btn_confirm_cancel = -1;

    int wx, wy, ww, wh;
    gameover_rect(&wx, &wy, &ww, &wh);
    int bw = ww * 2 / 5;
    int bh = wh / 4;
    g_btn_gameover_ok = ui_button_add(wx + (ww - bw) / 2,
                                      wy + wh - bh - bh / 2, bw, bh,
                                      g_txt_btn_ok, cb_gameover_ok);
}

/* Завершение хода игрока и передача инициативы компьютеру (кнопка
 * "Завершить ход", SPACE без неходивших юнитов, "Ок" в окне
 * подтверждения). Перед переходом инициативы проверяется окончание
 * партии: если у одной из сторон не осталось живых юнитов, партия
 * завершается окном победы/поражения (ход при этом не передается). */
static void end_turn_to_cpu(void)
{
    if (g_turn != GAME_SIDE_PLAYER || g_move_active || dialog_open())
        return;          /* завершить ход можно только в свой ход,
                          * когда персонаж не идет по пути и не открыто
                          * модальное окно */
    g_move_mode = 0;     /* режимы завершившего ход игрока */
    g_shoot_mode = SHOOT_MODE_NONE;
    g_hover_computed = 0;
    g_hover_path.step_count = 0;

    /* проверка окончания партии ПЕРЕД переходом инициативы хода */
    if (!side_alive(GAME_SIDE_PLAYER)) {
        game_over_show(0);       /* у игрока только трупы: повстанцы    */
        return;                  /* победили, игрок проиграл            */
    }
    if (!side_alive(GAME_SIDE_CPU)) {
        game_over_show(1);       /* живых юнитов CPU не осталось:       */
        return;                  /* игрок победил                       */
    }

    g_turn = GAME_SIDE_CPU;
    g_turn_timer = GAME_CPU_TURN_PAUSE;
    game_turn_begin(GAME_SIDE_CPU);
}

/* Кнопка "Завершить ход" в панели HUD (см. hud_add_end_turn_button). */
static void cb_end_turn(void)
{
    end_turn_to_cpu();
}

/* Подсчет юнитов сторон: победа в дальнейшем присваивается стороне,
 * обнулившей количество юнитов оппонента (поэтому считаем раздельно). */
static void game_count_units(void)
{
    g_units[GAME_SIDE_PLAYER] = 0;
    g_units[GAME_SIDE_CPU] = 0;
    for (int i = 0; i < g_map.object_count; i++) {
        const map_object *o = &g_map.objects[i];
        if (is_unit_type(o->type))
            g_units[unit_side(o->type)]++;
    }
}

/* ------------------------------------------------------------- HUD */

/* Высота панели HUD — 20% высоты экрана. */
static int hud_height(void)
{
    return plat_screen_height() / 5;
}

/* (Пере)создание кнопки "Завершить ход" в правом нижнем углу панели
 * HUD (скин {hud_button} из config/windows.cfg): по нажатию ход игрока
 * завершается и переходит компьютеру (cb_end_turn). Кнопка
 * пересоздается после каждого ui_buttons_clear, потому что окно
 * описания очищает общий массив кнопок. */
static void hud_add_end_turn_button(void)
{
    int sw = plat_screen_width();
    int sh = plat_screen_height();
    int hh = hud_height();
    int bw = sw / 4;             /* ширина: четверть экрана               */
    int bh = hh * 3 / 8;         /* высота: 3/8 высоты панели             */
    int bx = sw - bw - hh / 8;   /* отступ от правого края                */
    int by = sh - bh - hh / 16;  /* у нижнего края панели HUD             */
    g_btn_end_turn = ui_button_add(bx, by, bw, bh, g_txt_btn_end_turn,
                                   cb_end_turn);
    if (g_btn_end_turn >= 0)
        ui_button_set_skin(g_btn_end_turn, UI_SKIN_HUD);
}

/* ------------------------------------------------- окно описания объекта */

static void info_close(void)
{
    g_info_open = 0;
    ui_buttons_clear();
    g_btn_info_close = -1;
    hud_add_end_turn_button(); /* кнопка HUD восстанавливается после
                                * очистки общего массива кнопок */
}

static void cb_info_close(void)
{
    info_close(); /* крестик-кнопка в правом верхнем углу окна */
}

static void info_open(void)
{
    g_info_open = 1;
    ui_buttons_clear();
    g_btn_end_turn = -1;

    /* крестик-кнопка закрытия в правом верхнем углу окна описания */
    int sw = plat_screen_width();
    int csz = 44;                     /* размер кнопки, пикселей */
    int wx = sw / 2;
    int ww = sw - wx;
    g_btn_info_close = ui_button_add(wx + ww - csz - 12, 12, csz, csz, "",
                                     cb_info_close);
    if (g_btn_info_close >= 0)
        ui_button_set_glyph(g_btn_info_close, g_txt_btn_close);

    hud_add_end_turn_button(); /* кнопка HUD пересоздана после очистки */
}

/* ------------------------------------------------------------- выбор мышью */

/* Выбор объекта в ячейке под курсором; выбирается только то, что раскрыто
 * из тумана войны игрока. Клик по пустой или не раскрытой ячейке снимает
 * выбор. Персонаж имеет приоритет над подбираемыми предметами: если в
 * ячейке и персонаж, и предметы (персонаж встал на предмет), выбирается
 * персонаж — он "перекрывает" предметы и на карте рисуется последним. */
static void game_select_at(int mx, int my)
{
    float wx, wy;
    map_screen_to_world(&g_cam, mx, my, &wx, &wy);
    int cx = (int)floorf(wx), cy = (int)floorf(wy);
    g_selected = -1;
    if (cx < 0 || cy < 0 || cx >= g_map.w || cy >= g_map.h)
        return;
    if (!g_fog[GAME_SIDE_PLAYER][cy * g_map.w + cx])
        return;                  /* в тумане войны ничего не выбирается */
    int item = -1;               /* первый предмет в ячейке (запасной)  */
    for (int i = 0; i < g_map.object_count; i++) {
        const map_object *o = &g_map.objects[i];
        if ((int)floorf(o->x) != cx || (int)floorf(o->y) != cy)
            continue;
        if (is_unit_type(o->type)) {
            g_selected = i;      /* персонаж — приоритет выбора         */
            return;
        }
        if (item < 0)
            item = i;            /* предмет запоминается на второй круг */
    }
    g_selected = item;           /* персонажей нет — выбираем предмет   */
}

/* ----------------------------------- режим перемещения персонажа (J) */

/* Фильтр запрещенных ячеек для поиска пути: ячейки, занятые ПЕРСОНАЖАМИ
 * (свой или чужой юнит), кроме самого движущегося. Подбираемые предметы
 * (оружие, боеприпасы, аптечки — не персонажи) путь НЕ запрещают:
 * персонаж может пройти по ячейке с предметом и встать на него — так
 * работает последующее подбирание предметов; предмет при этом остается
 * лежать под персонажем (предметы рисуются до персонажей, см. map_draw).
 * user — индекс движущегося объекта (как intptr_t). */
static int nav_blocked_by_objects(const game_map *m, int cx, int cy,
                                  void *user)
{
    int self = (int)(intptr_t)user;
    int idx = map_object_index_at(m, cx, cy);
    if (idx < 0 || idx == self)
        return 0;                    /* пусто или своя ячейка — можно    */
    return is_unit_type(m->objects[idx].type);
}

/* Выбран ли юнит игрока, которым можно управлять (ход игрока, юнит
 * выбран, юнит управляется игроком). */
static int move_char_selected(void)
{
    if (g_turn != GAME_SIDE_PLAYER ||
        g_selected < 0 || g_selected >= g_map.object_count)
        return 0;
    const map_object *o = &g_map.objects[g_selected];
    return is_unit_type(o->type) && unit_side(o->type) == GAME_SIDE_PLAYER;
}

/* ------------------------------ режимы стрельбы (N/B) ---------------- */

/* Выключить режим перемещения (путь под курсором сбрасывается). */
static void move_mode_off(void)
{
    g_move_mode = 0;
    g_hover_computed = 0;
    g_hover_path.step_count = 0;
}

/* Выключить режим стрельбы. */
static void shoot_mode_off(void)
{
    g_shoot_mode = SHOOT_MODE_NONE;
}

/* Выбранное основное оружие юнита (или NULL): без него стрельба
 * невозможна — режимы N/B не включаются. */
static const game_object_desc *selected_weapon_desc(void)
{
    if (!move_char_selected())
        return NULL;
    inventory *inv = map_object_inventory(&g_map, g_selected);
    if (!inv || !inv->selected_weapon || !inv->selected_weapon->proto ||
        inv->selected_weapon->proto->cls != OBJ_CLASS_WEAPON)
        return NULL;
    return inv->selected_weapon->proto;
}

/* Базовая стоимость текущего режима стрельбы (шагов): навскидку —
 * steps_quick_shot, прицельно — steps_aimed_shot из описания оружия. */
static int shoot_mode_base_cost(int mode)
{
    const game_object_desc *wd = selected_weapon_desc();
    if (!wd)
        return 0;
    return mode == SHOOT_MODE_SNAP ? wd->steps_quick_shot
                                   : wd->steps_aimed_shot;
}

/* Реальная стоимость выстрела для выбранного персонажа (шагов):
 * objects_action_steps — Скорость уменьшает, низкая Мораль увеличивает
 * базовую стоимость оружия. */
static int shoot_mode_cost(int mode)
{
    if (!move_char_selected())
        return 0;
    return objects_action_steps(&g_map.objects[g_selected].stats,
                                shoot_mode_base_cost(mode));
}

/* Дистанция между ячейками в шагах (клетках карты): максимум смещений
 * по осям — столько шагов по 8 направлениям нужно, чтобы дойти (как и
 * дальность выстрела из config/objects.cfg, ключ range секции {shotN}). */
static int cell_dist_steps(int x0, int y0, int x1, int y1)
{
    int dx = x1 - x0, dy = y1 - y0;
    if (dx < 0)
        dx = -dx;
    if (dy < 0)
        dy = -dy;
    return dx > dy ? dx : dy;
}

/* Живой юнит противника в ячейке (cx, cy) для стрельбы: юнит, чья
 * сторона не сторона стрелка, со здоровьем больше 0 (не труп), в
 * ячейке, раскрытой из "тумана войны" игрока (по невидимому стрелять
 * нельзя). -1 — цели в ячейке нет. */
static int find_shot_target(int cx, int cy)
{
    if (cx < 0 || cy < 0 || cx >= g_map.w || cy >= g_map.h)
        return -1;
    if (!g_fog[GAME_SIDE_PLAYER][cy * g_map.w + cx])
        return -1;               /* ячейка не раскрыта — цели не видно  */
    for (int i = 0; i < g_map.object_count; i++) {
        const map_object *o = &g_map.objects[i];
        if ((int)floorf(o->x) != cx || (int)floorf(o->y) != cy)
            continue;
        if (!is_unit_type(o->type) || o->stats.health <= 0)
            continue;
        if (unit_side(o->type) == GAME_SIDE_PLAYER)
            continue;            /* свой юнит — по своим не стреляем    */
        return i;
    }
    return -1;
}

/* Выстрел по ячейке под курсором (ЛКМ в режиме стрельбы, ход игрока).
 * Проверяются: выбранное основное оружие с назначенным прототипом
 * выстрела (shot=N в config/objects.cfg), запас шагов (не меньше
 * реальной стоимости выстрела objects_action_steps), живой юнит
 * противника в ячейке (find_shot_target) и дальность выстрела.
 * Израсходованные шаги списываются сразу; стрелок поворачивается к
 * цели; попадание/промах решаются при старте полета. */
static void try_shoot_at(int mx, int my)
{
    if (!move_char_selected())
        return;
    map_object *sh = &g_map.objects[g_selected];
    const game_object_desc *wd = selected_weapon_desc();
    if (!wd || wd->shot_index < 0)
        return;                  /* у оружия нет прототипа выстрела     */
    const shot_desc *sd = objects_shot(wd->shot_index);
    if (!sd)
        return;

    int cost = shoot_mode_cost(g_shoot_mode);
    if (cost <= 0 || g_steps[g_selected] < cost)
        return;                  /* шагов на выстрел не хватает         */

    float wx, wy;
    map_screen_to_world(&g_cam, mx, my, &wx, &wy);
    int cx = (int)floorf(wx), cy = (int)floorf(wy);
    int target = find_shot_target(cx, cy);
    if (target < 0)
        return;                  /* в ячейке нет живого противника      */
    const map_object *t = &g_map.objects[target];
    int dist = cell_dist_steps((int)floorf(sh->x), (int)floorf(sh->y), cx, cy);
    if (dist > sd->range_steps)
        return;                  /* цель дальше дальности выстрела      */

    /* свободный слот летящего выстрела */
    game_shot *s = NULL;
    for (int i = 0; i < GAME_SHOTS_MAX; i++)
        if (!g_shots[i].used) {
            s = &g_shots[i];
            break;
        }
    if (!s) {
        fprintf(stderr, "game: слоты выстрелов заполнены — выстрел "
                        "не произведен\n");
        return;
    }

    g_steps[g_selected] -= cost; /* шаги списываются за выстрел         */

    /* стрелок поворачивается к цели */
    int dir = map_dir_from_delta(cx - (int)floorf(sh->x),
                                 cy - (int)floorf(sh->y));
    if (dir >= 0)
        sh->dir = dir;

    /* попадание решается при старте: шанс objects_shot_hit_chance —
     * Меткость стрелка с поправкой низкой Морали, прицельный выстрел
     * точнее, с дистанцией шанс падает */
    int aimed = (g_shoot_mode == SHOOT_MODE_AIMED);
    int chance = objects_shot_hit_chance(&sh->stats, aimed, dist,
                                         sd->range_steps);
    int hit = (rand() % 100) < chance;

    /* траектория: от центра ячейки стрелка к центру ячейки цели; при
     * промахе — мимо цели, со случайным смещением 0.5..1.5 клетки      */
    float from_x = sh->x + 0.5f, from_y = sh->y + 0.5f;
    float to_x = t->x + 0.5f, to_y = t->y + 0.5f;
    if (!hit) {
        float ang = (float)(rand() % 360) * (3.14159265f / 180.0f);
        float off = 0.5f + (float)(rand() % 100) / 100.0f;
        to_x += cosf(ang) * off;
        to_y += sinf(ang) * off;
    }
    float dx = to_x - from_x, dy = to_y - from_y;
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.01f)
        len = 0.01f;

    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->proto = wd->shot_index;
    s->target = target;
    s->x = from_x;
    s->y = from_y;
    s->dx = dx / len;
    s->dy = dy / len;
    s->angle = atan2f(dy, dx) * (180.0f / 3.14159265f);
    s->dist = len;
    s->speed = sd->flight_speed;
    s->hit = hit;
}

/* Прибытие выстрела: при попадании цель получает урон objects_shot_
 * damage (базовый урон прототипа выстрела минус Броня цели); здоровье
 * обнулилось — юнит рисуется трупом (тайл трупа, dir = OBJ_DIR_CORPSE).
 * По трупу урон не проходит (цель со здоровьем больше 0 — условие
 * попадания). */
static void shot_impact(const game_shot *s)
{
    const shot_desc *sd = objects_shot(s->proto);
    if (!sd || s->target < 0 || s->target >= g_map.object_count)
        return;
    map_object *t = &g_map.objects[s->target];
    if (!is_unit_type(t->type) || t->stats.health <= 0 || !s->hit)
        return;
    int dmg = objects_shot_damage(sd->damage, t->stats.armor);
    if (dmg <= 0)
        return;
    t->stats.health -= dmg;
    if (t->stats.health < 0)
        t->stats.health = 0;
    if (t->stats.health == 0)
        t->dir = OBJ_DIR_CORPSE; /* обнулилось — рисуется как труп      */
}

/* Полет выстрелов: смещение снарядов по вектору полета; по достижении
 * точки прибытия — попадание/промах разрешаются (shot_impact), слот
 * освобождается. */
static void shots_update(float dt)
{
    for (int i = 0; i < GAME_SHOTS_MAX; i++) {
        game_shot *s = &g_shots[i];
        if (!s->used)
            continue;
        s->traveled += s->speed * dt;
        if (s->traveled >= s->dist) {
            shot_impact(s);
            s->used = 0;
            continue;
        }
        s->x += s->dx * s->speed * dt;
        s->y += s->dy * s->speed * dt;
    }
}

/* Отрисовка летящих выстрелов: тайл прототипа из img/gtiles.png,
 * повернутый по вектору полета, в текущей позиции снаряда. Выстрелы
 * рисуются поверх карты (после юнитов) до панели HUD; в ячейках, не
 * раскрытых из "тумана войны" игрока, не рисуются. */
static void shots_draw(void)
{
    if (!g_tiles)
        return;
    int sw = plat_screen_width();
    int sh = plat_screen_height();
    float tpx = map_tile_px(&g_cam);
    int tpi = tpx >= 1.0f ? (int)tpx : 1;
    for (int i = 0; i < GAME_SHOTS_MAX; i++) {
        const game_shot *s = &g_shots[i];
        if (!s->used)
            continue;
        const shot_desc *sd = objects_shot(s->proto);
        if (!sd || sd->tile_row <= 0 || sd->tile_col <= 0)
            continue;
        int cx = (int)floorf(s->x), cy = (int)floorf(s->y);
        if (cx < 0 || cy < 0 || cx >= g_map.w || cy >= g_map.h)
            continue;
        if (!g_fog[GAME_SIDE_PLAYER][cy * g_map.w + cx])
            continue;
        int sx = (int)((s->x - 0.5f - g_cam.x) * tpx + (float)sw / 2.0f);
        int sy = (int)((s->y - 0.5f - g_cam.y) * tpx + (float)sh / 2.0f);
        plat_draw_image_angle(g_tiles,
                              (sd->tile_col - 1) * MAP_TILE_PX,
                              (sd->tile_row - 1) * MAP_TILE_PX,
                              MAP_TILE_PX, MAP_TILE_PX,
                              sx, sy, tpi, tpi, s->angle);
    }
}

/* Пересчет пути под курсором мыши в режиме перемещения: от ячейки
 * выбранного персонажа к ячейке под курсором, длиной не больше остатка
 * шагов персонажа. Пересчитывается при смене ячейки курсора (и после
 * сброса g_hover_computed). Когда путь найден, персонаж поворачивается
 * к своему первому шагу. */
static void hover_path_update(void)
{
    if (!g_move_mode || g_move_active || !move_char_selected()) {
        g_hover_path.step_count = 0;
        return;
    }
    int mx, my;
    plat_mouse_pos(&mx, &my);
    float wx, wy;
    map_screen_to_world(&g_cam, mx, my, &wx, &wy);
    int cx = (int)floorf(wx), cy = (int)floorf(wy);
    if (cx < 0 || cy < 0 || cx >= g_map.w || cy >= g_map.h) {
        g_hover_path.step_count = 0;
        return;                  /* курсор вне карты — пути нет */
    }
    if (g_hover_computed && g_hover_cx == cx && g_hover_cy == cy)
        return;                  /* ячейка не изменилась — путь актуален */

    g_hover_cx = cx;
    g_hover_cy = cy;
    const map_object *o = &g_map.objects[g_selected];
    g_hover_path = nav_find_path(&g_map, (int)floorf(o->x),
                                 (int)floorf(o->y), cx, cy,
                                 g_steps[g_selected],
                                 nav_blocked_by_objects,
                                 (void *)(intptr_t)g_selected);
    g_hover_computed = 1;

    if (g_hover_path.step_count > 0) {
        /* поворот персонажа к первому шагу найденного пути */
        int dx = (int)g_hover_path.steps[0][0] - (int)floorf(o->x);
        int dy = (int)g_hover_path.steps[0][1] - (int)floorf(o->y);
        int dir = map_dir_from_delta(dx, dy);
        if (dir >= 0)
            g_map.objects[g_selected].dir = dir;
    }
}

/* Начало перемещения по пути под курсором (ЛКМ в режиме перемещения).
 * Возвращает 1, если перемещение началось. */
static int try_start_move(int mx, int my)
{
    if (!move_char_selected() || g_steps[g_selected] <= 0)
        return 0;

    /* путь должен быть посчитан именно для ячейки под курсором */
    float wx, wy;
    map_screen_to_world(&g_cam, mx, my, &wx, &wy);
    int cx = (int)floorf(wx), cy = (int)floorf(wy);
    if (!g_hover_computed || g_hover_cx != cx || g_hover_cy != cy ||
        g_hover_path.step_count == 0)
        return 0;

    map_object *o = &g_map.objects[g_selected];
    g_move_active = 1;
    g_move_unit = g_selected;
    g_move_path = g_hover_path;
    g_move_next = 0;
    g_move_timer = 0.0f;
    g_move_from_x = o->x;
    g_move_from_y = o->y;

    /* персонаж сразу поворачивается к первому шагу пути */
    int dx = (int)g_move_path.steps[0][0] - (int)floorf(o->x);
    int dy = (int)g_move_path.steps[0][1] - (int)floorf(o->y);
    int dir = map_dir_from_delta(dx, dy);
    if (dir >= 0)
        o->dir = dir;
    return 1;
}

/* Анимация перемещения по пути: за каждый шаг (g_move_delay секунд)
 * персонаж смещается в следующую ячейку пути, поворачиваясь к ней;
 * по приходу в ячейку раскрывается "туман войны" вокруг него.
 * После завершения остаток шагов уменьшается на длину пройденного
 * пути; шаги кончились — до следующего хода персонаж не ходит. */
static void movement_update(float dt)
{
    if (!g_move_active)
        return;
    if (g_move_unit < 0 || g_move_unit >= g_map.object_count) {
        g_move_active = 0;
        return;
    }
    map_object *o = &g_map.objects[g_move_unit];
    if (g_move_delay <= 0.0f)
        g_move_delay = 0.01f;

    g_move_timer += dt;
    while (g_move_timer >= g_move_delay) {
        g_move_timer -= g_move_delay;

        /* завершение текущего шага: встать в ячейку шага */
        o->x = (float)g_move_path.steps[g_move_next][0];
        o->y = (float)g_move_path.steps[g_move_next][1];
        fog_reveal(g_fog[GAME_SIDE_PLAYER], &g_map, o->x, o->y,
                   unit_vis_range());
        g_move_next++;

        if (g_move_next >= g_move_path.step_count) {
            /* путь пройден: остаток шагов уменьшается на длину пути */
            g_steps[g_move_unit] -= g_move_path.step_count;
            if (g_steps[g_move_unit] < 0)
                g_steps[g_move_unit] = 0;
            g_move_active = 0;
            g_hover_computed = 0;  /* путь от новой позиции пересчитается */
            g_hover_path.step_count = 0;
            return;
        }

        /* повернуться к следующему шагу и начать следующий интервал */
        int dx = (int)g_move_path.steps[g_move_next][0] - (int)floorf(o->x);
        int dy = (int)g_move_path.steps[g_move_next][1] - (int)floorf(o->y);
        int dir = map_dir_from_delta(dx, dy);
        if (dir >= 0)
            o->dir = dir;
        g_move_from_x = o->x;
        g_move_from_y = o->y;
    }

    /* плавное смещение внутри текущего шага: от ячейки g_move_from_*
     * к ячейке следующего шага пути */
    float t = g_move_timer / g_move_delay;
    o->x = g_move_from_x + ((float)g_move_path.steps[g_move_next][0] -
                            g_move_from_x) * t;
    o->y = g_move_from_y + ((float)g_move_path.steps[g_move_next][1] -
                            g_move_from_y) * t;
}

/* -------------------------------- окно инвентаря и предметы на земле --- */

/* Сетка "Предметы на земле" в окне инвентаря: содержимое ячейки карты,
 * в которой стоит выбранный юнит. Заполняется из объектов карты при
 * открытии окна (ground_inventory_build); при закрытии (game_inventory_
 * close) предметы из сетки синхронизируются обратно в карту: убранные
 * игроком в инвентарь исчезают с земли, выброшенные из инвентаря на
 * сетку земли добавляются в общий список объектов карты. Пока окно
 * открыто, игра модальна по мыши, поэтому карта в это время не меняется.
 * Состояние предмета (количество в стопке, патроны) у предметов на
 * карте не хранится — при подборе оно берется из описания прототипа
 * (config/objects.cfg), как и раньше. */
static inventory g_ground_inv;
static int g_ground_unit = -1;   /* индекс юнита, чья ячейка открыта     */

/* Заполнение сетки "Предметы на земле" из объектов карты: все подбирае-
 * мые предметы (не персонажи), лежащие в ячейке юнита unit. */
static void ground_inventory_build(int unit)
{
    inventory_init(&g_ground_inv);
    g_ground_unit = -1;
    if (unit < 0 || unit >= g_map.object_count)
        return;
    const map_object *u = &g_map.objects[unit];
    int cx = (int)floorf(u->x), cy = (int)floorf(u->y);
    for (int i = 0; i < g_map.object_count; i++) {
        const map_object *o = &g_map.objects[i];
        if (i == unit || is_unit_type(o->type))
            continue;            /* сам юнит и другие персонажи          */
        if ((int)floorf(o->x) != cx || (int)floorf(o->y) != cy)
            continue;            /* предмет лежит не в ячейке юнита      */
        const game_object_desc *d =
            objects_desc(o->type - OBJ_TYPE_WEAPON_FIRST);
        if (d)
            inventory_add_item(&g_ground_inv, d, NULL);
    }
    g_ground_unit = unit;
}

/* Синхронизация сетки "Предметы на земле" с картой (при закрытии окна
 * инвентаря): из ячейки юнита удаляются все прежние предметы и
 * выкладываются предметы, оставшиеся в сетке (состав сетки менялся
 * перетаскиванием). */
static void ground_inventory_sync(void)
{
    if (g_ground_unit < 0 || g_ground_unit >= g_map.object_count) {
        inventory_init(&g_ground_inv);
        g_ground_unit = -1;
        return;
    }
    const map_object *u = &g_map.objects[g_ground_unit];
    int cx = (int)floorf(u->x), cy = (int)floorf(u->y);
    float ux = u->x, uy = u->y;  /* координаты юнита не меняются, пока
                                  * окно открыто; сохранены заранее:
                                  * удаления объектов ниже сдвигают
                                  * массив, и указатель u устареет     */

    /* удаление прежних предметов ячейки (индексы после удаления
     * сдвигаются — ячейка i проверяется повторно) */
    for (int i = 0; i < g_map.object_count;) {
        const map_object *o = &g_map.objects[i];
        if (!is_unit_type(o->type) &&
            (int)floorf(o->x) == cx && (int)floorf(o->y) == cy) {
            map_object_remove_index(&g_map, i);
            continue;
        }
        i++;
    }

    /* выкладывание содержимого сетки обратно на карту */
    const game_object_desc *base = objects_desc(0);
    for (int k = 0; k < INVENTORY_ITEMS_MAX; k++) {
        const inventory_item *it = &g_ground_inv.items_arr[k];
        if (!it->proto)
            continue;
        int type = OBJ_TYPE_WEAPON_FIRST;
        if (base && it->proto >= base)
            type += (int)(it->proto - base);
        if (!base || it->proto < base || type < OBJ_TYPE_WEAPON_FIRST ||
            map_object_add_item(&g_map, type, ux, uy) < 0)
            fprintf(stderr, "game: предмет '%s' не возвращен на карту "
                            "(нет места в списке объектов)\n",
                    it->proto->name);
    }
    inventory_init(&g_ground_inv);
    g_ground_unit = -1;
}

/* Закрытие окна инвентаря с синхронизацией предметов на земле.
 * Синхронизация удаляет и заново добавляет предметы в общий список
 * объектов карты — индексы объектов (включая индекс выбранного юнита
 * g_selected) смещаются; юнит переищется по его ячейке. */
static void game_inventory_close(void)
{
    if (!inventory_ui_is_open())
        return;
    float ux = 0.0f, uy = 0.0f;
    int had_sel = (g_selected >= 0 && g_selected < g_map.object_count);
    if (had_sel) {
        ux = g_map.objects[g_selected].x;
        uy = g_map.objects[g_selected].y;
    }
    inventory_ui_close();
    ground_inventory_sync();
    if (had_sel) {
        int cx = (int)floorf(ux), cy = (int)floorf(uy);
        g_selected = -1;
        for (int i = 0; i < g_map.object_count; i++) {
            const map_object *o = &g_map.objects[i];
            if (is_unit_type(o->type) &&
                (int)floorf(o->x) == cx && (int)floorf(o->y) == cy) {
                g_selected = i;
                break;
            }
        }
    }
}

/* -------------------------------------- подбор предметов за шаг ------- */

/* Хук inventory_ui: разрешен ли подбор предмета с земли (шаги остались).
 * Подбор стоит ровно 1 шаг (перед переносом в инвентарь); на нуле шагов
 * подбор запрещен — inventory_ui вернет предмет на землю и покажет
 * сообщение внизу окна ("Нет шагов: предмет не поднят"). */
static int can_pickup_item(void)
{
    if (g_turn != GAME_SIDE_PLAYER || dialog_open() ||
        !move_char_selected())
        return 0;
    return g_steps[g_selected] > 0;
}

/* Хук inventory_ui: предмет подобран — списываем 1 шаг и обновляем
 * надпись внизу окна инвентаря ("Осталось шагов: N"). */
static void on_item_picked(void)
{
    if (!move_char_selected())
        return;
    if (g_steps[g_selected] > 0)
        g_steps[g_selected]--;
    char buf[64];
    snprintf(buf, sizeof(buf), g_fmt_steps_left, g_steps[g_selected]);
    inventory_ui_set_message(buf);
}

/* ------------------------------------------------------------- ввод */

static void game_handle_keys(void)
{
    int key = plat_last_key();
    if (key == 0)
        return;

    /* модальные окна: пока открыто окно подтверждения, ESC работает как
     * "Отмена", остальные клавиши игнорируются; окно результата партии
     * закрывается только кнопкой "Ок" */
    if (dialog_open()) {
        if (g_confirm_open && key == GAME_KEY_ESC)
            confirm_close();
        return;
    }

    if (key == GAME_KEY_SPACE) {
        /* SPACE: завершение хода игрока. Если есть юниты, еще не делавшие
         * ходов (запас шагов не уменьшался) — сначала окно подтверждения;
         * иначе ход передается компьютеру сразу. Пока персонаж идет по
         * пути или открыты окна описания/инвентаря — SPACE не работает */
        if (g_turn == GAME_SIDE_PLAYER && !g_move_active && !g_info_open &&
            !inventory_ui_is_open()) {
            if (player_has_unmoved_units())
                confirm_open();
            else
                end_turn_to_cpu();
        }
        return;
    }

    if (key == 'i' || key == 'I') {
        /* окно инвентаря юнита игрока на весь экран: слева сетка
         * инвентаря со слотом основного оружия, справа — "Предметы на
         * земле" (лежат в той же ячейке, что и юнит); подбор предмета
         * тратит 1 шаг (внизу окна — остаток шагов, при нуле подбор
         * запрещен); открывается по "I", закрывается повторным
         * нажатием; инвентарь загружается из файла карты (настраивается
         * в редакторе) */
        if (g_selected >= 0 && g_selected < g_map.object_count) {
            const map_object *o = &g_map.objects[g_selected];
            if (is_unit_type(o->type) &&
                unit_side(o->type) == GAME_SIDE_PLAYER) {
                inventory *inv = map_object_inventory(&g_map, g_selected);
                if (inv) {
                    if (inventory_ui_is_open()) {
                        game_inventory_close();
                    } else {
                        ground_inventory_build(g_selected);
                        inventory_ui_open(inv, &g_ground_inv, g_hudimg,
                                          0, 0,
                                          plat_screen_width(),
                                          plat_screen_height());
                        char buf[64];
                        snprintf(buf, sizeof(buf), g_fmt_steps_left,
                                 g_steps[g_selected]);
                        inventory_ui_set_message(buf);
                    }
                }
            }
        }
        return;
    }
    if (key == 'p' || key == 'P') {
        /* окно описания: открывается по "P", если выбран объект,
         * закрывается повторным нажатием */
        if (g_selected >= 0) {
            if (g_info_open)
                info_close();
            else
                info_open();
        }
        return;
    }
    if (key == 'j' || key == 'J') {
        /* режим перемещения выбранного персонажа: включается и выключается
         * повторным нажатием; включение выключает режим стрельбы;
         * включается в ход игрока для выбранного юнита игрока (пока
         * открыты окна описания/инвентаря — только закрытие); выключение
         * доступно всегда, чтобы не блокировать управление */
        if (g_move_mode) {
            move_mode_off();
        } else if (!g_info_open && !inventory_ui_is_open() &&
                   move_char_selected()) {
            shoot_mode_off();
            g_move_mode = 1;
            g_hover_computed = 0;       /* путь пересчитается заново    */
            g_hover_path.step_count = 0;
        }
        return;
    }
    if (key == 'n' || key == 'N' || key == 'b' || key == 'B') {
        /* режимы стрельбы выбранного персонажа: N — стрельба навскидку,
         * B — прицельная стрельба; включаются и выключаются повторным
         * нажатием, взаимоисключимы друг с другом и с режимом
         * перемещения; включение требует выбранного основного оружия
         * (курсор на карте при этом меняется на красный прицел,
         * стоимость выстрела показывается в панели HUD) */
        int want = (key == 'n' || key == 'N') ? SHOOT_MODE_SNAP
                                              : SHOOT_MODE_AIMED;
        if (g_shoot_mode == want) {
            shoot_mode_off();
        } else if (!g_info_open && !inventory_ui_is_open() &&
                   move_char_selected() && selected_weapon_desc()) {
            move_mode_off();
            g_shoot_mode = want;
        }
        return;
    }
    if (key == GAME_KEY_ESC) {
        if (inventory_ui_is_open())
            game_inventory_close(); /* первый ESC закрывает инвентарь   */
        else if (g_info_open)
            info_close();         /* второй — окно описания             */
        else if (g_move_mode)
            move_mode_off();      /* четвертый — режим перемещения      */
        else if (g_shoot_mode != SHOOT_MODE_NONE)
            shoot_mode_off();     /* пятый — режим стрельбы             */
        else
            g_quit = 1;           /* иначе — выход в главное меню       */
    }
}

static void game_handle_mouse(void)
{
    int press   = plat_mouse_left_pressed();
    int release = plat_mouse_left_released();
    int down    = plat_mouse_left_down();

    int window_open = g_info_open;   /* окно открыто на начало кадра */
    int sel_old     = g_selected;

    /* кнопки окна описания (крестик) и HUD обрабатываются первыми;
     * процессинг сообщает, пришлось ли нажатие на кнопку — такой клик
     * не выбирает и не снимает объект под кнопкой ("Завершить ход",
     * крестик окна) */
    if (ui_buttons_process_ext(press, release, down))
        return;

    /* открытое окно инвентаря (левая половина) забирает мышь целиком:
     * внутри него — выбор и перетаскивание предметов инвентаря */
    if (inventory_ui_is_open()) {
        inventory_ui_process_mouse(press, release, down);
        return;
    }

    if (!press)
        return;

    /* пока окно описания открыто, клики уходят в окно (модальное):
     * крестик уже обработан выше, остальные клики объекты не выбирают
     * и выделение не снимают */
    if (window_open)
        return;

    /* модальные окна (подтверждение завершения хода, результат партии):
     * клики мимо их кнопок съедаются — карта под окном не реагирует */
    if (g_confirm_open || g_gameover_open)
        return;

    int mx, my;
    plat_mouse_pos(&mx, &my);

    /* режим перемещения (J) забирает клики целиком: ЛКМ проводит
     * персонажа по показанному пути; клик по ячейке без пути (заблоки-
     * рована, недостижима или шагов не хватает) ничего не делает;
     * пока персонаж идет, клики игнорируются до конца перемещения */
    if (g_move_mode && (g_move_active || move_char_selected())) {
        if (!g_move_active)
            try_start_move(mx, my);
        return;
    }

    /* режим стрельбы (N/B) тоже забирает клики целиком: курсор — прицел,
     * ЛКМ по ячейке с живым юнитом противника производит выстрел (если
     * шагов хватает, цель не труп и она в пределах дальности выстрела);
     * случайный клик объект не выбирает и выделение не снимает */
    if (g_shoot_mode != SHOOT_MODE_NONE && move_char_selected()) {
        try_shoot_at(mx, my);
        return;
    }

    game_select_at(mx, my);
    if (g_selected < 0)
        info_close();        /* выбор снят — окно описания закрывается */
    else if (g_selected != sel_old) {
        game_inventory_close(); /* выбор сменился — инвентарь закрывается */
        /* путь под курсором был посчитан для прежнего юнита */
        g_hover_computed = 0;
        g_hover_path.step_count = 0;
    }
}

/* ------------------------------------------------------------- отрисовка */

/* Статусные строки (ход, юниты, выбор, подсказка) — внутри панели HUD. */
static void draw_status_lines(int x, int y0)
{
    int sh = plat_screen_height();
    char buf[256];

    float size1 = 0.018f;
    float size2 = 0.016f;
    int line_h = (int)(size1 * (float)sh) + 6;

    snprintf(buf, sizeof(buf), g_fmt_turn,
             g_turn == GAME_SIDE_PLAYER ? g_txt_turn_player : g_txt_turn_cpu);
    draw_string(buf, x, y0, size1);

    snprintf(buf, sizeof(buf), g_fmt_units,
             g_units[GAME_SIDE_PLAYER], g_units[GAME_SIDE_CPU]);
    draw_string(buf, x, y0 + line_h, size1);

    const char *name = NULL;
    if (g_selected >= 0 && g_selected < g_map.object_count) {
        const map_object *o = &g_map.objects[g_selected];
        if (is_unit_type(o->type))
            name = objects_faction_name((char_faction)o->type);
        else {
            const game_object_desc *d =
                objects_desc(o->type - OBJ_TYPE_WEAPON_FIRST);
            if (d)
                name = d->name;
        }
    }
    if (name) {
        snprintf(buf, sizeof(buf), g_fmt_selected, name);
        draw_string(buf, x, y0 + 2 * line_h, size2);
        draw_string(g_txt_hint, x, y0 + 3 * line_h, size2);
    } else {
        draw_string(g_txt_hint, x, y0 + 2 * line_h, size2);
    }

    /* активный режим выбранного юнита с реальной стоимостью выстрела
     * (objects_action_steps: Скорость уменьшает, низкая Мораль
     * увеличивает базовую стоимость оружия) */
    if (move_char_selected()) {
        const char *mode = NULL;
        int cost = 0;
        if (g_move_mode) {
            mode = g_fmt_mode_move;
        } else if (g_shoot_mode == SHOOT_MODE_SNAP) {
            mode = g_fmt_mode_snap;
            cost = shoot_mode_cost(SHOOT_MODE_SNAP);
        } else if (g_shoot_mode == SHOOT_MODE_AIMED) {
            mode = g_fmt_mode_aim;
            cost = shoot_mode_cost(SHOOT_MODE_AIMED);
        }
        if (mode) {
            snprintf(buf, sizeof(buf), mode, cost);
            draw_string(buf, x, y0 + 4 * line_h, size2);
        }
    }
}

/* Панель HUD внизу экрана (20% высоты, киберпанк-скин {hud} из
 * img/windows.png + config/windows.cfg): статусные строки слева,
 * кнопка "Завершить ход" в правом нижнем углу (пока без функции). */
static void draw_hud(void)
{
    int sh = plat_screen_height();
    int hh = hud_height();
    int hy = sh - hh;

    ui_hud_window_draw(0, hy, plat_screen_width(), hh);
    draw_status_lines(16, hy + 12);

    /* кнопка HUD: общий ui_buttons_draw() вызывается только в окне
     * описания (чтобы не рисовать кнопку HUD поверх модальных окон),
     * поэтому здесь она рисуется отдельно */
    if (g_btn_end_turn >= 0 && g_btn_end_turn < ui_buttons_count &&
        ui_buttons[g_btn_end_turn].enabled)
        ui_button_draw(&ui_buttons[g_btn_end_turn]);
}

/* Тайл персонажа 128x128 в окне описания — по состоянию здоровья:
 * полное здоровье, частичное или нулевое (мертв). */
static char_tile_state char_tile_state_of(const map_object *o)
{
    if (o->stats.health <= 0)
        return CHAR_TILE_DEAD;
    if (o->stats.health < o->max_health)
        return CHAR_TILE_DAMAGED;
    return CHAR_TILE_FULL;
}

/* Окно описания выбранного объекта — в правой половине окна игры. */
static void draw_info_window(void)
{
    int sw = plat_screen_width();
    int sh = plat_screen_height();
    int wx = sw / 2, wy = 0, ww = sw - wx, wh = sh;
    ui_window_draw(wx, wy, ww, wh);
    if (g_selected < 0 || g_selected >= g_map.object_count)
        return;                    /* выбор уже снят — окно пустое */
    const map_object *o = &g_map.objects[g_selected];

    char title[OBJECT_NAME_MAX];
    char line[16][128];
    int n = 0;

    if (is_unit_type(o->type)) {
        /* юнит: на карте пока только тип персонажа (фракция); конкретные
         * описания {characterN} будут привязываться на следующих этапах.
         * Боевые параметры берутся из map_object.stats (задаются в
         * редакторе и хранятся в файле карты); в игре они не
         * редактируются */
        char_faction faction = (char_faction)o->type;
        const char *fname = objects_faction_name(faction);
        snprintf(title, sizeof(title), "%s", fname ? fname : "?");
        snprintf(line[n++], sizeof(line[0]), g_fmt_ctrl,
                 map_char_types[o->type].player
                     ? g_txt_turn_player : g_txt_turn_cpu);
        snprintf(line[n++], sizeof(line[0]), g_fmt_vis, unit_vis_range());
        snprintf(line[n++], sizeof(line[0]), g_fmt_health,
                 o->stats.health, o->max_health);
        if (n < 16)
            snprintf(line[n++], sizeof(line[0]), g_fmt_speed,
                     o->stats.speed);
        if (n < 16)
            snprintf(line[n++], sizeof(line[0]), g_fmt_endurance,
                     o->stats.endurance);
        if (n < 16)
            snprintf(line[n++], sizeof(line[0]), g_fmt_accuracy,
                     o->stats.accuracy);
        if (n < 16)
            snprintf(line[n++], sizeof(line[0]), g_fmt_morale,
                     o->stats.morale);
        if (n < 16)
            snprintf(line[n++], sizeof(line[0]), g_fmt_armor,
                     o->stats.armor);
        if (n < 16) {
            inventory *inv = map_object_inventory(&g_map, g_selected);
            float kg = inventory_weight_kg(inv);
            snprintf(line[n++], sizeof(line[0]), g_fmt_steps,
                     objects_char_steps(&o->stats, kg));
        }
        if (n < 16)
            snprintf(line[n++], sizeof(line[0]), g_fmt_steps_left,
                     g_steps[g_selected]);
        if (n < 16)
            snprintf(line[n++], sizeof(line[0]), g_fmt_commander,
                     o->stats.commander ? g_txt_yes : g_txt_no);

        /* стоимость операций с выбранным основным оружием (в шагах)
         * для ЭТОГО персонажа: objects_action_steps — Скорость
         * уменьшает, низкая Мораль увеличивает базовую стоимость
         * оружия (steps_quick_shot/steps_aimed_shot/steps_reload из
         * config/objects.cfg) */
        const game_object_desc *wd = selected_weapon_desc();
        if (wd) {
            if (n < 16)
                snprintf(line[n++], sizeof(line[0]), g_fmt_snap_cost,
                         objects_action_steps(&o->stats,
                                              wd->steps_quick_shot));
            if (n < 16)
                snprintf(line[n++], sizeof(line[0]), g_fmt_aim_cost,
                         objects_action_steps(&o->stats,
                                              wd->steps_aimed_shot));
            if (n < 16)
                snprintf(line[n++], sizeof(line[0]), g_fmt_reload_steps,
                         objects_action_steps(&o->stats,
                                              wd->steps_reload));
        }

        /* тайл персонажа 128x128 (img/hudimages.png) в правом верхнем
         * углу окна — по текущему количеству здоровья */
        int tx_img, ty_img;
        if (g_hudimg &&
            objects_faction_hud_img(faction, char_tile_state_of(o),
                                    &tx_img, &ty_img) == 0) {
            int isz = ww / 3;
            if (isz > wh / 3)
                isz = wh / 3;
            if (isz > OBJECT_HUD_IMG_PX * 2)
                isz = OBJECT_HUD_IMG_PX * 2;
            plat_draw_image(g_hudimg, tx_img, ty_img,
                            OBJECT_HUD_IMG_PX, OBJECT_HUD_IMG_PX,
                            wx + ww - isz - 24, wy + 44, isz, isz);
        }
    } else {
        const game_object_desc *d =
            objects_desc(o->type - OBJ_TYPE_WEAPON_FIRST);
        if (!d) {
            snprintf(title, sizeof(title), "%s", "?");
        } else {
            snprintf(title, sizeof(title), "%s", d->name);
            if (n < 8)
                snprintf(line[n++], sizeof(line[0]), "%s",
                         g_txt_class[d->cls]);
            for (int k = 0; k < OBJECT_DESC_LINES && n < 8; k++)
                if (d->desc[k][0])
                    snprintf(line[n++], sizeof(line[0]), "%s", d->desc[k]);
            if (d->cls == OBJ_CLASS_WEAPON) {
                /* урон и дальность — из прототипа выстрела ({shotN} в
                 * config/objects.cfg, ключ shot=N), если он назначен;
                 * без прототипа — урон из описания оружия             */
                const shot_desc *shd =
                    d->shot_index >= 0 ? objects_shot(d->shot_index) : NULL;
                if (n < 16)
                    snprintf(line[n++], sizeof(line[0]), g_fmt_damage,
                             shd ? shd->damage : d->damage);
                if (shd && n < 16)
                    snprintf(line[n++], sizeof(line[0]), g_fmt_range,
                             shd->range_steps);
                if (n < 16)
                    snprintf(line[n++], sizeof(line[0]), g_fmt_reload,
                             d->reload_turns);
                if (n < 16)
                    snprintf(line[n++], sizeof(line[0]), g_fmt_mag,
                             d->magazine_size);
                /* базовая стоимость операций (шагов эталонного бойца:
                 * Скорость 50, Мораль 50; реальная для конкретного
                 * персонажа — в его окне описания) */
                if (n < 16)
                    snprintf(line[n++], sizeof(line[0]), g_fmt_snap_cost,
                             d->steps_quick_shot);
                if (n < 16)
                    snprintf(line[n++], sizeof(line[0]), g_fmt_aim_cost,
                             d->steps_aimed_shot);
                if (n < 16)
                    snprintf(line[n++], sizeof(line[0]),
                             g_fmt_reload_steps, d->steps_reload);
            } else if (n < 16) {
                snprintf(line[n++], sizeof(line[0]), g_fmt_count,
                         d->count, d->max_count);
            }
            if (n < 16)
                snprintf(line[n++], sizeof(line[0]), g_fmt_weight,
                         d->weight_kg);
        }
    }

    float size_t = 0.02f;
    float size_l = 0.016f;
    int lh = (int)(size_l * (float)sh) + 8;
    int x = wx + 24;
    int y = wy + 20;
    draw_string(title, x, y, size_t);
    y += lh + 6;
    for (int i = 0; i < n; i++) {
        draw_string(line[i], x, y, size_l);
        y += lh;
    }

    /* крестик-кнопка закрытия добавлена в info_open() */
    if (g_btn_info_close >= 0 && g_btn_info_close < ui_buttons_count &&
        ui_buttons[g_btn_info_close].enabled)
        ui_button_draw(&ui_buttons[g_btn_info_close]);
}

/* Окно подтверждения завершения хода: надпись "Действительно завершить
 * ход?" и кнопки "Ок"/"Отмена" (созданы в confirm_open; в общем массиве
 * кнопок — только они). Рисуется поверх всех остальных окон. */
static void draw_confirm_window(void)
{
    int sh = plat_screen_height();
    int wx, wy, ww, wh;
    confirm_rect(&wx, &wy, &ww, &wh);
    ui_window_draw(wx, wy, ww, wh);

    float size = 0.02f;
    int glyph = (int)(size * (float)sh + 0.5f);
    int tw = string_width(g_txt_confirm, size);
    draw_string(g_txt_confirm, wx + (ww - tw) / 2, wy + wh / 4 - glyph / 2,
                size);

    ui_buttons_draw();
}

/* Окно результата партии: "Победа!..." или "Поражение..." и кнопка "Ок"
 * (выход в главное меню). Рисуется поверх всех остальных окон. */
static void draw_gameover_window(void)
{
    int sh = plat_screen_height();
    int wx, wy, ww, wh;
    gameover_rect(&wx, &wy, &ww, &wh);
    ui_window_draw(wx, wy, ww, wh);

    const char *msg = g_gameover_win ? g_txt_win : g_txt_lose;
    float size = 0.02f;
    int glyph = (int)(size * (float)sh + 0.5f);
    int tw = string_width(msg, size);
    draw_string(msg, wx + (ww - tw) / 2, wy + wh / 4 - glyph / 2, size);

    ui_buttons_draw();
}

/* Желтые квадратики пути персонажа в режиме перемещения (J): по одному
 * квадрату на каждую ячейку найденного пути от персонажа к ячейке под
 * курсором (сама ячейка персонажа не отмечается). Квадрат — тайл из
 * img/windows.png ({path_marker} в config/windows.cfg, через
 * ui_marker_draw): незакрашенный (только контур), interior прозрачен —
 * сквозь него видно карту; перерисовывается по мере надобности.
 * Рисуются поверх карты до панели HUD и модальных окон. */
static void draw_move_path(void)
{
    if (!g_move_mode || g_move_active || g_turn != GAME_SIDE_PLAYER)
        return;
    float tpx = map_tile_px(&g_cam);
    int tpi = tpx >= 1.0f ? (int)tpx : 1;
    int inset = tpi / 5;             /* квадрат меньше клетки карты      */
    int side = tpi - 2 * inset;
    int sw = plat_screen_width();
    int sh = plat_screen_height();
    for (int k = 0; k < g_hover_path.step_count; k++) {
        int sx = (int)(((float)g_hover_path.steps[k][0] - g_cam.x) * tpx +
                       (float)sw / 2.0f);
        int sy = (int)(((float)g_hover_path.steps[k][1] - g_cam.y) * tpx +
                       (float)sh / 2.0f);
        ui_marker_draw(UI_MARKER_PATH, sx + inset, sy + inset,
                       side, side);
    }
}

/* Прицел-курсор в режимах стрельбы (N/B): красный прицел
 * ({target_marker} img/windows.png, ui_marker_draw UI_MARKER_TARGET) на
 * ячейке под курсором мыши. Рисуется поверх карты до панели HUD. */
static void draw_shoot_cursor(void)
{
    if (g_shoot_mode == SHOOT_MODE_NONE || g_move_active ||
        g_turn != GAME_SIDE_PLAYER || !move_char_selected())
        return;
    int mx, my;
    plat_mouse_pos(&mx, &my);
    float wx, wy;
    map_screen_to_world(&g_cam, mx, my, &wx, &wy);
    int cx = (int)floorf(wx), cy = (int)floorf(wy);
    if (cx < 0 || cy < 0 || cx >= g_map.w || cy >= g_map.h)
        return;                  /* курсор вне карты — прицела нет      */
    float tpx = map_tile_px(&g_cam);
    int tpi = tpx >= 1.0f ? (int)tpx : 1;
    int sw = plat_screen_width();
    int sh = plat_screen_height();
    int sx = (int)(((float)cx - g_cam.x) * tpx + (float)sw / 2.0f);
    int sy = (int)(((float)cy - g_cam.y) * tpx + (float)sh / 2.0f);
    ui_marker_draw(UI_MARKER_TARGET, sx, sy, tpi, tpi);
}

static void game_draw(void)
{
    int sw = plat_screen_width();
    int sh = plat_screen_height();

    plat_clear_screen(0, 0, 0);

    /* карта и объекты; в тумане войны игрока ничего не рисуется */
    map_draw(&g_map, &g_cam, g_tiles, g_fog[GAME_SIDE_PLAYER], 0);

    /* путь персонажа желтыми квадратиками (режим перемещения, J) */
    draw_move_path();

    /* прицел-курсор (режимы стрельбы, N/B) */
    draw_shoot_cursor();

    /* мигающая рамка выделенного объекта: светло-синяя у юнитов игрока,
     * зеленая у прочих объектов (юниты противника, предметы) */
    if (g_selected >= 0 && g_selected < g_map.object_count) {
        const map_object *o = &g_map.objects[g_selected];
        float tpx = map_tile_px(&g_cam);
        int tpi = tpx >= 1.0f ? (int)tpx : 1;
        int sx = (int)((o->x - g_cam.x) * tpx + (float)sw / 2.0f);
        int sy = (int)((o->y - g_cam.y) * tpx + (float)sh / 2.0f);
        unsigned char cr, cg, cb;
        if (is_unit_type(o->type) && unit_side(o->type) == GAME_SIDE_PLAYER) {
            cr = 120; cg = 180; cb = 255;   /* светло-синий */
        } else {
            cr = 90; cg = 230; cb = 90;     /* зеленый */
        }
        plat_draw_blink_frame(sx - 2, sy - 2, tpi + 4, tpi + 4, cr, cg, cb);
    }

    /* летящие выстрелы (режимы стрельбы N/B) — поверх карты и юнитов */
    shots_draw();

    /* панель HUD внизу экрана — поверх карты, до модальных окон:
     * окно описания (правая половина) и инвентарь (левая половина)
     * перекрывают панель в своих зонах, как и верхнюю строку раньше */
    draw_hud();

    if (g_info_open)
        draw_info_window();

    /* окно инвентаря юнита игрока (левая половина окна; I) */
    if (inventory_ui_is_open())
        inventory_ui_draw();

    /* модальные окна — поверх всего: подтверждение завершения хода
     * (SPACE) и результат партии (победа/поражение) */
    if (g_confirm_open)
        draw_confirm_window();
    if (g_gameover_open)
        draw_gameover_window();

    plat_flip_frame();
}

/* ------------------------------------------------------- жизненный цикл */

/* Путь к карте: имя без пути открывается в папке maps/ (как в редакторе). */
static void build_map_path(const char *name)
{
    if (!name || !*name)
        name = "map1.map";
    if (strncmp(name, MAP_DIR "/", 5) == 0 || strchr(name, '/') != NULL)
        snprintf(g_map_path, sizeof(g_map_path), "%s", name);
    else
        snprintf(g_map_path, sizeof(g_map_path), MAP_DIR "/%s", name);
}

int game_init(const char *map_filename)
{
    ui_buttons_clear();

    if (map_registry_init(GAME_CFG) != 0)
        return -1;

    /* скорость перемещения персонажей: config/main.cfg, секция {main},
     * параметр move_delay — задержка одного шага пути в секундах */
    config *mcfg = config_load(MAIN_CFG);
    if (mcfg) {
        g_move_delay = config_get_float(mcfg, "main", "move_delay", 0.15f);
        config_free(mcfg);
    }
    if (g_move_delay <= 0.0f)
        g_move_delay = 0.15f;

    /* тайлы загружаются с color key (черный фон тайловых листов прозрачен);
     * атлас HUD нужен для тайлов персонажей в окне описания */
    g_tiles = plat_load_image_colorkey(GTILES_PATH, 0, 0, 0);
    if (!g_tiles) {
        fprintf(stderr, "game: не удалось загрузить '%s'\n", GTILES_PATH);
        return -1;
    }
    g_hudimg = plat_load_image_colorkey(HUDIMG_PATH, 0, 0, 0);
    if (!g_hudimg) {
        fprintf(stderr, "game: не удалось загрузить '%s'\n", HUDIMG_PATH);
        plat_free_image(g_tiles);
        g_tiles = NULL;
        return -1;
    }

    build_map_path(map_filename);
    if (map_load(&g_map, g_map_path) != 0) {
        fprintf(stderr, "game: карта '%s' не загружена\n", g_map_path);
        plat_free_image(g_tiles);
        g_tiles = NULL;
        plat_free_image(g_hudimg);
        g_hudimg = NULL;
        return -1;
    }

    /* камера и первое позиционирование — на первом юните игрока */
    camera_init(&g_cam, map_vis_elements(), map_camera_speed(),
                (float)g_map.w, (float)g_map.h);
    for (int i = 0; i < g_map.object_count; i++) {
        const map_object *o = &g_map.objects[i];
        if (is_unit_type(o->type) && unit_side(o->type) == GAME_SIDE_PLAYER) {
            g_cam.x = o->x + 0.5f;
            g_cam.y = o->y + 0.5f;
            break;
        }
    }
    camera_clamp(&g_cam);

    /* "туман войны": по массиву раскрытых ячеек на каждую сторону */
    for (int s = 0; s < GAME_SIDE_COUNT; s++) {
        g_fog[s] = (unsigned char *)
            calloc((size_t)g_map.w * (size_t)g_map.h, 1);
        if (!g_fog[s]) {
            for (int k = 0; k < s; k++) {
                free(g_fog[k]);
                g_fog[k] = NULL;
            }
            map_free(&g_map);
            plat_free_image(g_tiles);
            g_tiles = NULL;
            plat_free_image(g_hudimg);
            g_hudimg = NULL;
            return -1;
        }
    }

    game_count_units();
    g_turn = GAME_SIDE_PLAYER;            /* первый ход — игрок */
    g_turn_timer = 0.0f;
    g_move_active = 0;
    g_move_mode = 0;
    g_shoot_mode = SHOOT_MODE_NONE;
    memset(g_steps, 0, sizeof(g_steps));
    memset(g_steps_turn, 0, sizeof(g_steps_turn));
    g_confirm_open = 0;
    g_gameover_open = 0;
    g_btn_confirm_ok = -1;
    g_btn_confirm_cancel = -1;
    g_btn_gameover_ok = -1;
    inventory_init(&g_ground_inv);   /* сетка "Предметы на земле"      */
    g_ground_unit = -1;

    memset(g_shots, 0, sizeof(g_shots)); /* слоты летящих выстрелов     */

    /* подбор предметов с земли тратит 1 шаг персонажа (inventory_ui
     * вызывает хуки при перетаскивании предмета в инвентарь) */
    inventory_ui_set_pickup_hooks(can_pickup_item, on_item_picked);

    /* сразу раскрыть туман войны и сбросить шаги юнитов обеих сторон */
    game_turn_begin(GAME_SIDE_PLAYER);
    game_turn_begin(GAME_SIDE_CPU);

    g_selected = -1;
    g_info_open = 0;
    g_quit = 0;
    init_strings();

    /* кнопка "Завершить ход" в панели HUD (пересоздается и в
     * info_open — окно описания очищает общий массив кнопок) */
    hud_add_end_turn_button();

    fprintf(stderr, "game: карта '%s' (%dx%d); юниты: игрок %d, "
                    "компьютер %d\n", g_map_path, g_map.w, g_map.h,
            g_units[GAME_SIDE_PLAYER], g_units[GAME_SIDE_CPU]);
    return 0;
}

void game_frame(float dt)
{
    game_handle_keys();          /* модальные окна обрабатываются первыми */
    game_handle_mouse();

    /* модальное окно "замораживает" игру: камера, анимация перемещения,
     * ход компьютера и путь под курсором не обновляются до закрытия */
    if (!dialog_open()) {
        camera_update(&g_cam, dt);   /* WASD — перемещение камеры         */
        movement_update(dt);         /* анимация хода персонажа по пути   */
        shots_update(dt);            /* полет выстрелов, попадания        */

        /* ход компьютера: пауза, прототип ИИ (cpu_turn_think), проверка
         * окончания партии и возврат хода игроку (сброс шагов и раскрытие
         * тумана — game_turn_begin) */
        if (g_turn == GAME_SIDE_CPU) {
            g_turn_timer -= dt;
            if (g_turn_timer <= 0.0f) {
                cpu_turn_think();
                /* перед возвратом инициативы игроку — проверка конца
                 * игры (юниты могли погибнуть в ход компьютера) */
                if (!side_alive(GAME_SIDE_PLAYER))
                    game_over_show(0);   /* повстанцы победили          */
                else if (!side_alive(GAME_SIDE_CPU))
                    game_over_show(1);   /* игрок победил               */
                else {
                    g_turn = GAME_SIDE_PLAYER;
                    game_turn_begin(GAME_SIDE_PLAYER);
                }
            }
        }

        hover_path_update();     /* путь под курсором (режим J)           */
    }

    game_draw();
}

void game_run(void)
{
    g_last_ticks = plat_ticks();
    while (!plat_poll_events() && !g_quit) {
        unsigned now = plat_ticks();
        float dt = (float)(now - g_last_ticks) / 1000.0f;
        g_last_ticks = now;
        game_frame(dt);
    }
}

void game_shutdown(void)
{
    for (int s = 0; s < GAME_SIDE_COUNT; s++) {
        free(g_fog[s]);
        g_fog[s] = NULL;
    }
    map_free(&g_map);
    plat_free_image(g_tiles);
    g_tiles = NULL;
    plat_free_image(g_hudimg);
    g_hudimg = NULL;
    ui_buttons_clear();
}
