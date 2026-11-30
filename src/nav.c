/*
 * nav.c — поиск пути на карте (см. nav.h).
 *
 * Алгоритм — поиск в ширину (BFS) по сетке карты: волна расходится из
 * стартовой ячейки во все 8 направлений с одинаковой ценой шага, пока
 * не достигнет цели или пока глубина не превысит max_steps. BFS дает
 * кратчайший путь; восстановление — по массиву предков.
 *
 * Обход ограничен квадратом со стороной 2*max_steps+1 вокруг стартовой
 * ячейки (все ячейки дальше по «шахматному» расстоянию недостижимы за
 * max_steps шагов), поэтому стоимость поиска не зависит от размера
 * карты целиком.
 *
 * Модуль работает только через структуры map.h (game_map) и не знает
 * ни о платформе, ни об игровом состоянии.
 */
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#include "nav.h"

/* 8 направлений шага: сначала 4 ортогональных, затем диагонали. */
static const int NAV_DIRS[8][2] = {
    { 0, -1 }, { 0, 1 }, { -1, 0 }, { 1, 0 },
    { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 }
};

/* Проходима ли ячейка (cx, cy): внутри карты, не блок запрета и не
 * запрещена пользовательским фильтром. */
static int nav_passable(const game_map *m, int cx, int cy,
                        nav_blocked_fn blocked, void *user)
{
    if (cx < 0 || cy < 0 || cx >= m->w || cy >= m->h)
        return 0;
    int cell = cy * m->w + cx;
    if (m->blocks[cell])
        return 0;
    if (blocked && blocked(m, cx, cy, user))
        return 0;
    return 1;
}

nav_path nav_find_path(const game_map *m, int sx, int sy, int tx, int ty,
                       int max_steps, nav_blocked_fn blocked, void *user)
{
    nav_path out;
    memset(&out, 0, sizeof(out));

    if (!m || m->w < 1 || m->h < 1)
        return out;                       /* карта пуста — пути нет     */
    if (sx < 0 || sy < 0 || sx >= m->w || sy >= m->h ||
        tx < 0 || ty < 0 || tx >= m->w || ty >= m->h)
        return out;                       /* точка вне карты            */
    if (sx == tx && sy == ty)
        return out;                       /* путь нулевой длины         */
    if (max_steps < 1)
        return out;                       /* запаса шагов нет           */
    if (max_steps > NAV_PATH_MAX)
        max_steps = NAV_PATH_MAX;         /* архитектурный предел пути  */

    /* квадрат обхода вокруг старта радиусом max_steps, пересеченный
     * с картой; координаты внутри него — box-local */
    int x0 = sx - max_steps, y0 = sy - max_steps;
    int x1 = sx + max_steps, y1 = sy + max_steps;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > m->w - 1) x1 = m->w - 1;
    if (y1 > m->h - 1) y1 = m->h - 1;
    int bw = x1 - x0 + 1;
    int bh = y1 - y0 + 1;
    int bn = bw * bh;

    /* цель вне квадрата обхода — дальше max_steps «шахматных» шагов от
     * старта, за бюджет шагов ее не достичь в принципе */
    if (tx < x0 || tx > x1 || ty < y0 || ty > y1)
        return out;

    unsigned short *dist = (unsigned short *)malloc((size_t)bn * 2);
    int *came = (int *)malloc((size_t)bn * sizeof(int));
    int *queue = (int *)malloc((size_t)bn * sizeof(int));
    if (!dist || !came || !queue) {
        free(dist);
        free(came);
        free(queue);
        return out;                       /* нет памяти — пути нет      */
    }
    memset(dist, 0xFF, (size_t)bn * 2);   /* 0xFFFF — ячейка не пройдена */

    int start = (sy - y0) * bw + (sx - x0);
    int target = (ty - y0) * bw + (tx - x0);
    dist[start] = 0;
    came[start] = -1;
    int qh = 0, qt = 0;
    queue[qt++] = start;
    int found = 0;

    while (qh < qt) {
        int cur = queue[qh++];
        if (cur == target) {
            found = 1;
            break;
        }
        int d = dist[cur];
        if (d >= max_steps)
            continue;                     /* дальше бюджет шагов не пускает */
        int cx = x0 + cur % bw;
        int cy = y0 + cur / bw;
        for (int k = 0; k < 8; k++) {
            int nx = cx + NAV_DIRS[k][0];
            int ny = cy + NAV_DIRS[k][1];
            if (nx < x0 || ny < y0 || nx > x1 || ny > y1)
                continue;                 /* вне квадрата обхода         */
            if (!nav_passable(m, nx, ny, blocked, user))
                continue;
            if (NAV_DIRS[k][0] != 0 && NAV_DIRS[k][1] != 0) {
                /* диагональ разрешена, только если обе ортогональные
                 * соседние ячейки проходимы (нельзя срезать угол) */
                if (!nav_passable(m, cx + NAV_DIRS[k][0], cy, blocked, user) ||
                    !nav_passable(m, cx, cy + NAV_DIRS[k][1], blocked, user))
                    continue;
            }
            int n = (ny - y0) * bw + (nx - x0);
            if (dist[n] != 0xFFFF)
                continue;                 /* ячейка уже пройдена         */
            dist[n] = (unsigned short)(d + 1);
            came[n] = cur;
            queue[qt++] = n;
        }
    }

    if (found) {
        /* восстановление пути от цели к старту; длина = dist[target] */
        int len = dist[target];
        int cur = target;
        for (int k = len - 1; k >= 0 && cur != start; k--) {
            out.steps[k][0] = (uint32_t)(x0 + cur % bw);
            out.steps[k][1] = (uint32_t)(y0 + cur / bw);
            cur = came[cur];
        }
        out.step_count = (uint8_t)len;
    }

    free(dist);
    free(came);
    free(queue);
    return out;
}
