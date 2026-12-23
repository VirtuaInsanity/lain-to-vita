/* A scripted reference driver exercising the same app, catalog, renderer,
   media conversion and persistence as the Vita entry point (no host audio). */
#include "app.h"
#include "render.h"
#include "archive.h"
#include "sound.h"
#include "pad_map.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint32_t pixels[LV_WIDTH * LV_HEIGHT];
static int ppm(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    fprintf(f, "P6\n%d %d\n255\n", LV_WIDTH, LV_HEIGHT);
    static unsigned char row[LV_WIDTH * 3];
    app_render(pixels, LV_WIDTH);
    for (int y = 0; y < LV_HEIGHT; y++) {
        for (int x = 0; x < LV_WIDTH; x++) {
            uint32_t c = pixels[y * LV_WIDTH + x];
            row[x * 3] = (unsigned char)c;
            row[x * 3 + 1] = (unsigned char)(c >> 8);
            row[x * 3 + 2] = (unsigned char)(c >> 16);
        }
        if (fwrite(row, 1, sizeof row, f) != sizeof row) {
            fclose(f);
            return 0;
        }
    }
    return !fclose(f);
}
int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: host ASSET_DIR SAVE_DIR (interactive stdin)\n");
        return 2;
    }
    if (!app_init(argv[1], argv[2])) {
        fprintf(stderr, "invalid content catalog: %s\n", app_startup_error());
        return 2;
    }
    PadGate pad = {0};
    char line[512];
    const char *keys[] = {"left", "right", "up", "down",   "confirm", "back",
                          "tri",  "l1",    "r1", "square", "start"};
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strcmp(line, "quit"))
            break;
        if (!strncmp(line, "tick ", 5)) {
            int ms = atoi(line + 5);
            if (ms < 0 || ms > 3600000)
                return 2;
            while (ms > 0) {
                int d = ms > 16 ? 16 : ms;
                app_tick(d);
                ms -= d;
            }
        } else if (!strncmp(line, "anim_seed ", 10))
            archive_anim_seed((uint32_t)strtoul(line + 10, NULL, 0));
        else if (!strcmp(line, "camera_tilt")) {
            printf("%.5f\n", archive_camera_tilt());
            fflush(stdout);
        } else if (!strcmp(line, "idle_anim")) {
            printf("%d\n", archive_anim_status());
            fflush(stdout);
        } else if (!strncmp(line, "idle_seed ", 10))
            archive_idle_seed((uint32_t)strtoul(line + 10, NULL, 0));
        else if (!strcmp(line, "title")) {
            char b[128];
            if (!archive_title_status(b, sizeof b))
                return 2;
            puts(b);
            fflush(stdout);
        } else if (!strcmp(line, "motion")) {
            char b[128];
            if (!archive_motion_status(b, sizeof b))
                return 2;
            puts(b);
            fflush(stdout);
        } else if (!strcmp(line, "nav")) {
            char b[128];
            if (!archive_nav_status(b, sizeof b))
                return 2;
            puts(b);
            fflush(stdout);
        } else if (!strcmp(line, "media")) {
            char b[128];
            if (!archive_media_status(b, sizeof b))
                return 2;
            puts(b);
            fflush(stdout);
        } else if (!strcmp(line, "status")) {
            char b[128];
            if (!archive_status(b, sizeof b))
                return 2;
            puts(b);
            fflush(stdout);
        } else if (!strcmp(line, "parts")) {
            printf("%d\n", archive_parts_status());
            fflush(stdout);
        } else if (!strcmp(line, "upgrade")) {
            printf("%d\n", archive_upgrade_status());
            fflush(stdout);
        } else if (!strcmp(line, "theme")) {
            printf("%d\n", sound_theme_state());
            fflush(stdout);
        } else if (!strcmp(line, "mode")) {
            printf("%d\n", app_mode());
            fflush(stdout);
        } else if (!strcmp(line, "jump"))
            app_extra(EX_JUMP);
        else if (!strcmp(line, "tilt"))
            app_extra(EX_TILT);
        else if (!strcmp(line, "menu"))
            app_extra(EX_MENU);
        else if (!strcmp(line, "front"))
            app_extra(EX_FRONT);
        else if (!strcmp(line, "rear"))
            app_extra(EX_REAR);
        else if (!strncmp(line, "tap ", 4) || !strncmp(line, "tap_at ", 7)) {
            int x, y;
            unsigned ms = 100;
            if (!strncmp(line, "tap_at ", 7)) {
                if (sscanf(line + 7, "%d %d %u", &x, &y, &ms) != 3)
                    return 2;
            } else if (sscanf(line + 4, "%d %d", &x, &y) != 2)
                return 2;
            TouchPoint point = {1, x, y};
            TouchFrame release = {.ms = ms, .front_count = 0, .rear_count = 0};
            TouchFrame press = {.ms = ms + 20, .front_count = 1, .front = &point, .rear_count = 0};
            app_touch(&release);
            app_touch(&press);
            release.ms = ms + 140;
            app_touch(&release);
        } else if (!strncmp(line, "rearhold ", 9)) {
            int side = atoi(line + 9);
            if (side != 0 && side != 1)
                return 2;
            TouchPoint point = {2, side ? 800 : 160, 120};
            TouchFrame release = {.ms = 100, .front_count = 0, .rear_count = 0};
            TouchFrame press = {.ms = 120, .front_count = 0, .rear_count = 1, .rear = &point};
            app_touch(&release);
            app_touch(&press);
            press.ms = 220;
            app_touch(&press);
            release.ms = 250;
            app_touch(&release);
        } else if (!strncmp(line, "pad ", 4)) {
            char *end = NULL;
            unsigned long bits = strtoul(line + 4, &end, 0);
            if (!end || *end || bits > UINT32_MAX)
                return 2;
            PadEdges e = pad_edges(&pad, (uint32_t)bits, 1, 0);
            int k = pad_effective_key(&pad, (uint32_t)bits, e);
            if (k >= 0) {
                app_key((enum Key)k);
                app_cancel_input();
            }
            if (e.blocked)
                app_cancel_input();
        } else if (!strcmp(line, "suspend")) {
            (void)pad_edges(&pad, 0, 1, 1);
            app_tick(2000);
            app_cancel_input();
        } else if (!strncmp(line, "frame ", 6)) {
            if (!ppm(line + 6))
                return 3;
        } else if (!strcmp(line, "state")) {
            const Game *g = app_state();
            printf("%d %d %d %d %d %llu\n", g->selected, g->lang, g->playing, g->paused, g->ms,
                   (unsigned long long)g->seen);
            fflush(stdout);
        } else {
            if (!strcmp(line, "x"))
                strcpy(line, "confirm");
            if (!strcmp(line, "o"))
                strcpy(line, "back");
            int k;
            for (k = 0; k < 11; k++)
                if (!strcmp(line, keys[k])) {
                    app_key((enum Key)k);
                    break;
                }
            if (k == 11)
                return 2;
        }
    }
    app_close();
    return 0;
}
