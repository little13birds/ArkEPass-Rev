#define _POSIX_C_SOURCE 200809L
#include "sonix_app.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <time.h>

static void *cover_worker_fn(void *arg)
{
    sonix_app_t *app = arg;
    setpriority(PRIO_PROCESS, 0, 0);
    unsigned done_seq = 0;
    unsigned ctx_done_seq = 0;

    for (;;) {
        char path[1024];
        int target_px = 0;
        unsigned seq = 0;
        bool is_ctx = false;

        pthread_mutex_lock(&app->cover_mu);
        while (!app->cover_stop &&
               app->cover_req_seq == done_seq &&
               app->ctx_cover_req_seq == ctx_done_seq)
            pthread_cond_wait(&app->cover_cv, &app->cover_mu);
        if (app->cover_stop) {
            pthread_mutex_unlock(&app->cover_mu);
            break;
        }
        if (app->ctx_cover_req_seq != ctx_done_seq) {
            is_ctx = true;
            seq = app->ctx_cover_req_seq;
            snprintf(path, sizeof(path), "%s", app->ctx_cover_req_path);
            target_px = app->ctx_cover_req_px;
        } else {
            seq = app->cover_req_seq;
            snprintf(path, sizeof(path), "%s", app->cover_req_path);
            target_px = app->cover_req_px;
        }
        pthread_mutex_unlock(&app->cover_mu);

        if (!is_ctx) {
            /* Brief yield if user is rapidly skipping tracks */
            struct timespec ts = {.tv_sec = 0, .tv_nsec = 40000000L};
            nanosleep(&ts, NULL);

            pthread_mutex_lock(&app->cover_mu);
            bool superseded = app->cover_stop || (app->cover_req_seq != seq);
            pthread_mutex_unlock(&app->cover_mu);
            if (superseded) {
                done_seq = seq;
                continue;
            }
        }

        sonix_cover_t decoded = {0};
        char media[1024];
        bool ok = epass_cue_ref_media(path,media,sizeof media) && *media && sonix_cover_load(media,target_px,&decoded);
        if (is_ctx)
            ctx_done_seq = seq;
        else
            done_seq = seq;

        pthread_mutex_lock(&app->cover_mu);
        if (is_ctx) {
            if (!app->cover_stop && seq == app->ctx_cover_req_seq && ok) {
                if (app->ctx_cover_ready_has)
                    sonix_cover_free(&app->ctx_cover_ready);
                app->ctx_cover_ready = decoded;
                app->ctx_cover_ready_seq = seq;
                app->ctx_cover_ready_has = true;
            } else {
                sonix_cover_free(&decoded);
            }
        } else {
            if (!app->cover_stop && seq == app->cover_req_seq && ok) {
                if (app->cover_ready_has)
                    sonix_cover_free(&app->cover_ready);
                app->cover_ready = decoded;
                app->cover_ready_seq = seq;
                app->cover_ready_has = true;
            } else {
                sonix_cover_free(&decoded);
            }
        }
        pthread_mutex_unlock(&app->cover_mu);
    }
    return NULL;
}

void cover_worker_start(sonix_app_t *app)
{
    pthread_mutex_init(&app->cover_mu, NULL);
    pthread_cond_init(&app->cover_cv, NULL);
    app->cover_mu_ready = true;
    app->cover_thread_active = pthread_create(&app->cover_thread, NULL, cover_worker_fn, app) == 0;
}

void cover_worker_stop(sonix_app_t *app)
{
    if (app->cover_thread_active) {
        pthread_mutex_lock(&app->cover_mu);
        app->cover_stop = true;
        pthread_cond_broadcast(&app->cover_cv);
        pthread_mutex_unlock(&app->cover_mu);
        pthread_join(app->cover_thread, NULL);
        app->cover_thread_active = false;
    }
    if (app->cover_mu_ready) {
        if (app->cover_ready_has) {
            sonix_cover_free(&app->cover_ready);
            app->cover_ready_has = false;
        }
        if (app->ctx_cover_ready_has) {
            sonix_cover_free(&app->ctx_cover_ready);
            app->ctx_cover_ready_has = false;
        }
        pthread_cond_destroy(&app->cover_cv);
        pthread_mutex_destroy(&app->cover_mu);
        app->cover_mu_ready = false;
    }
}

void request_cover_async(sonix_app_t *app, const char *path, int target_px)
{
    if (!app->cover_mu_ready || !path || !path[0])
        return;
    pthread_mutex_lock(&app->cover_mu);
    snprintf(app->cover_req_path, sizeof(app->cover_req_path), "%s", path);
    app->cover_req_px = target_px;
    ++app->cover_req_seq;
    if (app->cover_ready_has) {
        sonix_cover_free(&app->cover_ready);
        app->cover_ready_has = false;
    }
    pthread_cond_signal(&app->cover_cv);
    pthread_mutex_unlock(&app->cover_mu);
}

void request_ctx_cover_async(sonix_app_t *app, const char *path, int target_px)
{
    if (!app->cover_mu_ready)
        return;
    pthread_mutex_lock(&app->cover_mu);
    if (path && path[0])
        snprintf(app->ctx_cover_req_path, sizeof(app->ctx_cover_req_path), "%s", path);
    else
        app->ctx_cover_req_path[0] = '\0';
    app->ctx_cover_req_px = target_px;
    ++app->ctx_cover_req_seq;
    if (app->ctx_cover_ready_has) {
        sonix_cover_free(&app->ctx_cover_ready);
        app->ctx_cover_ready_has = false;
    }
    pthread_cond_signal(&app->cover_cv);
    pthread_mutex_unlock(&app->cover_mu);
}

static void *cfg_writer_fn(void *user)
{
    sonix_app_t *app = user;
    setpriority(PRIO_PROCESS, 0, 10);
    for (;;) {
        pthread_mutex_lock(&app->cfg_mu);
        while (!app->persist_flags && !app->cfg_stop)
            pthread_cond_wait(&app->cfg_cv, &app->cfg_mu);
        if (!app->persist_flags && app->cfg_stop) {
            pthread_mutex_unlock(&app->cfg_mu);
            break;
        }
        unsigned flags = app->persist_flags;
        app->persist_flags = 0;
        sonix_state_t snap = {0};
        if (flags & SONIX_PERSIST_CFG)
            sonix_state_copy_cfg(&snap, &app->cfg_pending);
        char dir[256];
        snprintf(dir, sizeof(dir), "%s", app->cfg_pending.dir);
        char **qpaths = NULL;
        unsigned qcount = 0;
        if (flags & SONIX_PERSIST_QUEUE) {
            qpaths = app->persist_queue;
            qcount = app->persist_queue_count;
            app->persist_queue = NULL;
            app->persist_queue_count = 0;
        }
        char **favs = NULL;
        size_t fav_count = 0;
        if (flags & SONIX_PERSIST_FAVS) {
            favs = app->persist_favs;
            fav_count = app->persist_fav_count;
            app->persist_favs = NULL;
            app->persist_fav_count = 0;
        }
        sonix_playcount_t *counts = NULL;
        size_t count_len = 0;
        if (flags & SONIX_PERSIST_COUNTS) {
            counts = app->persist_counts;
            count_len = app->persist_count_len;
            app->persist_counts = NULL;
            app->persist_count_len = 0;
        }
        pthread_mutex_unlock(&app->cfg_mu);

        if (flags & SONIX_PERSIST_CFG)
            sonix_state_save_cfg(&snap);
        if (flags & SONIX_PERSIST_QUEUE) {
            sonix_state_t qstate = {0};
            snprintf(qstate.dir, sizeof(qstate.dir), "%s", dir);
            (void)sonix_state_save_queue(&qstate, qpaths, qcount);
            sonix_state_free_queue(qpaths, qcount);
        }
        if (flags & SONIX_PERSIST_FAVS) {
            (void)sonix_state_save_favs_list(dir, favs, fav_count);
            sonix_state_free_favs(favs, fav_count);
        }
        if (flags & SONIX_PERSIST_COUNTS) {
            (void)sonix_state_save_counts_list(dir, counts, count_len);
            sonix_state_free_counts(counts, count_len);
        }
    }
    return NULL;
}

void cfg_writer_start(sonix_app_t *app)
{
    if (pthread_mutex_init(&app->cfg_mu, NULL) != 0)
        return;
    if (pthread_cond_init(&app->cfg_cv, NULL) != 0) {
        pthread_mutex_destroy(&app->cfg_mu);
        return;
    }
    sonix_state_copy_cfg(&app->cfg_pending, &app->state_cfg);
    if (pthread_create(&app->cfg_thread, NULL, cfg_writer_fn, app) != 0) {
        pthread_cond_destroy(&app->cfg_cv);
        pthread_mutex_destroy(&app->cfg_mu);
        return;
    }
    app->cfg_ready = true;
}

static void sync_cfg_from_runtime(sonix_app_t *app)
{
    app->state_cfg.volume = atomic_load(&app->audio.volume);
    app->state_cfg.play_mode = (play_mode_t)atomic_load(&app->audio.play_mode);
    app->state_cfg.cover_visible = app->cover_visible;
    app->state_cfg.vis_mode = app->vis_mode;
    app->state_cfg.lyrics_visible = app->lyrics_visible;
    char cur_path[1024];
    if (music_audio_current_path(&app->audio, cur_path, sizeof(cur_path))) {
        snprintf(app->state_cfg.last_track, sizeof(app->state_cfg.last_track), "%s", cur_path);
        app->state_cfg.last_ms = atomic_load(&app->audio.elapsed_ms);
    }
}

void state_commit(sonix_app_t *app, unsigned flags)
{
    if (!app || !flags || app->recording_session)
        return;
    if (flags & (SONIX_PERSIST_CFG | SONIX_PERSIST_QUEUE))
        sync_cfg_from_runtime(app);

    char **qpaths = NULL;
    unsigned qcount = 0;
    if (flags & SONIX_PERSIST_QUEUE) {
        unsigned qver = atomic_load(&app->audio.queue_version);
        if (qver != app->shown_saved_queue_ver || !app->audio.active) {
            unsigned qidx = 0;
            if (app->audio.active &&
                music_audio_copy_queue(&app->audio, &qpaths, &qcount, &qidx)) {
                app->state_cfg.queue_idx = qidx;
                app->shown_saved_queue_ver = qver;
                flags |= SONIX_PERSIST_CFG;
            } else if (!app->audio.active) {
                app->state_cfg.queue_idx = 0;
                app->shown_saved_queue_ver = qver;
                flags |= SONIX_PERSIST_CFG;
            } else {
                flags &= ~SONIX_PERSIST_QUEUE;
            }
        } else {
            flags &= ~SONIX_PERSIST_QUEUE;
        }
    }

    if (!app->cfg_ready) {
        if (flags & SONIX_PERSIST_CFG)
            sonix_state_save_cfg(&app->state_cfg);
        if (flags & SONIX_PERSIST_QUEUE) {
            sonix_state_save_queue(&app->state_cfg, qpaths, qcount);
            sonix_state_free_queue(qpaths, qcount);
        }
        if (flags & SONIX_PERSIST_FAVS)
            sonix_state_save_favs(&app->state_cfg);
        if (flags & SONIX_PERSIST_COUNTS)
            sonix_state_save_counts(&app->state_cfg);
        return;
    }

    char **favs = NULL;
    size_t fav_count = 0;
    if (flags & SONIX_PERSIST_FAVS)
        favs = sonix_state_clone_favs(&app->state_cfg, &fav_count);

    sonix_playcount_t *counts = NULL;
    size_t count_len = 0;
    if (flags & SONIX_PERSIST_COUNTS)
        counts = sonix_state_clone_counts(&app->state_cfg, &count_len);

    pthread_mutex_lock(&app->cfg_mu);
    if (flags & SONIX_PERSIST_CFG)
        sonix_state_copy_cfg(&app->cfg_pending, &app->state_cfg);
    if (flags & SONIX_PERSIST_QUEUE) {
        sonix_state_free_queue(app->persist_queue, app->persist_queue_count);
        app->persist_queue = qpaths;
        app->persist_queue_count = qcount;
    }
    if (flags & SONIX_PERSIST_FAVS) {
        sonix_state_free_favs(app->persist_favs, app->persist_fav_count);
        app->persist_favs = favs;
        app->persist_fav_count = fav_count;
    }
    if (flags & SONIX_PERSIST_COUNTS) {
        sonix_state_free_counts(app->persist_counts, app->persist_count_len);
        app->persist_counts = counts;
        app->persist_count_len = count_len;
    }
    app->persist_flags |= flags;
    pthread_cond_signal(&app->cfg_cv);
    pthread_mutex_unlock(&app->cfg_mu);
}

void cfg_writer_stop(sonix_app_t *app)
{
    if (!app->cfg_ready)
        return;
    pthread_mutex_lock(&app->cfg_mu);
    app->cfg_stop = true;
    pthread_cond_signal(&app->cfg_cv);
    pthread_mutex_unlock(&app->cfg_mu);
    pthread_join(app->cfg_thread, NULL);
    sonix_state_free_queue(app->persist_queue, app->persist_queue_count);
    sonix_state_free_favs(app->persist_favs, app->persist_fav_count);
    sonix_state_free_counts(app->persist_counts, app->persist_count_len);
    app->persist_queue = NULL;
    app->persist_favs = NULL;
    app->persist_counts = NULL;
    pthread_cond_destroy(&app->cfg_cv);
    pthread_mutex_destroy(&app->cfg_mu);
    app->cfg_ready = false;
}

static int bench_name_cmp(const void *left, const void *right)
{
    return strcmp((const char *)left, (const char *)right);
}

static void *bench_worker(void *data)
{
    sonix_app_t *app = data;
    for (unsigned i = 0; i < app->bench_count; ++i) {
        if (atomic_load(&app->bench_cancel))
            break;
        atomic_store(&app->bench_current, i);
        app->bench_ok[i] = music_audio_benchmark(app->bench_paths[i], 20,
                              &app->bench_cancel, &app->bench_results[i]);
    }
    atomic_store(&app->bench_current, app->bench_count);
    atomic_store_explicit(&app->bench_done, true, memory_order_release);
    return NULL;
}

static void set_bench_status(sonix_app_t *app, const char *msg)
{
    snprintf(app->bench_status_text, sizeof(app->bench_status_text), "%s", msg ? msg : "");
    update_settings(app);
}

void start_benchmark(sonix_app_t *app)
{
    if (app->bench_active)
        return;
    DIR *dir = opendir("/sd/test");
    if (!dir) {
        set_bench_status(app, "请将 test_*.flac 放入 SD 根目录的 test 文件夹");
        notify("未找到 /sd/test");
        return;
    }
    app->bench_count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) && app->bench_count < BENCH_MAX_FILES) {
        const char *name = entry->d_name;
        size_t len = strlen(name);
        if (strncmp(name, "test_", 5) || len < 11 ||
            strcasecmp(name + len - 5, ".flac"))
            continue;
        snprintf(app->bench_names[app->bench_count++], 64, "%.63s", name);
    }
    closedir(dir);
    if (!app->bench_count) {
        set_bench_status(app, "test 文件夹没有 test_*.flac");
        notify("test 文件夹没有 test_*.flac");
        return;
    }
    qsort(app->bench_names, app->bench_count, sizeof(app->bench_names[0]),
          bench_name_cmp);
    for (unsigned i = 0; i < app->bench_count; ++i) {
        snprintf(app->bench_paths[i], sizeof(app->bench_paths[i]),
                 "/sd/test/%s", app->bench_names[i]);
        app->bench_results[i] = (music_decode_benchmark_t){0};
        app->bench_ok[i] = false;
    }
    music_audio_stop(&app->audio);
    atomic_store(&app->bench_cancel, false);
    atomic_store(&app->bench_done, false);
    atomic_store(&app->bench_current, 0);
    app->bench_shown = UINT_MAX;
    if (pthread_create(&app->bench_thread, NULL, bench_worker, app) != 0) {
        set_bench_status(app, "无法启动测试线程");
        return;
    }
    app->bench_active = true;
    update_bench_status(app);
}

void update_bench_status(sonix_app_t *app)
{
    if (!app->bench_active)
        return;
    if (atomic_load_explicit(&app->bench_done, memory_order_acquire)) {
        pthread_join(app->bench_thread, NULL);
        app->bench_active = false;
        unsigned ok = 0;
        for (unsigned i = 0; i < app->bench_count; ++i)
            if (app->bench_ok[i])
                ++ok;
        snprintf(app->bench_status_text, sizeof(app->bench_status_text),
                 "完成 %u/%u (退出查看 profile-last.txt)", ok, app->bench_count);
        update_settings(app);
        return;
    }
    unsigned current = atomic_load(&app->bench_current);
    if (current != app->bench_shown && current < app->bench_count) {
        app->bench_shown = current;
        snprintf(app->bench_status_text, sizeof(app->bench_status_text),
                 "解码中 %u/%u: %s", current + 1, app->bench_count, app->bench_names[current]);
        update_settings(app);
    }
}
