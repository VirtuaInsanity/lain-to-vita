/* Map the four navigable columns to the visible half of the ring. */
#include "site_nav.h"
static const int offsets[4] = {1, 0, 7, 6};
static const int rows[3][3] = {{0, 1, 2}, {1, 0, 2}, {2, 1, 0}};
static const int cols[4][4] = {{0, 1, 2, 3}, {1, 0, 2, 3}, {2, 1, 3, 0}, {3, 2, 1, 0}};
int site_nav_slot(SiteNav n) {
    return (2 - n.row) * 8 + (n.segment + offsets[n.col]) % 8;
}
static int valid(unsigned site, SiteNav n) {
    return site < 2 && n.floor >= 1 && n.floor <= (site ? 13 : 22) && n.segment >= 0 &&
           n.segment < 8 && n.row >= 0 && n.row < 3 && n.col >= 0 && n.col < 4;
}
const SiteNode *site_nav_node(const SiteCatalog *c, const SiteProgress *p, unsigned site,
                              SiteNav n) {
    if (!valid(site, n))
        return 0;
    const SiteNode *v = site_at(c, site, (unsigned)n.floor, (unsigned)site_nav_slot(n));
    return site_visible(v, p) ? v : 0;
}
static void move(SiteNav *n, enum SiteDir d) {
    if (d == NAV_LEFT)
        n->segment = (n->segment + 1) % 8;
    else if (d == NAV_RIGHT)
        n->segment = (n->segment + 7) % 8;
    else
        n->floor += d == NAV_UP ? 1 : -1;
}
static int search(const SiteCatalog *c, const SiteProgress *p, unsigned site, SiteNav *n,
                  enum SiteDir d, int moved) {
    if (!valid(site, *n))
        return 0;
    SiteNav q = *n;
    if (d == NAV_LEFT || d == NAV_RIGHT) {
        int sign = d == NAV_LEFT ? -1 : 1, start = n->col + sign;
        if (moved) {
            sign = -sign;
            start = sign > 0 ? 0 : 3;
        }
        for (int col = start; col >= 0 && col < 4; col += sign)
            for (unsigned r = 0; r < 3; r++) {
                q.col = col;
                q.row = rows[n->row][r];
                if (site_nav_node(c, p, site, q)) {
                    *n = q;
                    return 1;
                }
            }
    } else {
        /* Upstream matrix rows increase downwards; next floor starts at opposite edge. */
        int sign = d == NAV_UP ? -1 : 1, start = n->row + sign;
        if (moved)
            start = sign < 0 ? 2 : 0;
        for (int row = start; row >= 0 && row < 3; row += sign)
            for (unsigned col = 0; col < 4; col++) {
                q.row = row;
                q.col = cols[n->col][col];
                if (site_nav_node(c, p, site, q)) {
                    *n = q;
                    return 1;
                }
            }
    }
    return 0;
}
int site_nav_move(const SiteCatalog *c, const SiteProgress *p, unsigned site, SiteNav *n,
                  enum SiteDir d, int immediate) {
    if (!n || !valid(site, *n) || (unsigned)d > (unsigned)NAV_DOWN)
        return 0;
    SiteNav q = *n;
    const SiteNode *initial = site_nav_node(c, p, site, q);
    int horizontal = d == NAV_LEFT || d == NAV_RIGHT;
    if (!(horizontal && immediate) && search(c, p, site, &q, d, 0)) {
        *n = q;
        return 1;
    }
    move(&q, d);
    if (!valid(site, q))
        return 0;
    if (search(c, p, site, &q, d, 1)) {
        *n = q;
        return 1;
    }
    if (!horizontal || !initial || immediate) {
        *n = q;
        return 1;
    }
    return 0;
}
void site_nav_floor(const SiteCatalog *c, const SiteProgress *p, unsigned site, SiteNav *n,
                    int target) {
    if (!n || target < 1 || target > (site ? 13 : 22))
        return;
    n->floor = target;
    n->row = 2;
    n->col = 0;
    SiteNav q = *n;
    for (int row = 2; row >= 0; row--)
        for (int col = 0; col < 4; col++) {
            q.row = row;
            q.col = col;
            if (site_nav_node(c, p, site, q)) {
                *n = q;
                return;
            }
        }
}
/* PS1 Jump To: keep the selected location on the new level; if empty,
   inspect its column first, then columns to the left/right by increasing
   distance. Original rows count bottom->top, native rows top->bottom.
   For neighboring columns the PS1 checks only same row and +/- one. */
int site_nav_jump(const SiteCatalog *c, const SiteProgress *p, unsigned site, SiteNav *n,
                  int target) {
    if (!n || !valid(site, *n) || target < 1 || target > (site ? 13 : 22) || target == n->floor ||
        target > n->floor + 5 || target < n->floor - 5)
        return 0;
    SiteNav q = *n;
    q.floor = target;
    if (site_nav_node(c, p, site, q)) {
        *n = q;
        return 1;
    }
    static const int sub[4] = {-1, 1, -2, 2};
    for (unsigned i = 0; i < 4; ++i) {
        SiteNav v = q;
        v.row += sub[i];
        if (site_nav_node(c, p, site, v)) {
            *n = v;
            return 1;
        }
    }
    for (int dist = 1; dist <= 3; ++dist)
        for (int sign = 1; sign >= -1; sign -= 2) {
            SiteNav v = q;
            v.col += dist * sign;
            for (unsigned j = 0; j < 3; ++j) {
                v.row = q.row + (j == 0 ? 0 : sub[j - 1]);
                if (site_nav_node(c, p, site, v)) {
                    *n = v;
                    return 1;
                }
            }
        }
    /* An entirely empty visible page is still a valid destination. */
    *n = q;
    return 1;
}
int site_nav_focus(SiteNav *n, int slot) {
    if (!n || slot < 0 || slot >= 24)
        return 0;
    for (int col = 0; col < 4; col++)
        if ((n->segment + offsets[col]) % 8 == slot % 8) {
            n->row = 2 - slot / 8;
            n->col = col;
            return 1;
        }
    return 0;
}

int site_nav_focus_touch(SiteNav *n, int slot) {
    if (!n || slot < 0 || slot >= 24)
        return 0;
    if (site_nav_focus(n, slot))
        return 1;
    /* Deltas 2/3 are left rear-side, 4/5 right rear-side.
       Rotate to the closest of the two genuinely front columns, so
       the selected item cannot stay directly behind Lain. */
    int delta = (slot % 8 - n->segment + 8) % 8;
    n->segment = (slot % 8 + (delta >= 4 ? 1 : 0)) % 8;
    return site_nav_focus(n, slot);
}
