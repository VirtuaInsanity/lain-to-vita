#include "app.h"
#include "clip.h"
#include "archive.h"
#include "render.h"
#include "sound.h"
#include "site.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
static Catalog catalog;
static Game game;
static char asset_dir[320], save_dir[320];
static const char *notice = "";
static Clip clip;
static float yaw, seconds;
static int notice_timer, write_delay, init, jump, jump_floor, menu, menu_pos, was_paused;
static int front_on = 1, rear_on = 1, tilted;
static float tilt;
static TouchState touch;
static int archive_active;
static char startup_error[96], startup_kind[48];
const char *app_startup_error(void) {
    return startup_error;
}
static void scene(Scene *, RenderNode *);
#define TAU 6.28318530718f
const Game *app_state(void) {
    return &game;
}
static void report(const char *en, const char *ru) {
    notice = game.lang ? ru : en;
    notice_timer = 2500;
}
static int store(void) {
    if (!game.dirty)
        return 1;
    if (save_write(&catalog, &game, save_dir))
        return 1;
    report("Save failed", "Ошибка записи");
    return 0;
}
int app_init(const char *assets, const char *savedir) {
    char path[512];
    startup_error[0] = startup_kind[0] = 0;
    if (!assets || !savedir || strlen(assets) >= sizeof asset_dir ||
        strlen(savedir) >= sizeof save_dir)
        return 0;
    snprintf(path, sizeof path, "%s/site.bin", assets);
    FILE *graph = fopen(path, "rb");
    if (graph) {
        long size = -1;
        if (!fseek(graph, 0, SEEK_END))
            size = ftell(graph);
        fclose(graph);
        archive_active = archive_init(assets, savedir);
        if (!archive_active) {
            snprintf(startup_kind, sizeof startup_kind, "SITE.BIN %ld B", size);
            const char *err = site_load_error();
            snprintf(startup_error, sizeof startup_error, "%s",
                     *err ? err : "Catalog hash/read failed");
        }
        return archive_active;
    }
    int graph_errno = errno;
    snprintf(startup_kind, sizeof startup_kind, "SITE.BIN NOT OPEN");
    snprintf(startup_error, sizeof startup_error,
             "Open errno %d. Check ux0:data/lvportlab/site.bin", graph_errno);
    archive_active = 0;
    strcpy(asset_dir, assets);
    strcpy(save_dir, savedir);
    snprintf(path, sizeof path, "%s/content.tsv", asset_dir);
    if (!catalog_load(&catalog, path))
        return 0;
    save_load(&catalog, &game, save_dir);
    yaw = TAU * catalog.nodes[game.selected].slot / 8.f;
    init = 1;
    seconds = 0;
    jump = menu = tilted = 0;
    tilt = 0;
    front_on = rear_on = 1;
    snprintf(path, sizeof path, "%s/panels.cfg", save_dir);
    FILE *cfg = fopen(path, "rb");
    if (cfg) {
        int a = fgetc(cfg), b = fgetc(cfg);
        fclose(cfg);
        if ((a == '0' || a == '1') && (b == '0' || b == '1')) {
            front_on = a - '0';
            rear_on = b - '0';
        }
    }
    touch_cancel(&touch);
    notice = "";
    notice_timer = write_delay = 0;
    return 1;
}
int app_mode(void) {
    if (archive_active)
        return archive_mode();
    return menu ? 3 : jump ? 2 : game.playing ? 1 : 0;
}
static void set_menu(int on) {
    if (on) {
        menu_pos = 0;
        was_paused = game.paused;
        if (game.playing) {
            game.paused = 1;
            sound_pause(1);
        }
    } else if (menu && game.playing) {
        game.paused = was_paused;
        sound_pause(game.paused != 0);
    }
    menu = on;
    touch_cancel(&touch);
}
static void panel_toggle(int front) {
    char path[512];
    if (front)
        front_on ^= 1;
    else
        rear_on ^= 1;
    snprintf(path, sizeof path, "%s/panels.cfg", save_dir);
    FILE *f = fopen(path, "wb");
    int ok = 0;
    if (f) {
        ok = fprintf(f, "%d%d", front_on, rear_on) == 2;
        if (fclose(f))
            ok = 0;
    }
    if (!ok)
        report("Setting not saved", "Настройка не сохранена");
    else if (front)
        report(front_on ? "Front pad ON" : "Front pad OFF",
               front_on ? "Передняя панель ВКЛ" : "Передняя панель ВЫКЛ");
    else
        report(rear_on ? "Rear pad ON" : "Rear pad OFF",
               rear_on ? "Задняя панель ВКЛ" : "Задняя панель ВЫКЛ");
    touch_cancel(&touch);
}
void app_extra(enum Extra action) {
    if (archive_active) {
        archive_extra(action);
        return;
    }
    if (!init)
        return;
    if (action == EX_FRONT || action == EX_REAR) {
        panel_toggle(action == EX_FRONT);
        return;
    }
    if (action == EX_MENU) {
        jump = 0;
        set_menu(!menu);
        return;
    }
    if (game.playing || menu)
        return;
    if (action == EX_JUMP) {
        jump = !jump;
        jump_floor = catalog.nodes[game.selected].floor;
        touch_cancel(&touch);
    } else if (!jump && action == EX_TILT)
        tilted ^= 1;
}
void app_key(enum Key key) {
    if (archive_active) {
        archive_key(key);
        return;
    }
    if (!init)
        return;
    if (menu) {
        if (key == K_UP)
            menu_pos = (menu_pos + 4) % 5;
        if (key == K_DOWN)
            menu_pos = (menu_pos + 1) % 5;
        if (key == K_O) {
            set_menu(0);
            return;
        }
        if (key == K_X) {
            if (menu_pos == 1)
                game_key(&catalog, &game, K_TRI);
            else if (menu_pos == 2 || menu_pos == 3)
                panel_toggle(menu_pos == 2);
            else {
                int go_back = menu_pos == 4;
                set_menu(0);
                if (go_back && game.playing)
                    app_key(K_O);
            }
        }
        return;
    }
    if (jump) {
        if (key == K_O) {
            jump = 0;
            touch_cancel(&touch);
            return;
        }
        int direction = key == K_UP ? 1 : key == K_DOWN ? -1 : 0;
        if (direction) {
            int best = 99, next = jump_floor;
            for (int i = 0; i < catalog.n; i++) {
                int n = catalog.nodes[i].floor, d = (n - jump_floor) * direction;
                if (d > 0 && d < best) {
                    best = d;
                    next = n;
                }
            }
            jump_floor = next;
        }
        if (key == K_X) {
            for (int i = 0; i < catalog.n; i++)
                if (catalog.nodes[i].floor == jump_floor) {
                    game.selected = i;
                    game.dirty = 1;
                    break;
                }
            jump = 0;
            touch_cancel(&touch);
        }
        return;
    }
    int active = game.playing, paused = game.paused;
    game_key(&catalog, &game, key);
    const Node *n = catalog.nodes + game.selected;
    if (key == K_X && !active && !game.playing)
        report("Finish prerequisite first", "Сначала пройди предыдущий узел");
    if (!active && game.playing) {
        char path[512];
        snprintf(path, sizeof path, "%s/audio/%s.wav", asset_dir, n->id);
        sound_start(path);
        snprintf(path, sizeof path, "%s/video/%s.lvc", asset_dir, n->id);
        clip_open(&clip, path);
    } else if (active && !game.playing) {
        sound_stop();
        clip_close(&clip);
    } else if (game.playing && game.paused != paused)
        sound_pause(game.paused != 0);
    if (active != game.playing || (!game.playing && key != K_TRI))
        touch_cancel(&touch);
    if (game.dirty)
        write_delay = 250;
}
void app_tick(int dt) {
    if (archive_active) {
        archive_tick(dt);
        return;
    }
    if (!init || dt < 0)
        return;
    if (dt > 1000) {
        was_paused = 1;
        touch_cancel(&touch);
        if (game.playing && !game.paused) {
            game.paused = 1;
            sound_pause(1);
        }
        dt = 0;
    }
    seconds = fmodf(seconds + dt * 0.001f, 8192.f);
    tilt += (tilted - tilt) * fminf(1.f, dt * .009f);
    float target = TAU * catalog.nodes[game.selected].slot / 8.f;
    float diff = remainderf(target - yaw, TAU);
    yaw += diff * fminf(1.f, dt * .01f);
    yaw = remainderf(yaw, TAU);
    if (notice_timer > 0 && (notice_timer -= dt) <= 0)
        notice = "";
    int active = game.playing;
    game_step(&catalog, &game, dt);
    if (active && !game.playing) {
        touch_cancel(&touch);
        sound_stop();
        clip_close(&clip);
        report("Record complete", "Запись просмотрена");
        write_delay = 0;
    }
    if (game.dirty && (write_delay -= dt) <= 0) {
        if (!store())
            write_delay = 1500;
    }
}
static void scene(Scene *s, RenderNode *nodes) {
    *s = (Scene){0};
    if (!init) {
        s->title = "No valid private catalog";
        s->kind = startup_kind[0] ? startup_kind : "LOCAL IMPORT ONLY";
        s->notice = startup_error[0] ? startup_error : "Install site.bin in ux0:data/lvportlab";
        return;
    }
    for (int i = 0; i < catalog.n; i++)
        nodes[i] =
            (RenderNode){catalog.nodes[i].floor, catalog.nodes[i].slot,
                         ((game.seen >> i) & 1u) ? 2 : (open_node(&catalog, &game, i) ? 1 : 0), 0};
    const Node *v = catalog.nodes + game.selected;
    s->nodes = nodes;
    s->count = catalog.n;
    s->floor = v->floor;
    s->slot = v->slot;
    s->playing = game.playing;
    s->paused = game.paused;
    s->lang = game.lang;
    s->yaw = yaw;
    s->seconds = seconds;
    s->progress = (float)game.ms / v->duration;
    s->title = v->title;
    s->kind = v->kind;
    s->subtitle = game_caption(&catalog, &game);
    s->notice = notice;
    s->jump = jump;
    s->jump_floor = jump_floor;
    s->tilt = tilt;
    s->menu = menu;
    s->menu_pos = menu_pos;
    s->front_enabled = front_on;
    s->rear_enabled = rear_on;
    s->jump_button = front_on && !menu && !jump && !game.playing;
}
void app_cancel_input(void) {
    if (archive_active)
        archive_cancel_input();
    else
        touch_cancel(&touch);
}
void app_touch(const TouchFrame *f) {
    if (archive_active) {
        archive_touch(f);
        return;
    }
    if (!init)
        return;
    RenderNode nodes[MAX_NODES];
    Scene s;
    scene(&s, nodes);
    TouchEvents e =
        touch_update(&touch, f, &s, front_on && !menu && !jump, rear_on && !menu && !game.playing);
    if (e.jump_pressed) {
        app_extra(EX_JUMP);
        return;
    }
    if (e.rear_pressed & TOUCH_R2) {
        app_extra(EX_TILT);
        return;
    }
    if (e.ring)
        app_key(e.ring > 0 ? K_RIGHT : K_LEFT);
    else if (e.floor)
        app_key(e.floor > 0 ? K_UP : K_DOWN);
    else if (e.focus_slot >= 0)
        for (int i = 0; i < catalog.n; i++) {
            const Node *n = catalog.nodes + i;
            if (n->floor == s.floor && n->slot == e.focus_slot && open_node(&catalog, &game, i)) {
                game.selected = i;
                game.dirty = 1;
                write_delay = 250;
                break;
            }
        }
}
void app_render(uint32_t *fb, int stride) {
    if (archive_active) {
        archive_render(fb, stride);
        return;
    }
    RenderNode nodes[MAX_NODES];
    Scene s;
    scene(&s, nodes);
    render(fb, stride, &s);
    if (init && !menu && game.playing && clip.file)
        clip_draw(&clip, fb, stride, 49, 165, 384, 216, (uint32_t)game.ms);
}
void app_close(void) {
    if (archive_active) {
        archive_close();
        archive_active = 0;
        return;
    }
    if (init)
        store();
    sound_shutdown();
    clip_close(&clip);
    init = 0;
}
