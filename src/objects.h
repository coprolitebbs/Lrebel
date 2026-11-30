/*
 * objects.h — описания игровых объектов и персонажей (config/objects.cfg).
 *
 * Подбираемый/бросаемый объект — оружие, боеприпас, аптечка или поверап.
 * Описание каждого объекта лежит в config/objects.cfg в секции {objectN}
 * (N — с 1, без пропусков) и соответствует N-му тайлу строки 4
 * img/gtiles.png: тип объекта на карте — OBJ_TYPE_WEAPON_FIRST + N - 1
 * (см. map.h). Файл загружается при старте игры (см. main.c) и живёт
 * всё время работы приложения.
 *
 * Формат секции {objectN} (кодировка файла — UTF-8, строки внутри
 * программы хранятся в Windows-1251 после перекодировки):
 *   name=Название
 *   desc1..desc3=Краткое описание, три строки
 *   type=weapon | ammo | medkit | powerup
 *   max_count=Максимальное количество (по умолчанию: оружие/аптечка/
 *              поверап — 1, боеприпас — 20)
 *   count=Реальное количество (по умолчанию равно max_count)
 *   damage=Повреждение за 1 выстрел (только оружие)
 *   reload_turns=Время перезарядки в ходах (только оружие)
 *   magazine_size=Размер магазина (только оружие)
 *   steps_quick_shot=Шагов на выстрел навскидку (только оружие; у
 *              эталонного бойца — середина диапазонов Скорости и Морали).
 *              По умолчанию — по категории оружия из веса: пистолеты
 *              (до 3 кг) — 3, винтовки (3..6 кг) — 4, тяжелое оружие
 *              (6 кг и больше) — 6;
 *   steps_aimed_shot=Шагов на прицельный выстрел (только оружие; по
 *              умолчанию по категории: пистолеты 4, винтовки 5,
 *              тяжелое 7);
 *   steps_reload=Шагов на перезарядку (только оружие; по умолчанию
 *              по категории: пистолеты 2, винтовки 3, тяжелое 5);
 *   weight=Вес одной единицы, кг
 *   inv_size_x / inv_size_y — линейные размеры предмета в инвентаре в
 *              клетках (по умолчанию: оружие — 1x2, боеприпасы, аптечка
 *              и поверапы — 1x1);
 *   inv_img_row / inv_img_col — ряд и колонка картинки предмета в
 *              инвентаре в img/hudimages.png, в клетках сетки 32x32
 *              (картинка занимает inv_size_x x inv_size_y клеток; по
 *              умолчанию — ряд 13, колонка N); при загрузке из них
 *              вычисляется пиксельный прямоугольник inv_img_*;
 *   hud_img_row / hud_img_col — ряд и колонка большого тайла предмета
 *              128x128 в img/hudimages.png (1 — верхний левый; тайлы
 *              нумеруются по строкам сверху вниз). Если ключи не заданы,
 *              большого тайла у предмета нет.
 *
 * Типы персонажей (фракции) описываются секциями {char_type1}..{char_type3}:
 *   name=Название
 *   control=player | cpu
 *   hud_img_row_full / hud_img_col_full — координаты тайла персонажа
 *              128x128 в img/hudimages.png при полном здоровье;
 *   hud_img_row_damaged / hud_img_col_damaged — тайл поврежденного;
 *   hud_img_row_dead / hud_img_col_dead — тайл мертвого (трупа).
 *              Без ключей используется тайл 3*faction+состояние.
 * Боевые параметры персонажа (Скорость, Выносливость, Меткость, Мораль,
 * Здоровье, Броня и флаг "Командир") задаются не в конфиге, а у каждого
 * персонажа на карте: в редакторе при постановке персонажа они получают
 * дефолтные значения (случайные в диапазонах по фракции и флагу
 * "Командир" — как в Rebel Star DOS, см. map_char_stats), редактируются
 * в окне параметров (клавиша P) и сохраняются в файл карты вместе с
 * инвентарем; из карты они попадают в игру.
 * Конкретные персонажи — секциями {characterN}:
 *   name=Имя
 *   age=Возраст
 *   sex=male | female
 *   faction=Номер фракции 1..3 (секция {char_typeN})
 *   control=player | cpu (по умолчанию — как у фракции)
 *   vis_range=Дальность видимости — радиус круга (в элементах карты),
 *              который раскрывается вокруг персонажа ("туман войны");
 *              по умолчанию 12 (CHAR_DEFAULT_VIS_RANGE)
 *   speed / endurance / accuracy / morale / health / armor — боевые
 *              параметры 0..100 (по умолчанию — середина диапазона
 *              обычного бойца фракции);
 *   commander=0 | 1 — флаг "Командир" (по умолчанию 0)
 */
#ifndef OBJECTS_H
#define OBJECTS_H

#define OBJECT_NAME_MAX   64 /* байт на имя (Windows-1251, 1 байт/символ) */
#define OBJECT_DESC_LINES 3  /* строк краткого описания                   */
#define OBJECT_DESC_MAX   96 /* байт на строку описания                   */
#define OBJECTS_MAX       32 /* максимум описаний объектов в конфиге      */
#define CHARACTERS_MAX    64 /* максимум персонажей в конфиге             */

/* Дальность видимости персонажа по умолчанию (радиус раскрытия
 * "тумана войны" вокруг юнита, элементов карты). */
#define CHAR_DEFAULT_VIS_RANGE 12

/* Ряд img/hudimages.png (в клетках сетки 32x32), в котором лежат
 * картинки предметов для инвентаря (ряд 13 = y 384 пикселя). */
#define OBJECT_INV_IMG_ROW 13

/* Размер большого тайла предмета/персонажа в img/hudimages.png. */
#define OBJECT_HUD_IMG_PX 128

/* Боевые параметры персонажа (как в Rebel Star DOS). Хранятся у каждого
 * персонажа на карте (map_object.stats), сохраняются в файл карты вместе
 * с инвентарем и попадают в игру; в редакторе редактируются в окне
 * параметров (клавиша P). Все значения, кроме флага, — в пределах
 * 0..100; Здоровье — текущее, максимум хранится рядом (max_health). */
typedef struct map_char_stats {
    int speed;     /* Скорость: база числа шагов за игровой ход          */
    int endurance; /* Выносливость: позволяет держать темп движения      */
    int accuracy;  /* Точность (Меткость)                                */
    int morale;    /* Мораль                                             */
    int health;    /* Здоровье (текущее)                                 */
    int armor;     /* Броня                                              */
    int commander; /* флаг "Командир": 1 — командир отряда               */
} map_char_stats;

/* Класс подбираемого объекта. */
typedef enum {
    OBJ_CLASS_WEAPON = 0, /* оружие             */
    OBJ_CLASS_AMMO,       /* боеприпас          */
    OBJ_CLASS_MEDKIT,     /* аптечка            */
    OBJ_CLASS_POWERUP,    /* поверап иного типа */
    OBJ_CLASS_COUNT
} object_class;

/* Линейные размеры предмета в инвентаре по умолчанию (в клетках сетки
 * 15x15): оружие — 1x2, боеприпасы, аптечка и поверапы — 1x1; в
 * config/objects.cfg переопределяется ключами inv_size_x/inv_size_y. */
#define OBJECT_INV_SIZE_LIGHT_X 1 /* легкое оружие (пистолеты, ПП)      */
#define OBJECT_INV_SIZE_LIGHT_Y 2
#define OBJECT_INV_SIZE_HEAVY_X 1 /* тяжелое оружие (винтовки, пулеметы)*/
#define OBJECT_INV_SIZE_HEAVY_Y 3
#define OBJECT_INV_SIZE_SMALL_X 1 /* боеприпас, аптечка, поверап        */
#define OBJECT_INV_SIZE_SMALL_Y 1

/* --- категории оружия по весу и стоимость операций в шагах ---
 * Категория (по весу, как габариты предмета в инвентаре — default_inv_size)
 * задает дефолтную стоимость операций (шагов персонажа) для видов оружия,
 * у которых в config/objects.cfg ключи steps_* не заданы явно (как в
 * Rebel Star: стрельба навскидку дешевле прицельной, перезарядка —
 * отдельное действие со своей стоимостью):
 *   пистолеты  (< 3 кг)         — навскидку 3, прицельно 4, перезарядка 2;
 *   винтовки   (3 .. < 6 кг)    — навскидку 4, прицельно 5, перезарядка 3;
 *   тяжелое    (6 кг и больше)  — навскидку 6, прицельно 7, перезарядка 5. */
#define OBJECT_WEAPON_HEAVY_KG           6.0f /* граница тяжелого оружия, кг */
#define OBJECT_WEAPON_STEPS_PISTOL_QUICK  3 /* пистолеты: навскидку         */
#define OBJECT_WEAPON_STEPS_PISTOL_AIMED  4 /* пистолеты: прицельно         */
#define OBJECT_WEAPON_STEPS_PISTOL_RELOAD 2 /* пистолеты: перезарядка       */
#define OBJECT_WEAPON_STEPS_RIFLE_QUICK   4 /* винтовки: навскидку          */
#define OBJECT_WEAPON_STEPS_RIFLE_AIMED   5 /* винтовки: прицельно          */
#define OBJECT_WEAPON_STEPS_RIFLE_RELOAD  3 /* винтовки: перезарядка        */
#define OBJECT_WEAPON_STEPS_HEAVY_QUICK   6 /* тяжелое оружие: навскидку    */
#define OBJECT_WEAPON_STEPS_HEAVY_AIMED   7 /* тяжелое оружие: прицельно    */
#define OBJECT_WEAPON_STEPS_HEAVY_RELOAD  5 /* тяжелое оружие: перезарядка  */

/* Описание подбираемого/бросаемого объекта (config/objects.cfg). */
typedef struct game_object_desc {
    char         name[OBJECT_NAME_MAX];     /* название                    */
    char         desc[OBJECT_DESC_LINES][OBJECT_DESC_MAX]; /* описание     */
    object_class cls;                       /* класс объекта               */
    int          max_count;  /* максимальное количество (стопка)            */
    int          count;      /* реальное количество (по умолчанию = max)    */
    int          damage;     /* повреждение за 1 выстрел (оружие)           */
    int          reload_turns; /* время перезарядки, ходов (оружие)         */
    int          magazine_size; /* размер магазина (оружие)                 */
    /* Стоимость операций с оружием в ШАГАХ персонажа (только оружие;
     * выстрел навскидку, прицельный выстрел и перезарядка). Это база
     * для бойца с серединой диапазонов Скорости и Морали; реальную
     * стоимость конкретного персонажа считает objects_action_steps.
     * Дефолт — по категории оружия из веса (см. OBJECT_WEAPON_STEPS_*),
     * конфиг — ключи steps_quick_shot/steps_aimed_shot/steps_reload. */
    int          steps_quick_shot; /* шагов на выстрел навскидку             */
    int          steps_aimed_shot; /* шагов на прицельный выстрел            */
    int          steps_reload;     /* шагов на перезарядку                   */
    float        weight_kg;  /* вес одной единицы, кг                       */
    /* --- инвентарь --- */
    int inventory_size_x; /* горизонтальный размер предмета в клетках        */
    int inventory_size_y; /* вертикальный размер предмета в клетках          */
    /* Картинка предмета в инвентаре — прямоугольник в img/hudimages.png
     * (клетки сетки 32x32, размер inv_size_x x inv_size_y клеток;
     * конфиг — ключи inv_img_row/inv_img_col), пиксели.
     * Большой тайл предмета 128x128 в том же атласе — прямоугольник
     * hud_img_* (конфиг — ключи hud_img_row/hud_img_col); hud_img_w == 0
     * означает, что большого тайла у предмета нет. */
    int inv_img_x, inv_img_y, inv_img_w, inv_img_h;
    int hud_img_x, hud_img_y, hud_img_w, hud_img_h;
} game_object_desc;

/* Фракция (тип персонажа); названия и флаг player — в config/objects.cfg. */
typedef enum {
    CHAR_FACTION_SPETSNAZ = 0, /* Подразделение "Спецназ-9" — игрок  */
    CHAR_FACTION_REBELS,       /* Повстанцы и террористы — CPU       */
    CHAR_FACTION_CYBORGS,      /* Киборги и роботы — CPU             */
    CHAR_FACTION_COUNT
} char_faction;

/* Пол персонажа. */
enum { CHAR_SEX_MALE = 0, CHAR_SEX_FEMALE, CHAR_SEX_COUNT };

/* Выбранный параметр в окне параметров (клавиша P): порядок совпадает
 * с порядком строк в окне; CHAR_PARAM_COMMANDER выбирается кликом и
 * переключается, клавишами +/- не меняется. */
typedef enum {
    CHAR_PARAM_SPEED = 0,
    CHAR_PARAM_ENDURANCE,
    CHAR_PARAM_ACCURACY,
    CHAR_PARAM_MORALE,
    CHAR_PARAM_HEALTH,
    CHAR_PARAM_ARMOR,
    CHAR_PARAM_COMMANDER,
    CHAR_PARAM_COUNT
} char_param;

/* Состояние персонажа для выбора тайла 128x128 (img/hudimages.png):
 * полное здоровье, частичное, нулевое (мертв). */
typedef enum {
    CHAR_TILE_FULL = 0,
    CHAR_TILE_DAMAGED,
    CHAR_TILE_DEAD,
    CHAR_TILE_STATE_COUNT
} char_tile_state;

/* Описание персонажа (секция {characterN} в config/objects.cfg). */
typedef struct character_desc {
    char         name[OBJECT_NAME_MAX]; /* имя                          */
    int          age;                   /* возраст                      */
    int          sex;                   /* CHAR_SEX_*                   */
    char_faction faction;               /* фракция (тип персонажа)      */
    int          is_player;             /* 1 — управляется игроком      */
    int          vis_range;             /* дальность видимости: радиус круга
                                         * (элементов карты), который раскрывается
                                         * вокруг персонажа ("туман войны")     */
    map_char_stats stats;               /* боевые параметры (Rebel Star DOS) */
} character_desc;

/* Загружает описания из config/objects.cfg: объекты ({objectN}), фракции
 * ({char_typeN}) и персонажей ({characterN}). Файл должен быть в UTF-8.
 * При отсутствии файла описания не загружаются (остаются встроенные
 * названия фракций), возвращается -1; 0 при успехе. */
int objects_load(const char *cfg_path);

/* Число загруженных описаний объектов и доступ к описанию (index с 0). */
int objects_desc_count(void);
const game_object_desc *objects_desc(int index);

/* Число загруженных персонажей и доступ к описанию (index с 0). */
int objects_character_count(void);
const character_desc *objects_character(int index);

/* Название фракции (Windows-1251) и флаг управления игроком. */
const char *objects_faction_name(char_faction faction);
int         objects_faction_is_player(char_faction faction);

/* Дефолтные боевые параметры персонажа фракции при постановке на карту
 * в редакторе: случайные значения в диапазонах Rebel Star DOS — для
 * обычных бойцов и командиров (флаг commander) фракций "Спецназ-9" и
 * повстанцев, для роботов — свой набор (флаг игнорируется).
 * Здоровье из результата записывается и в max_health (см. map_object). */
void objects_faction_default_stats(char_faction faction, int commander,
                                   map_char_stats *out);

/* Число шагов персонажа за игровой ход (механика Rebel Star DOS): база —
 * Скорость, поправка на Выносливость (множитель 0.5..1.0) и штраф за вес
 * снаряжения (1 шаг за каждые 10 кг). Минимум — 1 шаг. */
int objects_char_steps(const map_char_stats *st, float weight_kg);

/* Реальное число шагов персонажа на действие с базовой стоимостью
 * base_steps (шаги для эталонного бойца с серединой диапазонов
 * Скорости и Морали — по 50): стрельба навскидку, прицельный выстрел,
 * перезарядка оружия и т.п. (механика Rebel Star DOS: чем выше
 * реакция бойца, тем быстрее он действует; боец с низкой моралью
 * суетится и тратит больше времени). Скорость уменьшает стоимость
 * (множитель 1.5 при 0 .. 0.5 при 100), низкая Мораль увеличивает
 * (1.25 при 0 .. 0.75 при 100); при 50/50 стоимость равна base_steps.
 * base_steps <= 0 -> 0 (действие бесплатно/не задано); st == NULL ->
 * base_steps без поправок; результат не меньше 1 при base_steps >= 1. */
int objects_action_steps(const map_char_stats *st, int base_steps);

/* Координаты тайла персонажа фракции 128x128 в img/hudimages.png для
 * состояния st (полное/частичное/нулевое здоровье) — в пикселях атласа
 * (левый верхний угол). 0 при успехе, -1 если координаты не заданы. */
int objects_faction_hud_img(char_faction faction, char_tile_state st,
                            int *x, int *y);

#endif /* OBJECTS_H */
