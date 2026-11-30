/*
 * inventory_ui.c — окно инвентаря: см. inventory_ui.h.
 *
 * Отрисовка: типовое окно (ui.h), слева сетка инвентаря 15x15 (рамки
 * ячеек) и слот основного оружия под ней, справа (если передан второй
 * инвентарь) — сетка "Предметы на земле"; картинки предметов — из
 * атласа img/hudimages.png (прямоугольники inv_img_* из
 * config/objects.cfg, повернутые предметы рисуются повернутыми), слот
 * основного оружия — большим тайлом hud_img_* 128x128.
 * Перетаскивание предметов мышью по правилам классических инвентарей
 * (см. inventory_ui.h): внутри одной сетки, между инвентарем и сеткой
 * земли (перенос между инвентарями — inventory_transfer из inventory.h)
 * и в поле основного оружия.
 */
#include <stdio.h>
#include <string.h>

#include "portable_posix.h"
#include "utf8_win1251.h"
#include "font.h"
#include "ui.h"
#include "objects.h"
#include "inventory.h"
#include "inventory_ui.h"

/* --- геометрия окна (пересчитывается от размеров экрана) --- */
#define INV_PAD      12  /* внутренние поля окна                        */
#define INV_TITLE_H  40  /* высота заголовка                            */
#define INV_WP_H     88  /* высота области основного оружия             */
#define INV_GAP      12  /* промежуток между сеткой и областью оружия   */
#define INV_CELL_MIN 16  /* минимальный размер ячейки сетки, пикселей   */
#define INV_GND_GAP  32  /* промежуток между сетками (инвентарь/земля)  */

static inventory *g_inv = NULL;    /* чей инвентарь открыт               */
static inventory *g_ground = NULL; /* "Предметы на земле" (NULL — нет)   */
static const plat_image *g_atlas = NULL; /* атлас тайлов для картинок    */
static int g_win_x, g_win_y, g_win_w, g_win_h;

/* --- хуки подбора и сообщение внизу окна (основная игра) --- */
static int  (*g_can_pickup)(void) = NULL; /* 1 — подбор разрешен          */
static void (*g_on_picked)(void) = NULL;  /* предмет подобран             */
static char g_msg[96];             /* сообщение внизу окна (Win-1251)    */
static char g_txt_no_steps[64];    /* "Нет шагов: предмет не поднят"     */

/* --- перетаскивание предмета --- */
static int  g_drag = 0;            /* идет перетаскивание                */
static inventory_item *g_drag_item = NULL;
static int g_drag_ground = 0;      /* 1 — предмет взят с земли           */
static int g_drag_col, g_drag_row, g_drag_rot; /* прежнее место          */
static int g_drag_mx, g_drag_my;   /* курсор в пикселях                  */

/* --- строки интерфейса (Windows-1251) --- */
static char g_txt_title[32];        /* "Инвентарь"                       */
static char g_txt_ground[48];       /* "Предметы на земле"               */
static char g_txt_empty[16];        /* "Пусто"                           */
static char g_txt_no_weapon[48];    /* "Основное оружие не выбрано"      */
static char g_fmt_mag[48];          /* "Магазин: %d/%d"                  */
static int  g_strings_ready = 0;

static void init_strings(void)
{
    utf8_to_win1251("Инвентарь", g_txt_title, sizeof(g_txt_title));
    utf8_to_win1251("Предметы на земле", g_txt_ground, sizeof(g_txt_ground));
    utf8_to_win1251("Пусто", g_txt_empty, sizeof(g_txt_empty));
    utf8_to_win1251("Основное оружие не выбрано",
                    g_txt_no_weapon, sizeof(g_txt_no_weapon));
    utf8_to_win1251("Магазин: %d/%d", g_fmt_mag, sizeof(g_fmt_mag));
    utf8_to_win1251("Нет шагов: предмет не поднят",
                    g_txt_no_steps, sizeof(g_txt_no_steps));
    g_strings_ready = 1;
}

/* ------------------------------------------------------------- раскладка */

void inventory_ui_get_layout(inventory_ui_layout *out,
                         int x, int y, int w, int h)
{
    if (!out)
        return;
    out->win_x = x;
    out->win_y = y;
    out->win_w = w;
    out->win_h = h;

    /* ячейка ограничена высотой (сетка + слот оружия) и шириной своей
     * сетки: при двух сетках ширина окна делится между ними пополам
     * (плюс промежуток) */
    int avail_h = h - INV_TITLE_H - INV_WP_H - INV_GAP - INV_PAD;
    int has_ground = g_ground != NULL;   /* второй инвентарь открыт        */
    int per_grid_w = has_ground ? (w - 2 * INV_PAD - INV_GND_GAP) / 2
                                : (w - 2 * INV_PAD);
    int cell = per_grid_w < avail_h ? per_grid_w : avail_h;
    cell /= INVENTORY_SIZE;
    if (cell < INV_CELL_MIN)
        cell = INV_CELL_MIN;

    out->has_ground = has_ground;
    out->cell = cell;
    out->grid_px = cell * INVENTORY_SIZE;

    /* группа сеток центрируется в окне: [инвентарь][промежуток][земля] */
    int total = out->grid_px * (has_ground ? 2 : 1) +
                (has_ground ? INV_GND_GAP : 0);
    out->grid_x = x + (w - total) / 2;
    out->grid_y = y + INV_TITLE_H;
    out->gnd_x = out->grid_x + out->grid_px + INV_GND_GAP;
    out->gnd_y = out->grid_y;
    out->wp_x = out->grid_x;
    out->wp_y = out->grid_y + out->grid_px + INV_GAP;
    out->wp_w = out->grid_px;
    out->wp_h = INV_WP_H;
}

/* Клетка сетки с левым верхним углом (gx,gy) под пикселем (mx,my)
 * или -1, если мимо. */
static int cell_at_px(const inventory_ui_layout *lay, int gx, int gy,
                      int mx, int my, int *col, int *row)
{
    int c = (mx - gx) / lay->cell;
    int r = (my - gy) / lay->cell;
    if (mx < gx || my < gy ||
        c < 0 || r < 0 || c >= INVENTORY_SIZE || r >= INVENTORY_SIZE)
        return 0;
    *col = c;
    *row = r;
    return 1;
}

/* Клетка сетки инвентаря под пикселем (mx,my). */
static int cell_at(const inventory_ui_layout *lay, int mx, int my,
                   int *col, int *row)
{
    return cell_at_px(lay, lay->grid_x, lay->grid_y, mx, my, col, row);
}

/* Клетка сетки "Предметы на земле" под пикселем (mx,my). */
static int gcell_at(const inventory_ui_layout *lay, int mx, int my,
                    int *col, int *row)
{
    if (!lay->has_ground)
        return 0;
    return cell_at_px(lay, lay->gnd_x, lay->gnd_y, mx, my, col, row);
}

static int point_in(int mx, int my, int x, int y, int w, int h)
{
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

/* Якорь предмета в сетке (первая его ячейка) или -1. */
static void item_anchor(const inventory *inv, const inventory_item *it,
                        int *col, int *row)
{
    *col = -1;
    *row = -1;
    for (int r = 0; r < INVENTORY_SIZE && *col < 0; r++)
        for (int c = 0; c < INVENTORY_SIZE; c++)
            if (inv->items_places[r][c] == it) {
                *col = c;
                *row = r;
                break;
            }
}

/* ------------------------------------------------------------- окно */

int inventory_ui_is_open(void)
{
    return g_inv != NULL;
}

void inventory_ui_open(inventory *inv, inventory *ground,
                       const plat_image *atlas,
                       int x, int y, int w, int h)
{
    if (!inv)
        return;
    if (!g_strings_ready)
        init_strings();
    g_inv = inv;
    g_ground = ground;
    g_atlas = atlas;
    g_win_x = x;
    g_win_y = y;
    g_win_w = w;
    g_win_h = h;
    g_drag = 0;
    g_drag_item = NULL;
    g_drag_ground = 0;
}

void inventory_ui_set_pickup_hooks(int (*can_pickup)(void),
                                   void (*on_picked)(void))
{
    g_can_pickup = can_pickup;
    g_on_picked = on_picked;
}

void inventory_ui_set_message(const char *msg_win1251)
{
    if (!msg_win1251 || !*msg_win1251) {
        g_msg[0] = '\0';
        return;
    }
    snprintf(g_msg, sizeof(g_msg), "%s", msg_win1251);
}

const char *inventory_ui_message(void)
{
    return g_msg[0] ? g_msg : NULL;
}

void inventory_ui_close(void)
{
    if (!g_inv)
        return;
    if (g_drag && g_drag_item) {
        /* перетаскивание прервано — предмет возвращается на место
         * в свою сетку (инвентаря или земли) */
        inventory_move(g_drag_ground ? g_ground : g_inv, g_drag_item,
                       g_drag_col, g_drag_row, g_drag_rot);
    }
    g_drag = 0;
    g_drag_item = NULL;
    g_drag_ground = 0;
    g_inv = NULL;
    g_ground = NULL;
    g_atlas = NULL;
    g_msg[0] = '\0';   /* сообщение внизу окна не переживает закрытие */
}

/* ------------------------------------------------------------- мышь */

/* Начало перетаскивания предмета it из инвентаря src (его прежнее место
 * ищется в сетке); from_ground — предмет взят с сетки земли. */
static void drag_begin(inventory *src, inventory_item *it, int from_ground)
{
    int col, row;
    item_anchor(src, it, &col, &row);
    if (col < 0)
        return; /* предмет не в сетке — тащить нечего            */
    g_drag = 1;
    g_drag_item = it;
    g_drag_ground = from_ground;
    g_drag_col = col;
    g_drag_row = row;
    g_drag_rot = it->rotated;
    inventory_unlink(src, it); /* снимаем со старого места          */
    plat_mouse_pos(&g_drag_mx, &g_drag_my);
}

/* Инвентарь-источник перетаскиваемого предмета. */
static inventory *drag_source(void)
{
    return g_drag_ground ? g_ground : g_inv;
}

/* Возврат предмета на прежнее место в источник (перетаскивание отменено). */
static void drag_return(void)
{
    inventory_move(drag_source(), g_drag_item,
                   g_drag_col, g_drag_row, g_drag_rot);
}

/* Завершение перетаскивания: определяем ячейку под курсором и судьбу
 * предмета (положить / перенести между сетками / сделать основным
 * оружием / вернуть на место). */
static void drag_finish(void)
{
    if (!g_drag || !g_drag_item || !g_drag_item->proto ||
        (!g_inv && !g_ground)) {
        g_drag = 0;
        g_drag_item = NULL;
        g_drag_ground = 0;
        return;
    }

    inventory_ui_layout lay;
    inventory_ui_get_layout(&lay, g_win_x, g_win_y, g_win_w, g_win_h);
    int mx = g_drag_mx, my = g_drag_my;
    int col, row;

    /* --- 1. клетка сетки инвентаря --- */
    if (cell_at(&lay, mx, my, &col, &row)) {
        if (g_drag_ground) {
            /* предмет с земли переносится в инвентарь: подбор стоит шаг
             * персонажа — хук can_pickup решает, разрешен ли он (в ос-
             * новной игре — остались ли шаги); запрещенный подбор ос-
             * тавляет предмет на земле и показывает сообщение внизу
             * окна. Сам перенос: пробуем клетку под курсором (текущий
             * угол, затем поперечный), потом первое свободное место;
             * совсем нет места — предмет возвращается на землю (на
             * прежнюю клетку), шаг за неудавшийся подбор не тратится */
            if (g_can_pickup && !g_can_pickup()) {
                drag_return();
                inventory_ui_set_message(g_txt_no_steps);
            } else if (inventory_transfer(g_inv, NULL, g_ground,
                                          g_drag_item, col, row,
                                          g_drag_item->rotated) == 0 ||
                       inventory_transfer(g_inv, NULL, g_ground,
                                          g_drag_item, col, row,
                                          g_drag_item->rotated ? 0 : 1) == 0 ||
                       inventory_transfer_find(g_inv, NULL, g_ground,
                                               g_drag_item,
                                               NULL, NULL, NULL) == 0) {
                /* предмет переложен в инвентарь */
                if (g_on_picked)
                    g_on_picked();
            } else {
                drag_return();
            }
        } else {
            /* перемещение внутри инвентаря: пробуем оба угла, иначе
             * предмет возвращается в старую ячейку */
            int rot = g_drag_item->rotated;
            int sx, sy;
            inventory_item_size(g_drag_item, &sx, &sy);
            if (inventory_fits(g_inv, col, row, sx, sy, g_drag_item)) {
                inventory_move(g_inv, g_drag_item, col, row, rot);
            } else if (inventory_fits(g_inv, col, row, sy, sx,
                                      g_drag_item)) {
                /* помещается только поперек — кладем с поворотом */
                inventory_move(g_inv, g_drag_item, col, row,
                               rot ? 0 : 1);
            } else {
                drag_return();
            }
        }
        g_drag = 0;
        g_drag_item = NULL;
        g_drag_ground = 0;
        return;
    }

    /* --- 2. область основного оружия --- */
    if (point_in(mx, my, lay.wp_x, lay.wp_y, lay.wp_w, lay.wp_h) &&
        g_drag_item->proto->cls == OBJ_CLASS_WEAPON) {
        if (g_drag_ground) {
            /* оружие с земли: подбор тоже стоит шаг (как и перенос в
             * клетку инвентаря); переносится в инвентарь на первое
             * свободное место и назначается основным; нет шагов или
             * места — возвращается на землю */
            inventory_item *new_it = NULL;
            if (g_can_pickup && !g_can_pickup()) {
                drag_return();
                inventory_ui_set_message(g_txt_no_steps);
            } else if (inventory_transfer_find(g_inv, &new_it,
                                               g_ground, g_drag_item,
                                               NULL, NULL, NULL) == 0) {
                g_inv->selected_weapon = new_it;
                if (g_on_picked)
                    g_on_picked();
            } else {
                drag_return();
            }
        } else {
            /* предмет остается на своем месте в сетке, ссылка
             * основного оружия переключается на него */
            inventory_move(g_inv, g_drag_item,
                           g_drag_col, g_drag_row, g_drag_rot);
            g_inv->selected_weapon = g_drag_item;
        }
        g_drag = 0;
        g_drag_item = NULL;
        g_drag_ground = 0;
        return;
    }

    /* --- 3. клетки сетки "Предметы на земле" --- */
    if (gcell_at(&lay, mx, my, &col, &row)) {
        if (g_drag_ground) {
            /* перемещение внутри сетки земли (класть обратно в
             * инвентарь предмет, взятый с земли, не требуется — он и
             * так остался на земле, запись в g_ground не удалялась) */
            int rot = g_drag_item->rotated;
            int sx, sy;
            inventory_item_size(g_drag_item, &sx, &sy);
            if (inventory_fits(g_ground, col, row, sx, sy, g_drag_item))
                inventory_move(g_ground, g_drag_item, col, row, rot);
            else if (inventory_fits(g_ground, col, row, sy, sx,
                                    g_drag_item))
                inventory_move(g_ground, g_drag_item, col, row,
                               rot ? 0 : 1);
            else
                drag_return();
        } else {
            /* предмет из инвентаря выбрасывается на землю: в клетку под
             * курсором (любой из двух углов), иначе на первое место,
             * где помещается; совсем нет места — возвращается в
             * инвентарь */
            int rot = g_drag_item->rotated;
            int sx, sy;
            inventory_item_size(g_drag_item, &sx, &sy);
            if (inventory_transfer(g_ground, NULL, g_inv, g_drag_item,
                                   col, row, rot) == 0 ||
                inventory_transfer(g_ground, NULL, g_inv, g_drag_item,
                                   col, row, rot ? 0 : 1) == 0 ||
                inventory_transfer_find(g_ground, NULL, g_inv,
                                        g_drag_item,
                                        NULL, NULL, NULL) == 0) {
                /* выброшен на землю */
            } else {
                drag_return();
            }
        }
        g_drag = 0;
        g_drag_item = NULL;
        g_drag_ground = 0;
        return;
    }

    /* --- 4. вне обеих сеток и области оружия --- */
    if (g_ground) {
        /* основная игра: предмет возвращается на прежнее место
         * (выбрасывание на землю — только на сетку "Предметы на
         * земле", чтобы предмет не пропадал от случайного клика) */
        drag_return();
    } else {
        /* редактор: вытащен за пределы инвентаря — удаляется из
         * инвентаря */
        inventory_remove(g_inv, g_drag_item);
    }
    g_drag = 0;
    g_drag_item = NULL;
    g_drag_ground = 0;
}

void inventory_ui_process_mouse(int left_pressed, int left_released,
                                int left_down)
{
    (void)left_down;
    if (!g_inv)
        return;

    if (g_drag) {
        plat_mouse_pos(&g_drag_mx, &g_drag_my);
        if (left_released)
            drag_finish();
        return;
    }

    if (!left_pressed)
        return;

    inventory_ui_layout lay;
    inventory_ui_get_layout(&lay, g_win_x, g_win_y, g_win_w, g_win_h);
    int mx, my;
    plat_mouse_pos(&mx, &my);

    int col, row;
    if (cell_at(&lay, mx, my, &col, &row)) {
        inventory_item *it = inventory_item_at(g_inv, col, row);
        if (it && it->proto)
            drag_begin(g_inv, it, 0);
        return;
    }

    /* клик по области основного оружия: тащим выбранный предмет,
     * если это оружие и оно лежит в сетке */
    if (point_in(mx, my, lay.wp_x, lay.wp_y, lay.wp_w, lay.wp_h) &&
        g_inv->selected_weapon && g_inv->selected_weapon->proto) {
        drag_begin(g_inv, g_inv->selected_weapon, 0);
        return;
    }

    /* клик по сетке "Предметы на земле": тащим предмет с земли */
    if (gcell_at(&lay, mx, my, &col, &row)) {
        inventory_item *it = inventory_item_at(g_ground, col, row);
        if (it && it->proto)
            drag_begin(g_ground, it, 1);
        return;
    }
}

/* ------------------------------------------------------------- отрисовка */

/* Картинка предмета в пикселях атласа. Предмет, положенный в сетку
 * с поворотом, рисуется повернутым на 90 градусов (прямоугольные
 * картинки поворачиваются, квадратные рисуются как есть). */
static void draw_item_image(const inventory_item *it,
                            int x, int y, int w, int h)
{
    if (!g_atlas || !it || !it->proto)
        return;
    const game_object_desc *d = it->proto;
    int rot = (it->rotated && d->inv_img_w != d->inv_img_h) ? 1 : 0;
    plat_draw_image_rot(g_atlas, d->inv_img_x, d->inv_img_y,
                        d->inv_img_w, d->inv_img_h, x, y, w, h, rot);
}

/* Большой тайл предмета 128x128 (img/hudimages.png) в квадрат size x size;
 * если большого тайла у предмета нет, ничего не рисует. */
static void draw_item_hud_tile(const inventory_item *it,
                               int x, int y, int size)
{
    if (!g_atlas || !it || !it->proto || it->proto->hud_img_w <= 0)
        return;
    const game_object_desc *d = it->proto;
    plat_draw_image(g_atlas, d->hud_img_x, d->hud_img_y,
                    d->hud_img_w, d->hud_img_h, x, y, size, size);
}

/* Сетка (рамки ячеек) с предметами: якорь — ячейка, у которой ни левый,
 * ни верхний сосед не занят тем же предметом; у стопочных предметов в
 * углу картинки рисуется количество. */
static void draw_grid_and_items(const inventory *inv,
                                int gx, int gy, int cell)
{
    int sh = plat_screen_height();

    for (int r = 0; r < INVENTORY_SIZE; r++)
        for (int c = 0; c < INVENTORY_SIZE; c++)
            plat_draw_rect_frame(gx + c * cell, gy + r * cell,
                                 cell, cell, 80, 80, 100);

    for (int r = 0; r < INVENTORY_SIZE; r++) {
        for (int c = 0; c < INVENTORY_SIZE; c++) {
            inventory_item *it = inv->items_places[r][c];
            if (!it || !it->proto)
                continue;
            if (c > 0 && inv->items_places[r][c - 1] == it)
                continue;
            if (r > 0 && inv->items_places[r - 1][c] == it)
                continue;
            int sx, sy;
            inventory_item_size(it, &sx, &sy);
            int px = gx + c * cell;
            int py = gy + r * cell;
            draw_item_image(it, px, py, sx * cell, sy * cell);

            /* количество у стопочных предметов — в углу картинки */
            if (it->proto->max_count > 1 && it->count > 1) {
                char num[16];
                snprintf(num, sizeof(num), "%d", it->count);
                float size = 0.014f;
                int tw = string_width(num, size);
                draw_string(num, px + sx * cell - tw - 2,
                            py + sy * cell - (int)(size * (float)sh) - 2,
                            size);
            }
        }
    }
}

/* Сетка "Предметы на земле": рамки, предметы; пустая сетка подписана
 * "Пусто". */
static void draw_ground_grid(const inventory_ui_layout *lay)
{
    draw_grid_and_items(g_ground, lay->gnd_x, lay->gnd_y, lay->cell);

    if (inventory_used_count(g_ground) == 0) {
        int tw = string_width(g_txt_empty, 0.02f);
        int sh = plat_screen_height();
        draw_string(g_txt_empty,
                    lay->gnd_x + (lay->grid_px - tw) / 2,
                    lay->gnd_y + (lay->grid_px - (int)(0.02f * sh)) / 2,
                    0.02f);
    }
}

static void draw_weapon_slot(const inventory_ui_layout *lay)
{
    int sh = plat_screen_height();

    plat_draw_rect_frame(lay->wp_x, lay->wp_y, lay->wp_w, lay->wp_h,
                         150, 150, 175);

    inventory_item *w = g_inv->selected_weapon;
    if (!w || !w->proto) {
        draw_string(g_txt_no_weapon, lay->wp_x + 16,
                    lay->wp_y + lay->wp_h / 2 - 10, 0.016f);
        return;
    }

    /* большой тайл выбранного оружия слева, название и магазин — справа;
     * если большого тайла нет — картинка предмета из инвентаря */
    int img = (int)(0.55f * (float)lay->wp_h);
    int ix = lay->wp_x + 12;
    int iy = lay->wp_y + (lay->wp_h - img) / 2;
    if (w->proto->hud_img_w > 0)
        draw_item_hud_tile(w, ix, iy, img);
    else
        draw_item_image(w, ix, iy, img, img);

    int tx = lay->wp_x + 12 + img + 16;
    draw_string(w->proto->name, tx, lay->wp_y + 14, 0.017f);
    if (w->proto->cls == OBJ_CLASS_WEAPON) {
        char buf[64];
        snprintf(buf, sizeof(buf), g_fmt_mag,
                 w->ammo_loaded, w->proto->magazine_size);
        draw_string(buf, tx, lay->wp_y + 14 + (int)(0.017f * (float)sh) + 6,
                    0.015f);
    }
    if (w->proto->max_count > 1) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%d", w->count);
        draw_string(buf, tx, lay->wp_y + 14 + 2 * ((int)(0.017f * (float)sh) + 6),
                    0.015f);
    }
}

void inventory_ui_draw(void)
{
    if (!g_inv)
        return;

    inventory_ui_layout lay;
    inventory_ui_get_layout(&lay, g_win_x, g_win_y, g_win_w, g_win_h);

    ui_window_draw(lay.win_x, lay.win_y, lay.win_w, lay.win_h);
    draw_string(g_txt_title, lay.grid_x, lay.win_y + 10, 0.017f);
    if (lay.has_ground)
        draw_string(g_txt_ground, lay.gnd_x, lay.win_y + 10, 0.017f);

    draw_grid_and_items(g_inv, lay.grid_x, lay.grid_y, lay.cell);
    if (lay.has_ground)
        draw_ground_grid(&lay);
    draw_weapon_slot(&lay);

    /* перетаскиваемый предмет: под курсором; над любой из сеток
     * показывается привязка к ячейке с рамкой — зеленой, если габариты
     * помещаются, красной — если нет */
    if (g_drag && g_drag_item && g_drag_item->proto) {
        int sx, sy;
        inventory_item_size(g_drag_item, &sx, &sy);
        int col, row, px, py;
        unsigned char cr = 90, cg = 230, cb = 90;
        if (cell_at(&lay, g_drag_mx, g_drag_my, &col, &row)) {
            px = lay.grid_x + col * lay.cell;
            py = lay.grid_y + row * lay.cell;
            if (!inventory_fits(g_inv, col, row, sx, sy, g_drag_item) &&
                !inventory_fits(g_inv, col, row,
                                sy, sx, g_drag_item)) {
                cr = 255; cg = 80; cb = 80; /* не помещается        */
            }
        } else if (lay.has_ground &&
                   gcell_at(&lay, g_drag_mx, g_drag_my, &col, &row)) {
            px = lay.gnd_x + col * lay.cell;
            py = lay.gnd_y + row * lay.cell;
            if (!inventory_fits(g_ground, col, row, sx, sy,
                                g_drag_item) &&
                !inventory_fits(g_ground, col, row,
                                sy, sx, g_drag_item)) {
                cr = 255; cg = 80; cb = 80; /* не помещается        */
            }
        } else {
            px = g_drag_mx - (sx * lay.cell) / 2;
            py = g_drag_my - (sy * lay.cell) / 2;
        }
        draw_item_image(g_drag_item, px, py, sx * lay.cell, sy * lay.cell);
        plat_draw_rect_frame(px, py, sx * lay.cell, sy * lay.cell,
                             cr, cg, cb);
    }

    /* сообщение внизу окна (остаток шагов, отказ в подборе и т.п.):
     * по центру нижнего края окна, с красной рамкой-подчеркиванием */
    if (g_msg[0]) {
        int sh = plat_screen_height();
        float size = 0.016f;
        int tw = string_width(g_msg, size);
        int ty = lay.win_y + lay.win_h - (int)(size * (float)sh) - 10;
        int tx = lay.win_x + (lay.win_w - tw) / 2;
        draw_string(g_msg, tx, ty, size);
        plat_draw_rect_frame(tx - 8, ty - 4, tw + 16,
                             (int)(size * (float)sh) + 8, 255, 80, 80);
    }
}
