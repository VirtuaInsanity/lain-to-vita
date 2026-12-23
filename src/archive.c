#ifdef __vita__
#include "gpu_backend.h"
#endif
#include "archive.h"
#include "site.h"
#include "site_nav.h"
#include "site_render_cache.h"
#include "site_session.h"
#include "special.h"
#include "media_view.h"
#include "end_dialog.h"
#include "idle.h"
#include <time.h>
#include "voice_name.h"
#include "title.h"
#include "hub.h"
#include "site_clock.h"
#include "clip.h"
#include "sound.h"
#include "about.h"
#include "menu_art.h"
#include "subtitle.h"
#include "language_picker.h"
#include "media_audio_clock.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAU 6.28318530718f
static struct {
    SiteCatalog catalog;
    SiteRenderCache render_cache;
    SiteSession session;
    Special special;
    About about;
    MenuArt menu_art;
    unsigned menu_prompt_ms;
    int menu_prompt_last;
    EndDialog ending;
    TakScene tak;
    IdleScene idle;
    uint32_t idle_rng, idle_anim_rng, selection_rng;
    unsigned idle_ms, idle_fly, idle_frame_next;
    const SiteNode *selection_node;
    unsigned selection_kind, selection_action;
    IdleChoice idle_choice;
    unsigned char idle_orb[64 * 64 * 4];
    int idle_orb_ok;
    float idle_x, idle_y;
    const SiteNode *tak_node;
    const SiteNode *ending_node;
    int ending_counted;
    Title title;
    Hub hub;
    SiteNav nav;
    const SiteNode *special_node;
    Catalog captions;
    SubtitlePack subtitles;
    int subtitle_mode, subtitle_available, language_open, language_pos, opening_pending;
    uint32_t language_ms;
    unsigned media_audio_rate;
    Game media;
    Clip clip;
    MediaView media_view;
    int media_native, media_left, media_side, media_layout, media_layout_from, media_started,
        media_suspended, media_audio;
    float media_layout_start;
    char media_sound_path[608], audio_error[112];
    TouchState touch;
    TouchDoubleTap double_tap;
    const SiteNode *selected, *links;
    const char *notice_en, *notice_ru;
    char assets[320], progress_path[512], legacy_path[512], previous_path[512], old12_path[512],
        prefs_path[512], manual_path[512], label[48];
    unsigned site, floor, slot;
    float tilt, yaw, seconds, hub_floor, motion_floor, motion_yaw;
    int theme_suspended;
    int ready, front_on, rear_on, tilted, tilt_previous, lang, notice, jump, jump_floor, menu,
        menu_pos, word_pos, was_paused, media_duration, show_protocol, change_prompt, prompt_yes;
} arc;

static void report(const char *en, const char *ru) {
    arc.notice_en = en;
    arc.notice_ru = ru;
    arc.notice = 3500;
}
/* Optional source-matched interface effects. No synthesized replacement.
   The current audio backend has one stream; foreground media always wins. */
static void site_theme(void) {
    if (!arc.hub.storage)
        return;
    char path[512];
    snprintf(path, sizeof path, "%s/sfx/site_theme.wav", arc.assets);
    (void)sound_theme_start(path);
    arc.theme_suspended = 0;
}
static void ui_sound(int sample) {
    if (arc.media.playing || arc.special.active)
        return;
    char path[512];
    snprintf(path, sizeof path, "%s/sfx/snd_%d.wav", arc.assets, sample);
    /* The native effect reader validates once before stopping any
       prior effect; an absent or invalid source leaves it untouched. */
    (void)sound_effect_start(path);
}
static int prefs_read(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    char b[9] = {0};
    size_t n = fread(b, 1, sizeof b, f);
    int ok = !ferror(f) && fgetc(f) == EOF;
    if (fclose(f))
        ok = 0;
    if (!ok || !((n == 7 && !memcmp(b, "LVP1", 4)) || (n == 8 && !memcmp(b, "LVP2", 4))))
        return 0;
    for (int i = 4; i < 7; ++i)
        if (b[i] != '0' && b[i] != '1')
            return 0;
    if (n == 8 && (b[7] < '0' || b[7] > '2'))
        return 0;
    arc.lang = b[4] - '0';
    arc.front_on = b[5] - '0';
    arc.rear_on = b[6] - '0';
    arc.subtitle_mode = n == 8 ? b[7] - '0' : arc.lang;
    return 1;
}
static void prefs_write(void) {
    char tmp[520], bak[520];
    snprintf(tmp, sizeof tmp, "%s.tmp", arc.prefs_path);
    snprintf(bak, sizeof bak, "%s.bak", arc.prefs_path);
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        report("Settings not saved", "Настройки не сохранены");
        return;
    }
    int ok =
        fprintf(f, "LVP2%d%d%d%d", arc.lang, arc.front_on, arc.rear_on, arc.subtitle_mode) == 8 &&
        fflush(f) == 0;
    if (fclose(f))
        ok = 0;
    if (ok && !rename(tmp, arc.prefs_path))
        return;
    if (ok) {
        remove(bak);
        if (!rename(arc.prefs_path, bak)) {
            if (!rename(tmp, arc.prefs_path)) {
                remove(bak);
                return;
            }
            (void)rename(bak, arc.prefs_path);
        }
    }
    remove(tmp);
    report("Settings not saved", "Настройки не сохранены");
}
static void remember_cursor(void) {
    arc.session.cursor[arc.site] = (SiteCursor){(uint8_t)arc.floor, (uint8_t)arc.slot};
    if (arc.hub.storage) {
        /* LSS3 compatibility: old versions accept front deltas 0/7,
           not newly selectable side deltas 1/6. Save the same selected
           node with its nearest front-facing rotation. In-memory camera
           is unchanged; all progress remains readable by 0.41. */
        unsigned seg = (unsigned)arc.nav.segment, delta = (arc.slot % 8 + 8 - seg) % 8;
        if (delta == 1)
            seg = (seg + 1) % 8;
        else if (delta == 6)
            seg = (seg + 7) % 8;
        arc.session.segment[arc.site] = (uint8_t)seg;
    }
}
static void save_nav(void) {
    if (!arc.hub.storage)
        return;
    remember_cursor();
    if (!site_session_save(&arc.session, arc.progress_path))
        report("Save failed", "Ошибка записи");
}
static int commit_node(const SiteNode *n) {
    if (site_viewed(n, &arc.session.progress))
        return 1;
    remember_cursor();
    if (!site_session_complete(&arc.session, n, arc.progress_path)) {
        report("Save failed; progress unchanged", "Ошибка записи; прогресс прежний");
        return 0;
    }
    return 1;
}
void archive_cancel_input(void) {
    touch_double_reset(&arc.double_tap);
    touch_cancel(&arc.touch);
    if (arc.title.storage)
        title_cancel_touch(&arc.title);
}
static void cancel_touch(void) {
    archive_cancel_input();
}
static unsigned top_floor(unsigned site) {
    return site ? 13u : 22u;
}
static int visible(const SiteNode *n) {
    return n && site_visible(n, &arc.session.progress);
}
static void start_move(SiteNav old) {
    if (!arc.hub.movement.storage)
        return;
    unsigned kind;
    if (old.floor != arc.nav.floor)
        kind = arc.nav.floor > old.floor ? 0 : 1;
    else if (old.segment != arc.nav.segment)
        kind = (arc.nav.segment - old.segment + 8) % 8 <= 4 ? 2 : 3;
    else
        return;
    arc.motion_floor = arc.hub_floor;
    arc.motion_yaw = arc.yaw;
    motion_start(&arc.hub.movement, kind);
    ui_sound(kind < 2 ? 13 : 6);
    cancel_touch();
}
static void sync_nav(void) {
    arc.floor = (unsigned)arc.nav.floor;
    arc.slot = (unsigned)site_nav_slot(arc.nav);
    arc.selected = site_nav_node(&arc.catalog, &arc.session.progress, arc.site, arc.nav);
}
static void select_node(const SiteNode *n) {
    if (!visible(n))
        return;
    arc.selected = n;
    arc.site = n->site;
    arc.floor = n->floor;
    arc.slot = n->pos;
    if (arc.hub.storage) {
        arc.nav = (SiteNav){n->floor, n->pos % 8, 2 - n->pos / 8, 1};
        (void)site_nav_focus(&arc.nav, n->pos);
    }
}
static void set_floor(unsigned floor) {
    if (arc.hub.storage) {
        site_nav_floor(&arc.catalog, &arc.session.progress, arc.site, &arc.nav, (int)floor);
        sync_nav();
        return;
    }
    arc.floor = floor;
    arc.selected = NULL;
    for (unsigned delta = 0; delta < 24; ++delta) {
        const SiteNode *n = site_at(&arc.catalog, arc.site, floor, (arc.slot + delta) % 24);
        if (visible(n)) {
            select_node(n);
            break;
        }
    }
}
static void move_horizontal(int direction, int other_ring) {
    if (arc.hub.storage) {
        if (site_nav_move(&arc.catalog, &arc.session.progress, arc.site, &arc.nav,
                          direction < 0 ? NAV_LEFT : NAV_RIGHT, other_ring))
            sync_nav();
        return;
    }
    unsigned ring = arc.slot / 8, pos = arc.slot % 8;
    int best = 1000;
    const SiteNode *next = NULL;
    for (unsigned i = 0; i < 24; ++i) {
        if (i == arc.slot)
            continue;
        const SiteNode *n = site_at(&arc.catalog, arc.site, arc.floor, i);
        if (!visible(n))
            continue;
        int delta = (8 + direction * ((int)(i % 8) - (int)pos)) % 8;
        int rin = (3 + direction * ((int)(i / 8) - (int)ring)) % 3;
        if (other_ring && !rin)
            continue;
        int score = other_ring ? rin * 16 + delta
                               : (!delta ? 8 : delta) * 4 + abs((int)ring - (int)(i / 8));
        if (score < best) {
            best = score;
            next = n;
        }
    }
    if (next)
        select_node(next);
}
static void move_vertical(int dir) {
    if (arc.hub.storage) {
        if (site_nav_move(&arc.catalog, &arc.session.progress, arc.site, &arc.nav,
                          dir > 0 ? NAV_UP : NAV_DOWN, 0))
            sync_nav();
        return;
    }
    int f = (int)arc.floor + dir;
    while (f >= 1 && f <= (int)top_floor(arc.site)) {
        for (unsigned i = 0; i < 24; ++i)
            if (visible(site_at(&arc.catalog, arc.site, (unsigned)f, i))) {
                set_floor((unsigned)f);
                return;
            }
        f += dir;
    }
}
static void close_media(void) {
    media_view_node_close(&arc.media_view);
    arc.media_native = arc.media_left = arc.media_side = arc.media_layout = arc.media_layout_from =
        arc.media_started = arc.media_suspended = arc.media_audio = 0;
    arc.media_sound_path[0] = 0;
    arc.media_audio_rate = 0;
    int was_playing = arc.media.playing;
    sound_stop();
    clip_close(&arc.clip);
    arc.media = (Game){0};
    arc.media_duration = 0;
    if (was_playing)
        site_theme();
    cancel_touch();
}
#ifdef __vita__
static void audio_start_failure(const SiteNode *n) {
    char detail[96];
    sound_last_error(false, detail, sizeof detail);
    snprintf(arc.audio_error, sizeof arc.audio_error, "%.15s/%.5s: %.80s", n ? n->name : "Node",
             n ? n->id : "?", detail[0] ? detail : "Audio start failed");
    close_media();
    site_theme();
    report(arc.audio_error, arc.audio_error);
    arc.notice = 10000;
}
#endif
static void done_node(const SiteNode *n) {
    if (!commit_node(n))
        return;
    if (n->trigger) {
        sound_theme_stop();
        SpecialResult r =
            special_begin_credits(&arc.special, arc.assets, &arc.catalog, &arc.session.progress);
        if (r == SPECIAL_STARTED) {
            arc.special_node = n;
            cancel_touch();
        } else {
            site_theme();
            report(r == SPECIAL_MISSING ? "Original credits pack required" : "Invalid credits pack",
                   r == SPECIAL_MISSING ? "Нужен оригинальный пакет титров"
                                        : "Ошибка пакета титров");
        }
    } else
        report("Record complete", "Запись просмотрена");
}
static void open_links(const SiteNode *n) {
    if (!n || !n->audio || n->type == 6 || !site_viewed(n, &arc.session.progress) ||
        !n->words[0][0] || !n->words[1][0] || !n->words[2][0])
        return;
    for (unsigned i = 0; i < 3; ++i)
        if (site_word(&arc.catalog, n, i, &arc.session.progress)) {
            arc.links = n;
            arc.word_pos = (int)i;
            cancel_touch();
            return;
        }
}
static int load_captions(const char *folder, const SiteNode *n) {
    char path[608];
    snprintf(path, sizeof path, "%s/content.tsv", folder);
    if (!catalog_load(&arc.captions, path)) {
        memset(&arc.captions, 0, sizeof arc.captions);
        return 0;
    }
    for (int i = 0; i < arc.captions.n; ++i)
        if (!strcmp(arc.captions.nodes[i].id, n->id)) {
            arc.media.selected = i;
            return 1;
        }
    memset(&arc.captions, 0, sizeof arc.captions);
    return 0;
}
static uint32_t audio_length(const char *path, int *present, unsigned *rate) {
    SoundInfo info;
    int ok = sound_read_info(path, &info);
    *present = ok != 0;
    if (rate)
        *rate = ok == 1 ? info.rate : 0;
    if (ok != 1)
        return 0;
    uint64_t len = ((uint64_t)info.frames * 1000 + info.rate - 1) / info.rate;
    return len > 3600000 ? 0 : (uint32_t)len;
}
static void reset_camera_tilt(void) {
    arc.tilted = 0;
    arc.tilt_previous = -1;
}
static void restore_cursor(void) {
    arc.site = arc.session.active_site;
    SiteCursor c = arc.session.cursor[arc.site];
    arc.floor = c.floor;
    arc.slot = c.pos;
    const SiteNode *n = site_at(&arc.catalog, arc.site, arc.floor, arc.slot);
    arc.selected = visible(n) ? n : NULL;
    arc.nav = (SiteNav){(int)arc.floor,
                        (int)(arc.hub.storage ? arc.session.segment[arc.site] : arc.slot % 8),
                        2 - (int)(arc.slot / 8), 0};
    if (!site_nav_focus(&arc.nav, (int)arc.slot))
        (void)site_nav_focus_touch(&arc.nav, (int)arc.slot);
    /* Legacy 0.27 saves may have a fabricated Env-floor cursor. Move only
       the cursor into the first real floor; preserve all prior viewed bits. */
    if (!arc.floor)
        set_floor(1);
    arc.yaw = TAU * arc.nav.segment / 8.f;
    arc.hub_floor = arc.floor;
    reset_camera_tilt();
    arc.tilt = 0.f;
}
static void special_event(SpecialEvent event) {
    if (event == SPECIAL_IDLE)
        return;
    const SiteNode *n = arc.special_node;
    arc.special_node = NULL;
    special_close(&arc.special);
    if (event != SPECIAL_DONE_CREDITS && !arc.title.storage)
        site_theme();
    cancel_touch();
    if (event == SPECIAL_DONE_GATE) {
        if (n && n == arc.selected && commit_node(n))
            report("Gate pass acquired", "Пропуск получен");
    } else if (event == SPECIAL_DONE_SSKN) {
        if (n && n == arc.selected && commit_node(n))
            report("SSkn upgrade complete", "Обновление SSkn завершено");
    } else if (event == SPECIAL_DONE_CREDITS) {
        /* Enter real dialogue only with the matching name voice pack. */
        int opened =
            end_dialog_load(&arc.ending, arc.assets, arc.session.name, arc.session.name_len);
        if (opened == 1) {
            arc.ending_node = n;
            arc.ending_counted = 0;
        } else {
            site_theme();
            report(voice_error_en() ? voice_error_en()
                   : opened == 0    ? "Original ending dialogue required"
                                    : "Invalid ending dialogue",
                   voice_error_ru() ? voice_error_ru()
                   : opened == 0    ? "Нужен оригинальный диалог эпилога"
                                    : "Ошибка диалога эпилога");
        }
    } else if (event == SPECIAL_DONE_POLYTAN) {
        if (n && n == arc.selected && commit_node(n))
            report("Polytan part acquired", "Часть Polytan получена");
    } else if (event == SPECIAL_CANCELLED) {
        /* Selection cancelled: no viewed flag or upgrade mutation. */
    } else if (event == SPECIAL_DONE_BOOT) {
        /* Only the measured Accela opening; no login/game progress mutation. */
    } else if (event == SPECIAL_DONE_CHANGE) {
        restore_cursor();
    } else {
        /* A confirmed Site change already persisted as in the web source. */
        if (!n)
            restore_cursor();
        report("Scene read failed", "Не удалось прочитать сцену");
    }
}
static int open_special(SpecialKind kind, unsigned variant) {
    sound_theme_stop();
    SpecialResult r = special_begin(&arc.special, kind, arc.assets, variant);
    if (r == SPECIAL_STARTED) {
        cancel_touch();
        return 1;
    }
    site_theme();
    if (r == SPECIAL_MISSING)
        report("Original scene required", "Нужен исходник сцены");
    else
        report("Invalid scene data", "Данные сцены не прошли проверку");
    return 0;
}
static void open_node_media(void) {
    const SiteNode *n = arc.selected;
    if (!n)
        return;
    if (site_access(n, &arc.session.progress) != SITE_OK) {
        report("Node locked", "Узел закрыт");
        return;
    }
    if (n->type == 8) {
        if (site_viewed(n, &arc.session.progress)) {
            report("Gate already acquired", "Этот пропуск уже получен");
            return;
        }
        if (arc.session.progress.gates >= 4) {
            report("All four passes acquired", "Все четыре пропуска получены");
            return;
        }
        if (open_special(SPECIAL_GATE, arc.session.progress.gates + 1u))
            arc.special_node = n;
        return;
    }
    if (n->type == 7) {
        if (open_special(SPECIAL_SSKN, 0))
            arc.special_node = n;
        return;
    }
    if (n->type == 9) {
        if (strlen(n->name) == 5 && n->name[4] >= '1' && n->name[4] <= '6' &&
            open_special(SPECIAL_POLYTAN,
                         arc.session.progress.polytan | (1u << (n->name[4] - '1'))))
            arc.special_node = n;
        return;
    }
    char folder[512], path[608], sound[608];
    snprintf(folder, sizeof folder, "%s/nodes/%s", arc.assets, n->id);
    snprintf(path, sizeof path, "%s/video/%s.lvc", folder, n->id);
    snprintf(sound, sizeof sound, "%s/audio/%s.wav", folder, n->id);
    int audio_present = 0;
    uint32_t audio = audio_length(sound, &audio_present, &arc.media_audio_rate);
    uint32_t video = 0;
    const int needs_audio = n->audio || n->type == 6;
    if (!needs_audio && clip_open(&arc.clip, path))
        video =
            (uint32_t)(((uint64_t)arc.clip.frames * 1000 * arc.clip.fps_den + arc.clip.fps - 1) /
                       arc.clip.fps);
    if ((needs_audio && !audio) || (!needs_audio && !video) || (audio_present && !audio) ||
        video > 3600000) {
        close_media();
        report("Media not imported", "Медиа не импортировано");
        return;
    }
    /* Missing optional native visuals remain compatible with older imports;
       a present but malformed pack must not silently award viewed credit. */
    if (n->type != 6 && arc.media_view.storage &&
        media_view_node_load(&arc.media_view, folder) < 0) {
        close_media();
        report("Invalid media visual data", "Ошибка данных визуализации");
        return;
    }
    sound_theme_stop();
    if (n->type == 6) {
        int r = tak_load(&arc.tak, arc.assets, sound);
        if (r != 1) {
            site_theme();
            report(r == 0 ? "Original TaK art required" : "Invalid TaK source data",
                   r == 0 ? "Нужен оригинальный TaK" : "Ошибка данных TaK");
            return;
        }
        arc.tak_node = n;
        arc.media = (Game){.lang = arc.lang, .playing = 1, .paused = 0};
        arc.media_duration = (int)arc.tak.audio_ms;
        (void)load_captions(folder, n);
        cancel_touch();
        return;
    }
    int native = arc.media_view.storage != NULL;
    if (audio && !native) {
#ifdef __vita__
        if (!sound_start(sound)) {
            audio_start_failure(n);
            return;
        }
#else
        (void)sound_start(sound);
#endif
    }
    arc.media_duration = (int)(video > audio ? video : audio);
    arc.media = (Game){.lang = arc.lang, .playing = 1, .paused = native};
    arc.media_native = native;
    arc.media_left = arc.media_side = arc.media_layout = arc.media_layout_from = 0;
    arc.media_layout_start = arc.seconds;
    arc.media_started = !native;
    arc.media_suspended = 0;
    arc.media_audio = audio != 0;
    if (audio)
        strcpy(arc.media_sound_path, sound);
    (void)load_captions(folder, n);
    cancel_touch();
}
enum { MENU_LEGACY = 1, MENU_SYSTEM = 2, MENU_SETTINGS = 3 };
enum { PROMPT_CHANGE = 1, PROMPT_LOAD = 2, PROMPT_SAVE = 3 };
/* Native menu art is optional for legacy/partial imports. Its state never
   authorizes game actions; the original archive menu owns all choices. */
static void menu_sync(int dt) {
    MenuArt *m = &arc.menu_art;
    if (!m->data)
        return;
    if (arc.menu == MENU_SETTINGS || (arc.menu == MENU_SYSTEM && arc.menu_pos == 5)) {
        m->visible = m->closing = 0;
        arc.menu_prompt_last = 0;
        arc.menu_prompt_ms = 0;
        return;
    }
    int open = arc.menu == MENU_SYSTEM;
    if (arc.special.active || arc.title.storage || arc.ending.storage || arc.tak.rig.storage) {
        m->visible = m->closing = 0;
        arc.menu_prompt_last = 0;
        arc.menu_prompt_ms = 0;
        return;
    }
    menu_art_step(m, dt, open, arc.menu_pos);
    if (!open) {
        arc.menu_prompt_last = 0;
        arc.menu_prompt_ms = 0;
        return;
    }
    if (arc.menu_prompt_last != arc.change_prompt) {
        arc.menu_prompt_last = arc.change_prompt;
        arc.menu_prompt_ms = 0;
    }
    if (dt >= 0 && dt <= 1000 && arc.menu_prompt_ms < 150) {
        unsigned next = arc.menu_prompt_ms + (unsigned)dt;
        arc.menu_prompt_ms = next > 150 ? 150 : next;
    }
}
static int menu_busy(void) {
    return menu_art_busy(&arc.menu_art) || (arc.menu_art.data && arc.menu_art.visible &&
                                            arc.change_prompt && arc.menu_prompt_ms < 150);
}
static void set_menu(int on) {
    if (on) {
        arc.links = NULL;
        arc.jump = 0;
        on = (arc.hub.storage && !arc.media.playing) ? MENU_SYSTEM : MENU_LEGACY;
        arc.menu_pos = on == MENU_SYSTEM ? 2 : 0;
        arc.was_paused = arc.media.paused;
        if (arc.media.playing) {
            arc.media.paused = 1;
            sound_pause(1);
        }
    } else if (arc.menu && arc.media.playing) {
        arc.media.paused = arc.was_paused;
        sound_pause(arc.media.paused != 0);
    }
    arc.menu = on;
    cancel_touch();
    menu_sync(0);
}
/* Optional original LAPK node-selection sequences. Media/play/save is deferred
   until the entire original packet sequence has completed at our 100 ms/frame approximation, with the original selected
   node held stable. Absence is allowed for old/private partial asset imports;
   a present but damaged sequence never authorizes bypassing the action. */
enum { SELECT_OPEN = 1, SELECT_LOCKED, SELECT_MENU };
static unsigned selection_random(unsigned n) {
    arc.selection_rng = arc.selection_rng * 1103515245u + 12345u;
    return ((arc.selection_rng >> 16) & 32767u) % n;
}
static int start_selection(unsigned action) {
    if (!arc.hub.storage)
        return 0;
    unsigned kind, frames;
    if (action == SELECT_MENU) {
        kind = 24;
        frames = 53;
    } else if (action == SELECT_OPEN) {
        /* Original PS1 node_pick_select_anim uses rand()%2 (not web 40/60). */
        kind = selection_random(2) ? 15 : 14;
        frames = kind == 14 ? 42 : 54;
    } else {
        static const unsigned kinds[] = {9, 10, 16}, counts[] = {32, 74, 40};
        unsigned r = selection_random(3);
        kind = kinds[r];
        frames = counts[r];
    }
    Motion *m = &arc.hub.selection;
    int loaded = motion_load_selection(m, arc.assets, kind);
    if (!loaded)
        return 0;
    if (loaded < 0 || m->count[0] != frames) {
        motion_close(m);
        report("Invalid selection frames", "Ошибка анимации выбора");
        cancel_touch();
        return 1;
    }
    arc.selection_node = action == SELECT_MENU ? NULL : arc.selected;
    arc.selection_kind = kind;
    arc.selection_action = action;
    motion_start(m, 0);
    arc.notice = 0;
    if (arc.theme_suspended) {
        sound_theme_pause(0);
        arc.theme_suspended = 0;
    }
    ui_sound(action == SELECT_MENU ? 7 : 0);
    cancel_touch();
    return 1;
}
static void choose_node(void) {
    if (!arc.selected)
        return;
    unsigned action =
        site_access(arc.selected, &arc.session.progress) == SITE_OK ? SELECT_OPEN : SELECT_LOCKED;
    if (!start_selection(action))
        open_node_media();
}
static void toggle_menu(void) {
    if (!arc.menu && !arc.media.playing && !arc.jump && !arc.links && start_selection(SELECT_MENU))
        return;
    set_menu(!arc.menu);
}
static int crossed(unsigned before, unsigned after, unsigned at) {
    return before < at && after >= at;
}
static void tick_selection(int dt) {
    Motion *m = &arc.hub.selection;
    unsigned before = m->ms;
    motion_tick(m, dt);
    if (m->paused) {
        sound_pause(1);
        sound_theme_pause(1);
        return;
    }
    unsigned after = m->ms;
    switch (arc.selection_kind) {
    case 9:
        if (crossed(before, after, 1200))
            ui_sound(18);
        break;
    case 10:
        if (crossed(before, after, 1200))
            ui_sound(18);
        if (crossed(before, after, 3500))
            ui_sound(19);
        if (crossed(before, after, 6500))
            ui_sound(33);
        break;
    case 16:
        if (crossed(before, after, 2350))
            ui_sound(17);
        if (crossed(before, after, 3300))
            ui_sound(33);
        break;
    case 14:
    case 15:
        if (crossed(before, after, 1500))
            ui_sound(12);
        /* The source layers 13+14; the existing foreground effect channel
               can play only one WAV at once. Preserve cue 13 here. */
        if (arc.selection_kind == 14 && crossed(before, after, 3100))
            ui_sound(13);
        break;
    }
    if (dt > 0)
        arc.seconds = fmodf(arc.seconds + dt * .001f, 8192.f);
    if (m->active)
        return;
    unsigned action = arc.selection_action;
    const SiteNode *n = arc.selection_node;
    motion_close(m);
    arc.selection_action = 0;
    arc.selection_kind = 0;
    arc.selection_node = NULL;
    cancel_touch();
    if (action == SELECT_MENU) {
        ui_sound(23);
        set_menu(1);
    } else if (n && n == arc.selected) {
        /* Recheck even though every physical/touch edge was isolated. */
        if (action == SELECT_OPEN && site_access(n, &arc.session.progress) == SITE_OK)
            open_node_media();
        else
            report("Node locked", "Узел закрыт");
    }
}
static void change_site(void) {
    ui_sound(0);
    if (!site_can_change(arc.site, &arc.session.progress)) {
        report("4 gate passes needed", "Нужны 4 пропуска");
        return;
    }
    arc.change_prompt = PROMPT_CHANGE;
    arc.prompt_yes = 0;
    cancel_touch();
}
static void begin_change(int ending) {
    arc.change_prompt = 0;
    if (!site_can_change(arc.site, &arc.session.progress))
        return;
    if (!open_special(SPECIAL_CHANGE, arc.site ^ 1u)) {
        set_menu(0);
        return;
    }
    remember_cursor();
    SiteSession saved = arc.session;
    if (ending) {
        /* PS1 ending Continue resets both map cursors (not a normal Site
           exchange, which restores the previous positions). */
        for (unsigned site = 0; site < 2; site++) {
            const SiteNode *start = site_start(&arc.catalog, site);
            if (start) {
                arc.session.cursor[site] = (SiteCursor){start->floor, start->pos};
                arc.session.segment[site] = start->pos % 8;
            }
        }
    }
    if (!site_session_change(&arc.session, arc.progress_path)) {
        arc.session = saved;
        special_close(&arc.special);
        site_theme();
        set_menu(0);
        report("Save failed; site unchanged", "Ошибка записи; сайт не изменён");
        return;
    }
    arc.special_node = NULL;
    set_menu(0);
}
/* The original media_play returns its ending result after spoken
   epilogue/collapse, immediately before the End/Continue prompt. Save
   that earned depth once here (never on repeated prompt frames). */
static int ending_commit(void) {
    if (arc.ending_counted)
        return 1;
    if (!arc.ending.storage || arc.ending.ms < arc.ending.ready)
        return 0;
    remember_cursor();
    if (!arc.ending_node ||
        !site_session_finish_endroll(&arc.session, arc.ending_node, arc.progress_path)) {
        report("Ending save failed", "Ошибка сохранения эпилога");
        return 0;
    }
    arc.ending_counted = 1;
    return 1;
}
static void ending_command(enum Key key) {
    int ready = arc.ending.storage && arc.ending.ms >= arc.ending.ready && arc.ending.presented &&
                !arc.ending.paused;
    int option = end_dialog_key(&arc.ending, key);
    if (ready && (key == K_UP || key == K_DOWN))
        ui_sound(1);
    if (option)
        ui_sound(0);
    if (!option || !ending_commit())
        return;
    end_dialog_close(&arc.ending);
    arc.ending_node = NULL;
    arc.ending_counted = 0;
    cancel_touch();
    if (option == 2) {
        begin_change(1);
        if (!arc.special.active)
            site_theme();
    } else {
        if (title_init(&arc.title, arc.assets, 1) != 1) {
            site_theme();
            report("Original title required", "Нужен оригинальный экран входа");
        }
#if defined(__vita__) || defined(LV_SUBTITLE_QA)
        arc.language_open = 1;
        arc.language_pos = arc.subtitle_mode;
        arc.language_ms = 0;
#endif
    }
}
static int catalog_key(const char *path, uint32_t *key) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    uint32_t h = UINT32_C(2166136261);
    int c;
    while ((c = fgetc(f)) != EOF)
        h = (h ^ (unsigned)c) * UINT32_C(16777619);
    int ok = !ferror(f);
    if (fclose(f))
        ok = 0;
    *key = h;
    return ok;
}
/* A 0.12 checkpoint lives alongside 0.11. Read legacy sources without modifying them. */
static int any_snapshot(const char *base) {
    char alternate[520];
    snprintf(alternate, sizeof alternate, "%s.alt", base);
    FILE *f = fopen(base, "rb");
    if (!f)
        f = fopen(alternate, "rb");
    if (f) {
        fclose(f);
        return 1;
    }
    return 0;
}
static int load_session(SiteSession *s) {
    int state = site_session_load(s, &arc.catalog, arc.progress_path, NULL);
    if (!state && !any_snapshot(arc.progress_path)) {
        if (arc.hub.storage)
            state = site_session_load(s, &arc.catalog, arc.old12_path, NULL);
        if (!state && (!arc.hub.storage || !any_snapshot(arc.old12_path)))
            state = site_session_load(s, &arc.catalog, arc.previous_path, arc.legacy_path);
    }
    s->native_nav = arc.hub.storage != NULL;
    return state;
}
static void play_title_cue(void) {
    if (arc.title.cue >= 0) {
        int cue = arc.title.cue;
        arc.title.cue = -1;
        ui_sound(cue);
    }
}
static int backup_new_game(const SiteSession *old) {
    char path[512];
    for (unsigned i = 1; i <= 99; i++) {
        int n = snprintf(path, sizeof path, "%s.before-newgame-%02u", arc.progress_path, i);
        if (n < 0 || (size_t)n >= sizeof path - 4)
            return 0;
        if (!any_snapshot(path))
            return site_session_save(old, path);
    }
    return 0;
}
/* Original memory-card actions are kept separate from native autosave.
   Refuse a corrupt manual pair rather than overwriting it. Back up current
   session before any rollback, and publish state only after durable autosave. */
/* Ignore record sequence/checksum and unused name bytes: equivalence is
   actual saved state, not the physical slot used to store it. */
static int same_session(const SiteSession *a, const SiteSession *b) {
    return a->catalog_key == b->catalog_key && a->active_site == b->active_site &&
           a->native_nav == b->native_nav && a->name_len == b->name_len &&
           !memcmp(a->name, b->name, a->name_len) &&
           !memcmp(a->cursor, b->cursor, sizeof a->cursor) &&
           !memcmp(a->segment, b->segment, sizeof a->segment) &&
           !memcmp(a->progress.viewed, b->progress.viewed, sizeof a->progress.viewed) &&
           a->progress.upgrade == b->progress.upgrade && a->progress.gates == b->progress.gates &&
           a->progress.final_views == b->progress.final_views &&
           a->progress.polytan == b->progress.polytan;
}
static int backup_before_manual_load(const SiteSession *old) {
    char path[512], available[512] = {0};
    for (unsigned i = 1; i <= 99; i++) {
        int n = snprintf(path, sizeof path, "%s.before-manual-load-%02u", arc.progress_path, i);
        if (n < 0 || (size_t)n >= sizeof path - 4)
            return 0;
        if (!any_snapshot(path)) {
            if (!available[0])
                memcpy(available, path, (size_t)n + 1);
            continue;
        }
        SiteSession previous;
        if (site_session_load(&previous, &arc.catalog, path, NULL) == 1 &&
            same_session(old, &previous))
            return 1;
    }
    /* Never discard a distinct pre-load recovery point automatically. */
    return available[0] && site_session_save(old, available);
}
static int persist_manual_restore(const SiteSession *next, const SiteSession *old, int old_valid) {
    SiteSession durable;
    int disk_valid = site_session_load(&durable, &arc.catalog, arc.progress_path, NULL) == 1;
    if (old_valid && !same_session(old, next) && !backup_before_manual_load(old))
        return 0;
    if (disk_valid && same_session(&durable, next))
        return 1; /* same load: no write */
    if (disk_valid && (!old_valid || !same_session(&durable, old)) &&
        !backup_before_manual_load(&durable))
        return 0;
    return site_session_save(next, arc.progress_path);
}
static void open_about(void) {
    char path[512], audio[512];
    snprintf(path, sizeof path, "%s/special/about.lvb", arc.assets);
    snprintf(audio, sizeof audio, "%s/sfx/about_theme.wav", arc.assets);
    SoundInfo info;
    int valid = sound_read_info(audio, &info);
    if (valid != 1) {
        report("Original About music required", "Нужна оригинальная музыка About");
        return;
    }
    int opened = about_load(&arc.about, path);
    if (opened != 1) {
        report("Original About pack required", "Нужен оригинальный пакет About");
        return;
    }
    sound_theme_stop();
    if (!sound_theme_start(audio)) {
        about_close(&arc.about);
        site_theme();
        report("About music failed", "Ошибка музыки About");
        return;
    }
    cancel_touch();
}
static void manual_operation(int kind) {
    arc.change_prompt = 0;
    remember_cursor();
    cancel_touch();
    if (kind == PROMPT_SAVE) {
        if (site_session_save(&arc.session, arc.manual_path))
            report("Save complete", "Сохранено");
        else
            report("Manual save failed", "Ошибка сохранения");
        return;
    }
    SiteSession next;
    if (site_session_load(&next, &arc.catalog, arc.manual_path, NULL) != 1) {
        report("No valid manual save", "Нет ручного сохранения");
        return;
    }
    if (!next.native_nav || !persist_manual_restore(&next, &arc.session, 1)) {
        report("Load failed; session unchanged", "Ошибка загрузки; состояние не изменено");
        return;
    }
    arc.session = next;
    restore_cursor();
    set_menu(0);
    report("Load complete", "Сохранение загружено");
}
static void title_command(enum Key key) {
    enum TitleAction action = title_key(&arc.title, key);
    play_title_cue();
    if (action == TITLE_AUTHORIZE) {
        SiteSession next = arc.session;
        /* Authorize User starts a new game. Back up the previous save first. */
        if (arc.hub.storage) {
            if (arc.title.can_load && !backup_new_game(&arc.session)) {
                title_authorized(&arc.title, 0);
                return;
            }
            site_session_init(&next, &arc.catalog);
            next.native_nav = 1;
        }
        next.name_len = (uint8_t)arc.title.name_len;
        memcpy(next.name, arc.title.name, next.name_len);
        int ok = site_session_save(&next, arc.progress_path);
        if (ok)
            arc.session = next;
        title_authorized(&arc.title, ok);
    } else if (action == TITLE_RESUME) {
        SiteSession loaded;
        int ok;
        if (arc.hub.storage && any_snapshot(arc.manual_path)) {
            /* Original Title Load opens the explicit Memory Card save.
               Existing autosave is preserved separately as crash recovery. */
            SiteSession old;
            int recoverable = load_session(&old);
            ok = site_session_load(&loaded, &arc.catalog, arc.manual_path, NULL) == 1 &&
                 loaded.native_nav;
            if (ok)
                ok = persist_manual_restore(&loaded, &old, recoverable != 0);
        } else
            ok = load_session(&loaded);
        arc.title.can_load = ok != 0;
        if (ok) {
            arc.session = loaded;
            restore_cursor();
        }
        title_authorized(&arc.title, ok != 0);
        play_title_cue();
    }
}
static void fallback_opening(void) {
    SpecialResult r = special_begin(&arc.special, SPECIAL_BOOT, arc.assets, 0);
    if (r == SPECIAL_BAD_INPUT)
        report("Invalid opening frames", "Ошибка стартовых кадров");
    if (r != SPECIAL_STARTED)
        site_theme();
}
static void language_confirm(void) {
    arc.subtitle_mode = arc.language_pos;
    if (arc.subtitle_mode != SUB_OFF)
        arc.lang = arc.subtitle_mode;
    arc.media.lang = arc.lang;
    arc.language_open = 0;
    prefs_write();
    cancel_touch();
    if (arc.opening_pending) {
        arc.opening_pending = 0;
        fallback_opening();
    }
}
int archive_init(const char *asset_root, const char *save_dir) {
    if (!asset_root || !save_dir || strlen(asset_root) >= sizeof arc.assets ||
        strlen(save_dir) > 450)
        return 0;
    if (arc.ready)
        archive_close();
    memset(&arc, 0, sizeof arc);
    char path[512];
    snprintf(path, sizeof path, "%s/site.bin", asset_root);
    uint32_t key;
    if (!site_load(&arc.catalog, path) || !catalog_key(path, &key))
        return 0;
    arc.idle_rng = key ^ (uint32_t)time(NULL);
    arc.idle_anim_rng = arc.idle_rng ^ 0x31415926;
    arc.selection_rng = arc.idle_rng ^ 0x27182818;
    arc.idle_frame_next = LV_SITE_IDLE_EMOTE_FRAMES;
    strcpy(arc.assets, asset_root);
    arc.idle_orb_ok = idle_orb_load(arc.assets, arc.idle_orb);
    (void)media_view_load(&arc.media_view, asset_root);
    int hub_open = hub_load(&arc.hub, arc.assets);
    if (hub_open > 0)
        (void)menu_art_load(&arc.menu_art, arc.assets);
    snprintf(arc.legacy_path, sizeof arc.legacy_path, "%s/catalog-%08lx.bin", save_dir,
             (unsigned long)key);
    snprintf(arc.previous_path, sizeof arc.previous_path, "%s/session-%08lx.bin", save_dir,
             (unsigned long)key);
    snprintf(arc.old12_path, sizeof arc.old12_path, "%s/session12-%08lx.bin", save_dir,
             (unsigned long)key);
    snprintf(arc.progress_path, sizeof arc.progress_path,
             arc.hub.storage ? "%s/session14-%08lx.bin" : "%s/session12-%08lx.bin", save_dir,
             (unsigned long)key);
    int loadable = load_session(&arc.session);
    arc.front_on = arc.rear_on = 1;
    arc.subtitle_mode = SUB_RU;
    snprintf(arc.manual_path, sizeof arc.manual_path, "%s/manual-%08lx.bin", save_dir,
             (unsigned long)key);
    if (arc.hub.storage && any_snapshot(arc.manual_path))
        loadable = 1;
    snprintf(arc.prefs_path, sizeof arc.prefs_path, "%s/catalog-prefs.bin", save_dir);
    if (!prefs_read(arc.prefs_path)) {
        char bak[520];
        snprintf(bak, sizeof bak, "%s.bak", arc.prefs_path);
        (void)prefs_read(bak);
    }
    snprintf(path, sizeof path, "%s/subtitles.lvs", asset_root);
    arc.subtitle_available = subtitle_load(&arc.subtitles, path);
#if defined(__vita__) || defined(LV_SUBTITLE_QA)
    arc.language_open = 1;
    arc.language_pos = arc.subtitle_mode;
    arc.language_ms = 0;
#else
    if (!arc.subtitles.bytes)
        arc.subtitle_mode = arc.lang;
#endif
    arc.ready = 1;
    cancel_touch();
    restore_cursor();
    if (hub_open < 0)
        report("Invalid native hub data", "Ошибка данных хаба");
    int opening = title_init(&arc.title, arc.assets, loadable != 0);
    if (opening < 0)
        report("Invalid title data; direct start", "Данные загрузки повреждены");
    if (opening <= 0) {
        if (arc.language_open)
            arc.opening_pending = 1;
        else
            fallback_opening();
    }
    return 1;
}
int archive_mode(void) {
    return arc.language_open                    ? 14
           : arc.about.pack                     ? 13
           : (arc.idle.active || arc.idle_fly)  ? 11
           : arc.tak.rig.storage                ? 10
           : arc.ending.storage                 ? 9
           : arc.title.storage                  ? 6
           : arc.hub.intro                      ? 7
           : arc.hub.movement.active            ? 8
           : arc.selection_action               ? 12
           : arc.special.active                 ? 4
           : arc.change_prompt                  ? 5
           : (arc.menu || arc.menu_art.closing) ? 3
           : (arc.jump || arc.links)            ? 2
           : arc.media.playing                  ? 1
                                                : 0;
}
void archive_extra(enum Extra action) {
    touch_double_reset(&arc.double_tap);
    if (!arc.ready || arc.language_open || arc.selection_action || arc.about.pack || menu_busy())
        return;
    if (action == EX_MENU && arc.hub.idle_motion.active)
        return;
    arc.idle_ms = 0;
    arc.idle_frame_next = LV_SITE_IDLE_EMOTE_FRAMES;
    motion_close(&arc.hub.idle_motion);
    if (arc.idle.active || arc.idle_fly || arc.tak.rig.storage || arc.ending.storage ||
        arc.title.storage || arc.hub.intro || arc.hub.movement.active)
        return;
    if (arc.special.active) {
        if (action == EX_MENU)
            special_event(special_press(&arc.special));
        return;
    }
    if (arc.change_prompt) {
        if (action == EX_MENU) {
            arc.change_prompt = 0;
            set_menu(0);
        }
        return;
    }
    if (action == EX_MENU) {
        reset_camera_tilt();
        toggle_menu();
        return;
    }
    if (action == EX_FRONT || action == EX_REAR) {
        if (action == EX_FRONT)
            arc.front_on ^= 1;
        else
            arc.rear_on ^= 1;
        prefs_write();
        cancel_touch();
        return;
    }
    if (arc.menu || arc.links || arc.media.playing)
        return;
    if (action == EX_JUMP) {
        reset_camera_tilt();
        arc.jump = !arc.jump;
        arc.jump_floor = (int)arc.floor;
        cancel_touch();
    }
#ifndef __vita__
    else if (action == EX_TILT && !arc.jump && fabsf(arc.tilt - arc.tilted) < .001f) {
        /* Original R2 cycle: neutral, +, neutral, -, neutral. */
        if (arc.tilted) {
            arc.tilt_previous = arc.tilted;
            arc.tilted = 0;
        } else
            arc.tilted = arc.tilt_previous == -1 ? 1 : -1;
    }
#endif
}
static int native_media_has_words(void) {
    const SiteNode *n = arc.selected;
    return n && n->audio && n->words[0][0] && n->words[1][0] && n->words[2][0];
}
static float media_layout_elapsed(void) {
    float d = arc.seconds - arc.media_layout_start;
    return d < 0 ? d + 8192.f : d;
}
static int media_layout_busy(void) {
    return arc.media_layout_from != arc.media_layout && media_layout_elapsed() < .5f;
}
static void media_layout_change(int layout) {
    if (layout == arc.media_layout)
        return;
    arc.media_layout_from = arc.media_layout;
    arc.media_layout = layout;
    arc.media_layout_start = arc.seconds;
}
static void native_media_key(enum Key key) {
    const SiteNode *n = arc.selected;
    if (arc.media_suspended) {
        arc.media_suspended = 0;
        if (arc.media_started) {
            arc.media.paused = 0;
            sound_pause(0);
        }
        return;
    }
    if (key == K_O) {
        close_media();
        return;
    }
    if (key == K_LEFT) {
        arc.media_side = 0;
        ui_sound(1);
        return;
    }
    if (key == K_RIGHT) {
        if (native_media_has_words())
            arc.media_side = 1;
        return;
    }
    if (key == K_UP || key == K_DOWN) {
        if (arc.media_side) {
            if (!media_layout_busy())
                media_layout_change((arc.media_layout + (key == K_UP ? 5 : 1)) % 6);
        } else if (!arc.clip.file || arc.media.paused)
            arc.media_left = key == K_DOWN;
        return;
    }
    if (key != K_X)
        return;
    if (arc.media_side && native_media_has_words()) {
        if (media_layout_busy())
            return;
        const SiteNode *target =
            site_word(&arc.catalog, n, (unsigned)arc.media_layout % 3, &arc.session.progress);
        close_media();
        if (target && visible(target)) {
            select_node(target);
            save_nav();
            cancel_touch();
        } else
            report("Link unavailable", "Ссылка недоступна");
        return;
    }
    if (arc.media_left) {
        close_media();
        return;
    }
    if (arc.media_started) {
        if (arc.media.paused) {
            arc.media.paused = 0;
            sound_pause(0);
        }
        return;
    }
    if (arc.media_audio) {
#ifdef __vita__
        if (!sound_start(arc.media_sound_path)) {
            audio_start_failure(n);
            return;
        }
#else
        (void)sound_start(arc.media_sound_path);
#endif
    }
    arc.media_started = 1;
    arc.media.paused = 0;
    arc.media.ms = 0;
    if (arc.clip.file)
        arc.media_left = 1;
    cancel_touch();
}
void archive_key(enum Key key) {
    touch_double_reset(&arc.double_tap);
    if (!arc.ready)
        return;
    if (arc.language_open) {
        if (key == K_UP || key == K_LEFT)
            arc.language_pos = (arc.language_pos + 2) % 3;
        else if (key == K_DOWN || key == K_RIGHT)
            arc.language_pos = (arc.language_pos + 1) % 3;
        else if (key == K_X)
            language_confirm();
        return;
    }
    if (menu_busy())
        return;
    if (arc.about.pack) {
        if (arc.about.suspended) {
            arc.about.suspended = 0;
            sound_theme_pause(0);
        }
        return;
    }
    if (arc.selection_action) {
        if (arc.hub.selection.paused) {
            arc.hub.selection.paused = 0;
            sound_pause(0);
            sound_theme_pause(0);
        }
        return;
    }
    if ((key == K_X || key == K_TRI) && arc.hub.idle_motion.active)
        return;
    arc.idle_ms = 0;
    arc.idle_frame_next = LV_SITE_IDLE_EMOTE_FRAMES;
    motion_close(&arc.hub.idle_motion);
    if (arc.idle_fly)
        return;
    if (arc.idle.active) {
        if (idle_key(&arc.idle, key)) {
            idle_close(&arc.idle);
            site_theme();
            cancel_touch();
        }
        return;
    }
    if (arc.tak.rig.storage) {
        tak_key(&arc.tak);
        return;
    }
    if (arc.ending.storage) {
        ending_command(key);
        return;
    }
    if (arc.title.storage) {
        title_command(key);
        return;
    }
    if (arc.hub.intro) {
        if (arc.hub.paused) {
            arc.hub.paused = 0;
            sound_pause(0);
            sound_theme_pause(0);
        }
        return;
    }
    if (arc.hub.movement.active) {
        if (arc.hub.movement.paused) {
            arc.hub.movement.paused = 0;
            sound_pause(0);
            sound_theme_pause(0);
        }
        return;
    }
    if (arc.special.active) {
        special_event(special_key(&arc.special, key));
        return;
    }
    if (arc.change_prompt) {
        if (key == K_LEFT || key == K_RIGHT) {
            arc.prompt_yes = arc.menu == MENU_SYSTEM ? key == K_LEFT : !arc.prompt_yes;
            ui_sound(1);
        } else if (key == K_O || key == K_TRI)
            arc.change_prompt = 0;
        else if (key == K_X) {
            if (arc.prompt_yes) {
                ui_sound(28);
                if (arc.change_prompt == PROMPT_CHANGE)
                    begin_change(0);
                else
                    manual_operation(arc.change_prompt);
            } else
                arc.change_prompt = 0;
        }
        menu_sync(0);
        return;
    }
    if (key == K_TRI) {
        reset_camera_tilt();
        toggle_menu();
        return;
    }
    if (arc.menu == MENU_SYSTEM || arc.menu == MENU_SETTINGS) {
        int max = arc.menu == MENU_SYSTEM ? 5 : 4;
        if (key == K_UP && arc.menu_pos > 0) {
            arc.menu_pos--;
            ui_sound(1);
        } else if (key == K_DOWN && arc.menu_pos < max) {
            arc.menu_pos++;
            ui_sound(1);
        } else if (key == K_O) {
            if (arc.menu == MENU_SETTINGS) {
                arc.menu = MENU_SYSTEM;
                arc.menu_pos = 5;
            } else
                set_menu(0);
        } else if (key == K_X) {
            if (arc.menu == MENU_SETTINGS) {
                if (!arc.menu_pos) {
                    arc.menu = MENU_SYSTEM;
                    arc.menu_pos = 5;
                } else if (arc.menu_pos == 1) {
                    arc.lang ^= 1;
                    arc.media.lang = arc.lang;
                    prefs_write();
                } else if (arc.menu_pos == 2)
                    archive_extra(EX_FRONT);
                else if (arc.menu_pos == 3)
                    archive_extra(EX_REAR);
                else {
                    arc.subtitle_mode = (arc.subtitle_mode + 1) % 3;
                    prefs_write();
                }
            } else
                switch (arc.menu_pos) {
                case 0:
                    arc.change_prompt = PROMPT_LOAD;
                    arc.prompt_yes = 0;
                    break;
                case 1:
                    open_about();
                    break;
                case 2:
                    change_site();
                    break;
                case 3:
                    arc.change_prompt = PROMPT_SAVE;
                    arc.prompt_yes = 0;
                    break;
                case 4:
                    set_menu(0);
                    break;
                case 5:
                    arc.menu = MENU_SETTINGS;
                    arc.menu_pos = 0;
                    break;
                }
            cancel_touch();
        }
        menu_sync(0);
        return;
    }
    if (arc.menu) {
        if (key == K_UP) {
            arc.menu_pos = (arc.menu_pos + 5) % 6;
            ui_sound(1);
        } else if (key == K_DOWN) {
            arc.menu_pos = (arc.menu_pos + 1) % 6;
            ui_sound(1);
        } else if (key == K_O)
            set_menu(0);
        else if (key == K_X)
            switch (arc.menu_pos) {
            case 0:
                set_menu(0);
                break;
            case 1:
                arc.lang ^= 1;
                arc.media.lang = arc.lang;
                prefs_write();
                break;
            case 2:
                archive_extra(EX_FRONT);
                break;
            case 3:
                archive_extra(EX_REAR);
                break;
            case 4:
                close_media();
                set_menu(0);
                break;
            case 5:
                if (!arc.media.playing)
                    change_site();
                else
                    report("Exit record first", "Закрой запись");
                break;
            }
        return;
    }
    if (arc.jump) {
        /* PS1 site_run state 5: Jump To reaches +/- 5 levels per use. */
        if (key == K_UP && arc.jump_floor < (int)top_floor(arc.site) &&
            arc.jump_floor < (int)arc.floor + 5)
            ++arc.jump_floor;
        else if (key == K_DOWN && arc.jump_floor > 1 && arc.jump_floor > (int)arc.floor - 5)
            --arc.jump_floor;
        else if (key == K_O || key == K_X) {
            if (key == K_X && arc.jump_floor != (int)arc.floor) {
                SiteNav before = arc.nav;
                if (arc.hub.storage) {
                    if (site_nav_jump(&arc.catalog, &arc.session.progress, arc.site, &arc.nav,
                                      arc.jump_floor))
                        sync_nav();
                } else
                    set_floor((unsigned)arc.jump_floor);
                start_move(before);
                save_nav();
            }
            arc.jump = 0;
            cancel_touch();
        }
        return;
    }
    if (arc.links) {
        if (key == K_UP || key == K_DOWN)
            arc.word_pos = (arc.word_pos + (key == K_UP ? 2 : 1)) % 3;
        else if (key == K_X) {
            const SiteNode *target =
                site_word(&arc.catalog, arc.links, (unsigned)arc.word_pos, &arc.session.progress);
            if (visible(target)) {
                arc.links = NULL;
                select_node(target);
                save_nav();
                cancel_touch();
            } else
                report("Link unavailable", "Ссылка недоступна");
        } else if (key == K_O) {
            arc.links = NULL;
            cancel_touch();
        }
        return;
    }
    if (arc.media.playing) {
        if (arc.media_native) {
            native_media_key(key);
            return;
        }
        if (key == K_O)
            close_media();
        else if (key == K_X) {
            arc.media.paused ^= 1;
            sound_pause(arc.media.paused != 0);
        }
        return;
    }
    const SiteNode *previous = arc.selected;
    SiteNav old_nav = arc.nav;
    if (key == K_LEFT || key == K_RIGHT || key == K_SKIP_L || key == K_SKIP_R || key == K_UP ||
        key == K_DOWN || key == K_X)
        reset_camera_tilt();
    if (key == K_LEFT || key == K_RIGHT)
        move_horizontal(key == K_LEFT ? -1 : 1, 0);
    else if (key == K_SKIP_L || key == K_SKIP_R)
        move_horizontal(key == K_SKIP_L ? -1 : 1, 1);
    else if (key == K_UP || key == K_DOWN)
        move_vertical(key == K_UP ? 1 : -1);
    else if (key == K_X)
        choose_node();
    else if (key == K_SQUARE) {
        if (arc.catalog.format_version >= 2)
            arc.show_protocol ^= 1;
        else
            report("Protocol not imported", "Протокол не импортирован");
    }
    if (previous != arc.selected && !arc.special.active && !arc.media.playing)
        ui_sound(1);
    if (arc.hub.storage && !arc.special.active && !arc.media.playing &&
        (old_nav.floor != arc.nav.floor || old_nav.segment != arc.nav.segment ||
         old_nav.row != arc.nav.row || old_nav.col != arc.nav.col)) {
        start_move(old_nav);
        save_nav();
    }
}
void archive_tick(int dt) {
    if (!arc.ready || dt < 0)
        return;
    if (arc.language_open) {
        if (dt <= 1000)
            arc.language_ms += (uint32_t)dt;
        return;
    }
    if (arc.about.pack) {
        if (about_tick(&arc.about, dt) > 0) {
            about_close(&arc.about);
            site_theme();
            cancel_touch();
        } else if (arc.about.suspended)
            sound_theme_pause(1);
        return;
    }
    if (dt > 1000)
        cancel_touch();
    else {
        /* Update the original camera-reset target even during movement or
           selection (their render loops return before the general tick). */
        arc.tilt += (arc.tilted - arc.tilt) * fminf(1.f, dt * .009f);
        if (fabsf(arc.tilt - arc.tilted) < .001f)
            arc.tilt = (float)arc.tilted;
    }
    menu_sync(dt);
    if (arc.selection_action) {
        tick_selection(dt);
        return;
    }
    if (arc.idle_fly) {
        if (dt <= 1000) {
            unsigned was = arc.idle_fly;
            arc.idle_fly += (unsigned)dt;
            if (was < 301 && arc.idle_fly >= 301)
                ui_sound(30);
        }
        if (arc.idle_fly >= 601) {
            arc.idle_fly = 0;
            if (idle_open(&arc.idle, arc.assets, arc.idle_choice))
                sound_theme_stop();
            cancel_touch();
        }
        return;
    }
    if (arc.idle.active) {
        int r = idle_tick(&arc.idle, dt);
        if (r) {
            idle_close(&arc.idle);
            site_theme();
            cancel_touch();
            if (r < 0)
                report("Idle audio failed", "Ошибка звука фоновой сцены");
        }
        return;
    }
    if (archive_mode() != 0 || dt > 1000 || hub_view_manual_held()) {
        arc.idle_ms = 0;
        arc.idle_frame_next = LV_SITE_IDLE_EMOTE_FRAMES;
        motion_close(&arc.hub.idle_motion);
    } else if (arc.hub.storage) {
        arc.idle_ms += (unsigned)dt;
        if (arc.hub.idle_motion.active) {
            motion_tick(&arc.hub.idle_motion, dt);
            if (!arc.hub.idle_motion.active)
                motion_close(&arc.hub.idle_motion);
        }
        unsigned idle_frames = site_clock_frames(arc.idle_ms);
        if (idle_frames >= LV_SITE_IDLE_MEDIA_FRAMES) {
            /* Original site_run checks >=500 and no pending idle load.
               Native loads are synchronous, so an already-playing emote
               does not postpone the screensaver. */
            arc.idle_ms = 0;
            arc.idle_frame_next = LV_SITE_IDLE_EMOTE_FRAMES;
            motion_close(&arc.hub.idle_motion);
            IdleChoice c = idle_pick(arc.site, arc.session.progress.polytan, &arc.idle_rng);
            if (arc.idle_orb_ok) {
                char candidate[512];
                int available;
                if (c.video)
                    available = idle_video_path(arc.assets, c, candidate, sizeof candidate);
                else {
                    char folder[480];
                    available = idle_voice_folder(arc.assets, c, folder, sizeof folder);
                    if (available) {
                        int n = snprintf(candidate, sizeof candidate, "%s/content.tsv", folder);
                        available = n >= 0 && (size_t)n < sizeof candidate;
                    }
                }
                FILE *f = available ? fopen(candidate, "rb") : NULL;
                if (f) {
                    fclose(f);
                    arc.idle_choice = c;
                    arc.idle_fly = 1;
                    arc.idle_x = 190 * cosf(arc.seconds * .5f);
                    arc.idle_y = 100 * sinf(arc.seconds * .5f);
                    cancel_touch();
                    return;
                }
            } else if (idle_open(&arc.idle, arc.assets, c)) {
                sound_theme_stop();
                cancel_touch();
                return;
            }
        } else if (idle_frames >= arc.idle_frame_next && !arc.hub.idle_motion.active) {
            /* Original site_run requests random idle after >=100 loops
               whenever the spare slot is available. There is no separate
               7.5 second repeat timer. For a partial private asset import,
               attempt a missing pack at most once per logical loop. */
            static const unsigned kinds[] = {32, 27, 2, 28, 3,  20, 26, 23, 17, 21,
                                             18, 19, 7, 29, 22, 25, 4,  5,  6};
            arc.idle_anim_rng = arc.idle_anim_rng * 1103515245u + 12345u;
            unsigned r = ((arc.idle_anim_rng >> 16) & 32767u) % 38,
                     k = (r & 1u) ? kinds[r / 2] : 13;
            if (motion_load_idle(&arc.hub.idle_motion, arc.assets, k) == 1)
                motion_start(&arc.hub.idle_motion, 0);
            arc.idle_frame_next = idle_frames + 1;
        }
    }
    if (arc.tak.rig.storage) {
        int r = tak_tick(&arc.tak, dt);
        if (r) {
            const SiteNode *n = arc.tak_node;
            arc.tak_node = NULL;
            tak_close(&arc.tak);
            close_media();
            if (r == 1 && n)
                done_node(n);
            else
                report("TaK audio failed", "Ошибка звука TaK");
        } else
            arc.media.ms = (int)(arc.tak.rig.ms > 3100 ? arc.tak.rig.ms - 3100 : 0);
        return;
    }
    if (arc.ending.storage) {
        unsigned before = arc.ending.ms;
        if (end_dialog_tick(&arc.ending, dt) < 0) {
            end_dialog_close(&arc.ending);
            arc.ending_node = NULL;
            arc.ending_counted = 0;
            site_theme();
            cancel_touch();
            report("Ending audio failed; depth unchanged", "Ошибка звука эпилога; глубина прежняя");
            return;
        }
        if (before < arc.ending.ready && arc.ending.ms >= arc.ending.ready)
            (void)ending_commit();
        return;
    }
    if (arc.title.storage) {
        title_tick(&arc.title, dt);
        if (arc.title.phase == TITLE_DONE) {
            title_close(&arc.title);
            restore_cursor();
            cancel_touch();
            hub_start_intro(&arc.hub);
            site_theme();
            if (arc.hub.intro)
                ui_sound(32);
        }
        return;
    }
    if (arc.hub.intro) {
        hub_tick(&arc.hub, dt);
        if (arc.hub.paused) {
            sound_pause(1);
            sound_theme_pause(1);
        }
        if (!arc.hub.intro) {
            arc.seconds = arc.hub.intro_ms * .001f;
            cancel_touch();
        }
        return;
    }
    if (arc.special.active) {
        special_event(special_tick(&arc.special, dt));
        return;
    }
    Motion *m = &arc.hub.movement;
    if (m->active) {
        unsigned before = m->ms;
        motion_tick_navigation(m, dt);
        if (m->paused) {
            sound_pause(1);
            sound_theme_pause(1);
            return;
        }
        /* Keep sound cues on the source timeline while interpolating the camera. */
        unsigned old_frame = before / 100, new_frame = m->ms / 100;
        unsigned delay = (m->kind == 0 ? 12 : m->kind == 1 ? 13 : 10);
        unsigned steps = (m->kind == 0 ? 9 : m->kind == 1 ? 12 : m->kind == 2 ? 25 : 26);
        float fraction = motion_navigation_fraction(m);
        if (m->kind < 2) {
            arc.hub_floor = arc.motion_floor + (arc.floor - arc.motion_floor) * fraction;
            if (old_frame < delay + 1 && new_frame >= delay + 1)
                ui_sound(8);
            if (old_frame < delay + 3 && new_frame >= delay + 3)
                ui_sound(9);
            if (m->kind == 1 && old_frame < delay + steps + 1 && new_frame >= delay + steps + 1)
                ui_sound(10);
        } else {
            float diff = remainderf(TAU * arc.nav.segment / 8.f - arc.motion_yaw, TAU);
            arc.yaw = remainderf(arc.motion_yaw + diff * fraction, TAU);
            for (unsigned i = 0; i <= 21; i += 7)
                if (old_frame < delay + i + 1 && new_frame >= delay + i + 1)
                    ui_sound(11);
        }
        if (!m->active) {
            arc.hub_floor = arc.floor;
            arc.yaw = TAU * arc.nav.segment / 8;
            cancel_touch();
        }
        if (dt > 0)
            arc.seconds = fmodf(arc.seconds + dt * .001f, 8192.f);
        return;
    }
    if (dt > 1000) {
        if (sound_theme_state() == 1) {
            sound_theme_pause(1);
            arc.theme_suspended = 1;
        }
        if (arc.media.playing) {
            arc.media.paused = 1;
            sound_pause(1);
            if (arc.media_native)
                arc.media_suspended = 1;
            if (arc.menu)
                arc.was_paused = 1;
        }
        cancel_touch();
        return;
    }
    if (arc.theme_suspended) {
        sound_theme_pause(0);
        arc.theme_suspended = 0;
    }
    arc.seconds = fmodf(arc.seconds + dt * .001f, 8192.f);
    arc.hub_floor += (arc.floor - arc.hub_floor) * fminf(1.f, dt * .009f);
    float target = TAU * (arc.hub.storage ? arc.nav.segment : (int)(arc.slot % 8)) / 8.f;
    arc.yaw = remainderf(arc.yaw + remainderf(target - arc.yaw, TAU) * fminf(1.f, dt * .01f), TAU);
    if (arc.notice > 0)
        arc.notice -= dt;
    if (arc.media.playing && !arc.media.paused) {
        /* Worker failure is different from normal EOF (active=0, failed=0).
           Never grant seen/dependency or epilogue credit after broken audio. */
        if (arc.media_started && arc.media_audio) {
            SoundStats foreground;
            sound_stats(false, &foreground);
            if (foreground.failed) {
                snprintf(
                    arc.audio_error, sizeof arc.audio_error, "%.15s/%.5s: Audio stream failed %08X",
                    arc.selected ? arc.selected->name : "Node",
                    arc.selected ? arc.selected->id : "?", (unsigned)foreground.last_output_error);
                close_media();
                report(arc.audio_error, "Ошибка аудио; прогресс прежний");
                arc.notice = 10000;
                return;
            }
#ifdef __vita__
            /* Preserve actual content through prefill/priming and final
               device drain. This clock excludes silence/zero padding. */
            unsigned playhead = (unsigned)arc.media.ms;
            int progress =
                media_audio_advance(&foreground, arc.media_audio_rate, (unsigned)arc.media_duration,
                                    arc.clip.file != NULL, (unsigned)dt, &playhead);
            if (progress == MEDIA_AUDIO_ERROR) {
                close_media();
                report("Incomplete audio; progress unchanged", "Неполное аудио; прогресс прежний");
                arc.notice = 10000;
                return;
            }
            arc.media.ms = (int)playhead;
            if (progress == MEDIA_AUDIO_WAIT)
                return;
#endif
        }
#ifdef __vita__
        else
            arc.media.ms += dt;
#else
        arc.media.ms += dt;
#endif
        if (arc.media.ms >= arc.media_duration) {
            uint32_t probe;
            if (arc.clip.file &&
                !clip_draw(&arc.clip, &probe, 1, 0, 0, 1, 1, (uint32_t)(arc.media_duration - 1))) {
                close_media();
                report("Unreadable media", "Ошибка чтения медиа");
                return;
            }
            const SiteNode *n = arc.selected;
            if (arc.media_native && n && !n->trigger) {
                sound_stop();
                if (!commit_node(n)) {
                    close_media();
                    return;
                }
                arc.media.ms = 0;
                arc.media.paused = 1;
                arc.media_started = 0;
                arc.media_suspended = 0;
                cancel_touch();
            } else {
                close_media();
                if (n) {
                    done_node(n);
                    if (!n->trigger)
                        open_links(n);
                }
            }
        }
    }
}
static void archive_caption(Scene *s) {
    s->subtitle = "";
    s->cue_progress = 0;
    if (arc.subtitle_mode == SUB_OFF || arc.language_open)
        return;
    const char *key = NULL;
    uint32_t ms = 0;
    int ordinary = 0;
    if (arc.idle.active) {
        if (arc.idle.choice.video)
            key = arc.idle.choice.id;
        else if (arc.idle.choice.site == 0) {
            const SiteNode *n = site_find(&arc.catalog, arc.idle.choice.id);
            if (n)
                key = n->name;
        }
        /* Site B BV authentic gate/polytan voice slots have no WebVTT source. */
        else
            key = arc.idle.choice.id;
        ms = arc.idle.ms;
    } else if (arc.tak.rig.storage && arc.tak.started && arc.tak.rig.ms < arc.tak.rig.outro) {
        if (arc.tak_node)
            key = arc.tak_node->name;
        ms = (unsigned)arc.media.ms;
        ordinary = 1;
    } else if (arc.ending.storage && arc.ending.ms >= 3100u && arc.ending.ms < arc.ending.outro) {
        /* Web port maps only the fixed initial phrase to Xa0001.
           Native dynamic name audio follows; no fabricated caption for it. */
        key = "Xa0001";
        uint32_t now = arc.ending.ms;
        if (now < 3100u)
            return;
        ms = now - 3100u;
        if (arc.ending.first_phrase_ms && ms >= arc.ending.first_phrase_ms)
            return;
    } else if (arc.special.active && arc.special.kind == SPECIAL_CREDITS) {
        key = "Endroll";
        ms = arc.special.ms;
    } else if (arc.media.playing && arc.media_started) {
        if (arc.selected)
            key = arc.selected->name;
        ms = (unsigned)arc.media.ms;
        ordinary = 1;
    }
    if (!key)
        return;
    SubtitleCue cue = subtitle_at(&arc.subtitles, key, arc.subtitle_mode, ms);
    if (cue.text) {
        s->subtitle = cue.text;
        s->cue_progress = (float)(ms - cue.start) / (cue.end - cue.start);
        return;
    }
    /* Genuine empty intervals remain blank; legacy TSV used only if there
       is no matching full-track subtitle pack, for previous partial imports. */
    if (!ordinary || subtitle_has(&arc.subtitles, key, arc.subtitle_mode) ||
        (arc.subtitle_mode == SUB_RU && subtitle_has(&arc.subtitles, key, SUB_EN)))
        return;
    Game g = arc.media;
    g.lang = arc.subtitle_mode;
    g.ms = (int)ms;
    s->subtitle = game_caption(&arc.captions, &g);
    if (*s->subtitle)
        for (int i = 0; i < arc.captions.c; ++i) {
            const Cue *c = arc.captions.cues + i;
            if (c->text == s->subtitle) {
                s->cue_progress = (float)(g.ms - c->start) / (c->end - c->start);
                break;
            }
        }
}
uint32_t archive_caption_revision(void) {
    Scene s = {0};
    archive_caption(&s);
    return render_media_caption_revision(&s);
}
static void archive_scene(Scene *s) {
    *s = (Scene){.archive = 1,
                 .site = (int)arc.site,
                 .floor = (int)arc.floor,
                 .slot = (int)arc.slot,
                 .yaw = arc.yaw,
                 .seconds = arc.seconds,
                 .tilt = arc.tilt,
                 .lang = arc.lang,
                 .subtitle_mode = arc.subtitle_mode,
                 .jump = arc.jump,
                 .jump_floor = arc.jump_floor,
                 .menu = arc.menu,
                 .menu_pos = arc.menu_pos,
                 .change_prompt = arc.change_prompt,
                 .prompt_yes = arc.prompt_yes,
                 .front_enabled = arc.front_on,
                 .rear_enabled = arc.rear_on,
                 .wordlink = arc.links != NULL,
                 .word_pos = arc.word_pos};
    s->view_motion = hub_get_view_motion();
    s->jump_button = arc.front_on && archive_mode() == 0 && !hub_view_manual_held();
    s->native_hub = arc.hub.storage != NULL;
    s->hub_pick = s->native_hub ? &arc.hub : NULL;
    s->hub_floor = arc.hub_floor;
    s->hub_col = arc.hub.storage ? arc.nav.col : 0;
    s->hub_segment = arc.hub.storage ? arc.nav.segment : (int)(arc.slot % 8);
    if (arc.selected && visible(arc.selected)) {
        s->node_id = arc.selected->id;
        s->node_name = arc.selected->name;
    }
    site_render_cache(s, &arc.render_cache, &arc.catalog, &arc.session.progress, arc.site);
    if (arc.selected) {
        snprintf(arc.label, sizeof arc.label, "%s / %s", arc.selected->name, arc.selected->id);
        s->title = arc.label;
        s->kind = arc.lang ? "ПРИВАТНЫЙ КАТАЛОГ" : "PRIVATE CATALOG";
    } else
        s->title = arc.lang ? "НЕТ ДОСТУПНЫХ УЗЛОВ" : "NO VISIBLE RECORDS";
    s->show_protocol = arc.show_protocol;
    if (arc.selected && arc.show_protocol)
        for (unsigned i = 0; i < 3; ++i)
            s->protocol[i] = arc.selected->protocol_lines[i];
    if (arc.notice > 0)
        s->notice = arc.lang ? arc.notice_ru : arc.notice_en;
    if (arc.links)
        for (unsigned i = 0; i < 3; ++i)
            s->choices[i] = arc.links->words[i];
    s->playing = arc.media.playing;
    s->paused = arc.media.paused;
    s->media_native = arc.media_native;
    s->media_left = arc.media_left;
    s->media_side = arc.media_side;
    s->media_layout = arc.media_layout;
    s->media_layout_from = arc.media_layout_from;
    s->media_layout_elapsed = media_layout_elapsed();
    s->media_started = arc.media_started;
    s->progress = arc.media_duration > 0 ? (float)arc.media.ms / arc.media_duration : 0.f;
    archive_caption(s);
}
void archive_touch(const TouchFrame *f) {
    if (arc.ready && f && arc.language_open) {
        Scene blank = {0};
        TouchEvents e = touch_update(&arc.touch, f, &blank, 1, 0);
        int hit = render_language_hit(e.tap_x, e.tap_y);
        if (hit == 3 || hit == arc.language_pos)
            language_confirm();
        else if (hit >= 0 && hit < 3)
            arc.language_pos = hit;
        return;
    }
    if (!arc.ready || !f || menu_busy() || arc.about.pack || arc.selection_action ||
        arc.idle.active || arc.idle_fly || arc.tak.rig.storage) {
        touch_double_reset(&arc.double_tap);
        return;
    }
    if (f->front_count) {
        arc.idle_ms = 0;
        arc.idle_frame_next = LV_SITE_IDLE_EMOTE_FRAMES;
        motion_close(&arc.hub.idle_motion);
    }
    if (arc.ending.storage || arc.special.active) {
        touch_double_reset(&arc.double_tap);
        /* A single front tap can only focus an option; it never acts as OK.
           Rear holds and swipes are blocked in fixed-camera special scenes. */
        int sskn = arc.special.active && arc.special.kind == SPECIAL_SSKN &&
                   !arc.special.sskn.loading && !arc.special.sskn.paused;
        int end = arc.ending.storage && arc.ending.ms >= arc.ending.ready && arc.ending.presented &&
                  !arc.ending.paused;
        Scene blank = {0};
        TouchEvents e = touch_update(&arc.touch, f, &blank, arc.front_on && (sskn || end), 0);
        if (e.tap_x >= 0) {
            if (sskn && e.tap_x >= 620 && e.tap_x <= 840 && e.tap_y >= 375 && e.tap_y <= 515) {
                (void)special_key(&arc.special, e.tap_y < 450 ? K_UP : K_DOWN);
            } else if (end && e.tap_x >= 380 && e.tap_x <= 580) {
                if (e.tap_y >= 135 && e.tap_y <= 210)
                    ending_command(K_UP);
                else if (e.tap_y >= 315 && e.tap_y <= 410)
                    ending_command(K_DOWN);
            }
        }
        return;
    }
    if (arc.media.playing && arc.media_native && !arc.menu) {
        touch_double_reset(&arc.double_tap);
        Scene blank = {0};
        TouchEvents e =
            touch_update(&arc.touch, f, &blank, arc.front_on && !arc.media_suspended, 0);
        if (e.tap_x >= 120 && e.tap_x < 360 && e.tap_y >= 340 && e.tap_y <= 520 &&
            (!arc.clip.file || arc.media.paused)) {
            arc.media_side = 0;
            arc.media_left = e.tap_y >= 445;
        } else if (e.tap_x >= 300 && e.tap_y >= 100 && e.tap_y <= 500 && native_media_has_words()) {
            /* Focus the nearest word in the currently displayed original layout. */
            static const float xy[6][3][2] = {{{-.7f, .7f}, {.5f, -.55f}, {.85f, -1.08f}},
                                              {{.03f, -.35f}, {-.08f, .15f}, {.68f, -.8f}},
                                              {{.84f, -1.08f}, {-.7f, .7f}, {.5f, -.58f}},
                                              {{.66f, -.82f}, {.015f, -.35f}, {-.08f, .12f}},
                                              {{.5f, -.55f}, {.85f, -1.08f}, {-.7f, .7f}},
                                              {{-.08f, .15f}, {.68f, -.8f}, {.03f, -.35f}}};
            unsigned old = (unsigned)arc.media_layout % 6, best = 0;
            float dist = 1e20f;
            for (unsigned i = 0; i < 3; i++) {
                float x = 480 + xy[old][i][0] * 174.17f, y = 272 - xy[old][i][1] * 174.17f;
                float dx = e.tap_x - x, dy = e.tap_y - y, d = dx * dx + dy * dy;
                if (d < dist) {
                    dist = d;
                    best = i;
                }
            }
            if (dist < 30000 && !media_layout_busy()) {
                arc.media_side = 1;
                media_layout_change((int)((old / 3) * 3 + best));
            }
        }
        return;
    }
    if (arc.change_prompt || arc.hub.intro || arc.hub.movement.active) {
        touch_double_reset(&arc.double_tap);
        return;
    }
    if (arc.title.storage) {
        touch_double_reset(&arc.double_tap);
        if (arc.front_on) {
            title_touch(&arc.title, f);
            play_title_cue();
        }
        return;
    }
    Scene s;
    archive_scene(&s);
    TouchEvents e = touch_update(&arc.touch, f, &s, arc.front_on && !archive_mode(),
                                 arc.rear_on && !arc.menu && !arc.media.playing);
    if (e.front_cancelled || (e.rear_pressed & TOUCH_R2) || e.ring || e.floor ||
        (e.tap_x >= 0 && e.focus_slot < 0))
        touch_double_reset(&arc.double_tap);
    if (e.jump_pressed) {
        touch_double_reset(&arc.double_tap);
        archive_extra(EX_JUMP);
        return;
    }
    if (e.ring)
        archive_key(e.ring > 0 ? K_RIGHT : K_LEFT);
    else if (e.floor)
        archive_key(e.floor > 0 ? K_UP : K_DOWN);
    else if (e.focus_slot >= 0) {
        const SiteNode *n = site_at(&arc.catalog, arc.site, arc.floor, (unsigned)e.focus_slot);
        if (visible(n) && site_access(n, &arc.session.progress) == SITE_OK) {
            if (n != arc.selected) {
                reset_camera_tilt();
                if (arc.hub.storage) {
                    SiteNav before = arc.nav;
                    if (site_nav_focus_touch(&arc.nav, n->pos)) {
                        sync_nav();
                        save_nav();
                        if (before.segment != arc.nav.segment) {
                            start_move(before);
                            touch_double_reset(&arc.double_tap);
                            return; /* don't open while the newly selected side rotates */
                        }
                        ui_sound(1);
                    }
                } else {
                    select_node(n);
                    ui_sound(1);
                }
            }
            /* A front tap selects only. A second deliberate release on the
               identical accessible node opens via the original physical path. */
            if (arc.selected == n) {
                if (touch_double_feed(&arc.double_tap, n->index, f->ms))
                    archive_key(K_X);
            } else
                touch_double_reset(&arc.double_tap);
        } else
            touch_double_reset(&arc.double_tap);
    }
}
void archive_render(uint32_t *fb, int stride) {
    if (arc.language_open) {
#ifdef __vita__
        if (lv_gpu_language(&arc.title, &arc.hub, arc.language_pos, arc.subtitle_available,
                            arc.language_ms))
            return;
#endif
        language_picker_draw(&arc.title, &arc.hub, fb, stride, arc.language_pos,
                             arc.subtitle_available, arc.language_ms);
        return;
    }
    if (arc.about.pack) {
#ifdef __vita__
        if (lv_gpu_about(&arc.about))
            return;
#endif
        if (!about_draw(&arc.about, fb, stride, LV_WIDTH, LV_HEIGHT)) {
            about_close(&arc.about);
            site_theme();
        }
        return;
    }
    if (arc.idle.active) {
#ifdef __vita__
        Scene caption = {0};
        archive_caption(&caption);
        if (lv_gpu_idle(&arc.idle, &caption))
            return;
#endif
        if (!idle_draw(&arc.idle, fb, stride)) {
            idle_close(&arc.idle);
            site_theme();
        } else {
            Scene s = {0};
            archive_caption(&s);
            render_media_caption(fb, stride, &s);
        }
        return;
    }
#ifdef __vita__
    if (arc.tak.rig.storage) {
        Scene caption = {0};
        if (arc.tak.rig.ms >= 3100 && arc.tak.rig.ms < arc.tak.rig.outro)
            archive_caption(&caption);
        if (lv_gpu_end_dialog(&arc.tak.rig, 1, &caption))
            return;
    }
#endif
    if (arc.tak.rig.storage && tak_draw(&arc.tak, fb, stride)) {
        if (arc.tak.rig.ms >= 3100 && arc.tak.rig.ms < arc.tak.rig.outro) {
            Scene s;
            archive_scene(&s);
            render_media_caption(fb, stride, &s);
        }
        return;
    }
#ifdef __vita__
    if (arc.ending.storage) {
        Scene caption = {0};
        archive_caption(&caption);
        if (lv_gpu_end_dialog(&arc.ending, 0, &caption))
            return;
    }
#endif
    if (arc.ending.storage && end_dialog_draw(&arc.ending, fb, stride)) {
        Scene s = {0};
        archive_caption(&s);
        render_media_caption(fb, stride, &s);
        return;
    }
    if (arc.title.storage) {
#ifdef __vita__
        if (lv_gpu_title(&arc.title))
            return;
#endif
        title_draw(&arc.title, fb, stride);
        return;
    }
    if (arc.special.active) {
#ifdef __vita__
        Scene caption = {0};
        archive_caption(&caption);
        if (special_draw_gpu(&arc.special, &caption))
            return;
#endif
        if (special_draw(&arc.special, fb, stride)) {
            Scene s = {0};
            archive_caption(&s);
            render_media_caption(fb, stride, &s);
            return;
        }
    }
    Scene s;
    archive_scene(&s);
    if (arc.hub.storage && !arc.media.playing) {
#ifdef __vita__
        /* Original floating menu and Vita-only panels composite over
           the live GPU hub. No CPU scene raster or full-frame upload.
           The reference path remains available on allocation/driver error. */
        if (arc.idle_fly &&
            lv_gpu_idle_fly(&arc.hub, &s, arc.idle_orb, arc.idle_x, arc.idle_y, arc.idle_fly - 1))
            return;
        if (!arc.idle_fly) {
            if (s.menu || s.wordlink || s.change_prompt || arc.menu_art.visible) {
                if (lv_gpu_menu(&arc.hub, &s, &arc.menu_art, arc.session.progress.upgrade,
                                arc.change_prompt, arc.prompt_yes))
                    return;
            } else if (lv_gpu_hub(&arc.hub, &s))
                return;
        }
#endif
        hub_draw(&arc.hub, &s, fb, stride);
        if (!arc.hub.intro) {
            if (arc.menu_art.visible) {
                Scene overlay = s;
                overlay.menu = overlay.change_prompt = 0;
                if (!arc.notice)
                    overlay.notice = NULL;
                render_hub_overlays(fb, stride, &overlay);
                (void)menu_art_draw(&arc.menu_art, fb, stride, arc.session.progress.upgrade,
                                    arc.change_prompt, arc.prompt_yes);

            } else
                render_hub_overlays(fb, stride, &s);
        }
        if (arc.idle_fly)
            idle_orb_draw(arc.idle_orb, arc.idle_x, arc.idle_y, arc.idle_fly - 1, fb, stride);
        return;
    }
#ifdef __vita__
    if (arc.media.playing && arc.menu && arc.media_view.storage) {
        const char *words[3] = {NULL, NULL, NULL};
        if (arc.selected)
            for (unsigned i = 0; i < 3; i++)
                words[i] = arc.selected->words[i][0] ? arc.selected->words[i] : NULL;
        if (lv_gpu_media_menu(&arc.media_view, &s, &arc.clip, (unsigned)arc.media.ms,
                              (unsigned)arc.media_duration, words))
            return;
    }
#endif
    if (arc.media.playing && !arc.menu && arc.media_view.storage) {
        const char *words[3] = {NULL, NULL, NULL};
        if (arc.selected)
            for (unsigned i = 0; i < 3; i++)
                words[i] = arc.selected->words[i][0] ? arc.selected->words[i] : NULL;
#ifdef __vita__
        /* Both listening and movie scenes share the native reference
           geometry; movies retain exact LVC decode and 320x240 pixel content. */
        if (lv_gpu_media(&arc.media_view, &s, &arc.clip, (unsigned)arc.media.ms,
                         (unsigned)arc.media_duration, words))
            return;
#endif
        int r = media_view_draw(&arc.media_view, &s, &arc.clip, (unsigned)arc.media.ms,
                                (unsigned)arc.media_duration, words, fb, stride);
        if (r > 0) {
            if (s.media_started)
                render_media_caption(fb, stride, &s);
            return;
        }
        if (r < 0) {
            close_media();
            report("Unreadable media", "Ошибка чтения медиа");
            return;
        }
    }
    render(fb, stride, &s);
    if (arc.ready && !arc.menu && arc.media.playing && arc.clip.file && fb && stride >= LV_WIDTH)
        if (!clip_draw(&arc.clip, fb, stride, 49, 165, 384, 216, (uint32_t)arc.media.ms)) {
            close_media();
            report("Unreadable media", "Ошибка чтения медиа");
        }
}
void archive_close(void) {
    if (!arc.ready)
        return;
    subtitle_close(&arc.subtitles);
    about_close(&arc.about);
    menu_art_free(&arc.menu_art);
    idle_close(&arc.idle);
    close_media();
    tak_close(&arc.tak);
    media_view_close(&arc.media_view);
    end_dialog_close(&arc.ending);
    special_close(&arc.special);
    title_close(&arc.title);
    hub_close(&arc.hub);
    sound_shutdown();
    arc.ready = 0;
}
int archive_status(char *out, unsigned cap) {
    if (!arc.ready)
        return 0;
    int n = snprintf(out, cap, "%u %u %u %u %d %s", arc.site, arc.floor, arc.slot,
                     (unsigned)arc.session.progress.gates,
                     arc.selected ? site_viewed(arc.selected, &arc.session.progress) : 0,
                     arc.selected ? arc.selected->id : "-");
    return n >= 0 && (unsigned)n < cap;
}

int archive_title_status(char *out, unsigned cap) {
    if (!arc.ready || !arc.title.storage)
        return 0;
    int n = snprintf(out, cap, "%d %d %d %d %d %d", arc.title.phase, arc.title.selection,
                     arc.title.row, arc.title.col, arc.title.name_len, arc.title.can_load);
    return n >= 0 && (unsigned)n < cap;
}

int archive_nav_status(char *out, unsigned cap) {
    if (!arc.ready || !arc.hub.storage)
        return 0;
    int n =
        snprintf(out, cap, "%d %d %d %d", arc.nav.floor, arc.nav.segment, arc.nav.row, arc.nav.col);
    return n >= 0 && (unsigned)n < cap;
}

int archive_motion_status(char *out, unsigned cap) {
    if (arc.hub.intro) {
        int n = snprintf(out, cap, "1 54 %u %u %.5f %.5f", arc.hub.intro_ms,
                         hub_intro_frame_id(&arc.hub), arc.yaw, arc.hub_floor);
        return n >= 0 && (unsigned)n < cap;
    }
    Motion *m = arc.selection_action ? &arc.hub.selection : &arc.hub.movement;
    const MotionFrame *f = motion_frame(m);
    if (!m->storage)
        return 0;
    int n = snprintf(out, cap, "%d %u %u %d %.5f %.5f", m->active,
                     arc.selection_action ? arc.selection_kind : m->kind, m->ms,
                     f ? (int)f->id : -1, arc.yaw, arc.hub_floor);
    return n >= 0 && (unsigned)n < cap;
}

int archive_upgrade_status(void) {
    return arc.ready ? arc.session.progress.upgrade : -1;
}

int archive_parts_status(void) {
    return arc.ready ? arc.session.progress.polytan : -1;
}

int archive_media_status(char *out, unsigned cap) {
    if (!arc.ready || !arc.media.playing)
        return 0;
    int n = snprintf(out, cap, "%d %d %d %d %d %d %d", arc.media_started, arc.media.paused,
                     arc.media_left, arc.media_side, arc.media_layout, arc.media.ms,
                     arc.media_duration);
    return n >= 0 && (unsigned)n < cap;
}

#ifndef __vita__
void archive_idle_seed(uint32_t seed) {
    arc.idle_rng = seed;
    arc.idle_ms = 0;
    arc.idle_frame_next = LV_SITE_IDLE_EMOTE_FRAMES;
}
void archive_anim_seed(uint32_t seed) {
    arc.idle_anim_rng = seed;
    arc.selection_rng = seed;
}
float archive_camera_tilt(void) {
    return arc.tilt;
}
int archive_anim_status(void) {
    const MotionFrame *f = motion_frame(&arc.hub.idle_motion);
    return f ? (int)f->id : -1;
}
#endif
