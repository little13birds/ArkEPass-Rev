#define _POSIX_C_SOURCE 200809L
#include "library.h"
#include "epass_cue.h"
#include "epass_storage.h"
#include "epass_catalog.h"
#include "sonix_paths.h"
#include "epass_browse_tags.h"
#include "library_db.h"
#include "search_key.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <sys/resource.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { MAX_TRACKS = 8192, MAX_DEPTH = 16 };

typedef struct {
    char **tracks;
    size_t count;
    size_t cap;
    bool truncated;
    atomic_bool *abort;
    music_library_t *progress_lib;
} scan_acc_t;

static void lock_lib(music_library_t *library)
{
    if (library->mu_ready)
        pthread_mutex_lock(&library->mu);
}

static void unlock_lib(music_library_t *library)
{
    if (library->mu_ready)
        pthread_mutex_unlock(&library->mu);
}

static void lib_report_progress(music_library_t *library, lib_scan_stage_t stage,
                                unsigned done, unsigned total, const char *msg)
{
    if (!library)
        return;
    lock_lib(library);
    if (msg)
        snprintf(library->scan_msg, sizeof(library->scan_msg), "%s", msg);
    atomic_store(&library->scan_stage, (int)stage);
    atomic_store(&library->scan_done, done);
    atomic_store(&library->scan_total, total);
    atomic_fetch_add(&library->scan_seq, 1);
    unlock_lib(library);
}

const char *music_basename(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static void filename_stem(const char *path, char *out, size_t size)
{
    snprintf(out, size, "%s", music_basename(path));
    char *dot = strrchr(out, '.');
    if (dot)
        *dot = '\0';
}

void music_display_title(const char *path, const sonix_tags_t *tags, char *out, size_t size)
{
    if (tags && tags->title[0])
        snprintf(out, size, "%s", tags->title);
    else if (path)
        filename_stem(path, out, size);
    else if (size)
        out[0] = '\0';
}

static bool supported_name(const char *name)
{
    const char *ext = strrchr(name, '.');
    return ext && (!strcasecmp(ext, ".wav") || !strcasecmp(ext, ".mp3") ||
                   !strcasecmp(ext, ".flac") || !strcasecmp(ext, ".ogg") ||
                   !strcasecmp(ext, ".opus") || !strcasecmp(ext, ".m4a") ||
                   !strcasecmp(ext, ".aac") || !strcasecmp(ext, ".aiff") ||
                   !strcasecmp(ext, ".aif"));
}

static int track_order(const void *a, const void *b)
{
    const char *const *left = a;
    const char *const *right = b;
    int order = strcasecmp(*left, *right);
    return order ? order : strcmp(*left, *right);
}

static char *join_path(const char *directory, const char *name)
{
    size_t dir_len = strlen(directory);
    size_t name_len = strlen(name);
    char *path = malloc(dir_len + name_len + 2);
    if (path)
        snprintf(path, dir_len + name_len + 2, "%s/%s", directory, name);
    return path;
}

static bool scan_acc_add(scan_acc_t *acc, char *path)
{
    if (acc->count >= MAX_TRACKS) {
        acc->truncated = true;
        free(path);
        return true;
    }
    if (acc->count == acc->cap) {
        size_t next = acc->cap ? acc->cap * 2 : 32;
        if (next > MAX_TRACKS)
            next = MAX_TRACKS;
        char **tracks = realloc(acc->tracks, next * sizeof *tracks);
        if (!tracks) {
            free(path);
            return false;
        }
        acc->tracks = tracks;
        acc->cap = next;
    }
    acc->tracks[acc->count++] = path;
    return true;
}

/* CUE sheets are still expanded by the music module; only the recursive
 * directory walk and candidate filtering now come from epass_catalog. */
static bool scan_cue(scan_acc_t *acc, const char *cue_path)
{
    epass_cue_t *cue = malloc(sizeof *cue);
    if (!cue)
        return false;
    if (!epass_cue_read(cue_path, cue)) {
        free(cue);
        return true;
    }
    const char *slash = strrchr(cue_path, '/');
    size_t prefix = slash ? (size_t)(slash - cue_path + 1) : 0;
    bool ok = true;
    for (size_t i = 0; ok && i < cue->count; ++i) {
        const epass_cue_track_t *track = &cue->tracks[i];
        if (!supported_name(track->file))
            continue;
        char physical[2048];
        struct stat st;
        int pn = snprintf(physical, sizeof physical, "%.*s%s", (int)prefix, cue_path,
                          track->file);
        if (pn <= 0 || (size_t)pn >= sizeof physical || lstat(physical, &st) ||
            !S_ISREG(st.st_mode))
            continue;
        if (acc->count >= MAX_TRACKS) {
            acc->truncated = true;
            break;
        }
        size_t len = strlen(cue_path) + 4;
        char *ref = malloc(len);
        if (!ref) {
            ok = false;
            break;
        }
        snprintf(ref, len, "%s/%02u", cue_path, track->number);
        ok = scan_acc_add(acc, ref);
    }
    free(cue);
    return ok;
}

static bool catalog_candidate(const char *name, void *user)
{
    (void)user;
    const char *ext = strrchr(name, '.');
    return ext && (!strcasecmp(ext, ".cue") || supported_name(name));
}

static bool catalog_aborted(void *user)
{
    scan_acc_t *acc = user;
    return acc->abort && atomic_load(acc->abort);
}

static void catalog_found(void *user, size_t count, const char *relpath)
{
    scan_acc_t *acc = user;
    if (!acc->progress_lib || (count != 1u && (count % 16u) != 0u))
        return;
    char msg[88];
    snprintf(msg, sizeof(msg), "[1/4] 发现(%zu): %.48s", count, music_basename(relpath));
    lib_report_progress(acc->progress_lib, LIB_STAGE_SCAN_DIR, (unsigned)count, 0u, msg);
}

/* Shared catalog scan -> CUE expansion/audio path list for the SQLite tag
 * index. Ordering, cancellation, depth limits and hidden/symlink skipping
 * follow epass_catalog. */
static bool scan_tree(scan_acc_t *acc, const char *directory)
{
    epass_catalog_scan_options_t opts = {
        .max_depth = MAX_DEPTH,
        .max_entries = MAX_TRACKS,
        .accept = catalog_candidate,
        .aborted = catalog_aborted,
        .abort_user = acc,
        .found = catalog_found,
        .found_user = acc,
    };
    epass_catalog_t catalog;
    epass_catalog_init(&catalog);
    if (!epass_catalog_scan(&catalog, directory, &opts)) {
        epass_catalog_clear(&catalog);
        return false;
    }
    bool okay = true;
    for (size_t i = 0; okay && i < catalog.count; ++i) {
        if (acc->abort && atomic_load(acc->abort))
            break;
        char *full = join_path(directory, catalog.entries[i].relpath);
        if (!full) {
            okay = false;
            break;
        }
        const char *ext = strrchr(full, '.');
        if (ext && !strcasecmp(ext, ".cue")) {
            okay = scan_cue(acc, full);
            free(full);
        } else {
            okay = scan_acc_add(acc, full);
        }
    }
    if (catalog.truncated)
        acc->truncated = true;
    epass_catalog_clear(&catalog);
    return okay;
}

/* Sorted track array includes physical files and stable CUE IDs. Mark the
 * physical source once per cue, without parsing the same sheet per list row. */
static void mark_cue_sources(char **tracks,size_t count,sonix_tags_t *tags)
{
    if (!tracks || !tags) return;
    char previous[1024]="";
    epass_cue_t *cue=NULL;
    for (size_t i=0;i<count;i++) {
        char name[1024];unsigned number;
        if (!epass_cue_ref_id(tracks[i],name,sizeof name,&number) || !strcmp(name,previous)) continue;
        strcpy(previous,name);
        if (!cue) cue=malloc(sizeof *cue);
        if (!cue || !epass_cue_read(name,cue)) continue;
        const char *slash=strrchr(name,'/');
        size_t prefix=slash ? (size_t)(slash-name+1) : 0;
        for (size_t j=0;j<cue->count;j++) {
            char physical[1024];
            int n=snprintf(physical,sizeof physical,"%.*s%s",(int)prefix,name,cue->tracks[j].file);
            if (n<=0 || (size_t)n>=sizeof physical) continue;
            const char *key=physical;
            char **found=bsearch(&key,tracks,count,sizeof tracks[0],track_order);
            if (found) tags[found-tracks].cue_whole=true;
        }
    }
    free(cue);
}

static void ensure_mu(music_library_t *library)
{
    if (!library->mu_ready) {
        pthread_mutex_init(&library->mu, NULL);
        library->mu_ready = true;
    }
}

void music_library_close(music_library_t *library)
{
    if (library->worker_active) {
        atomic_store(&library->abort_scan, true);
        pthread_join(library->worker, NULL);
        library->worker_active = false;
    }
    if (library->mu_ready)
        pthread_mutex_destroy(&library->mu);
    for (size_t i = 0; i < library->count; ++i)
        free(library->tracks[i]);
    for (size_t i = 0; i < library->count * MUSIC_SEARCH_SCOPES; ++i)
        free(library->search_keys ? library->search_keys[i] : NULL);
    free(library->search_keys);
    free(library->tracks);
    free(library->tags);
    free(library->root);
    *library = (music_library_t){0};
}

static void compile_track_scopes(sonix_dicts_t *dicts, const char *path,
                                 const sonix_tags_t *tags,
                                 char *out[MUSIC_SEARCH_SCOPES])
{
    char path_stem[1024];
    snprintf(path_stem, sizeof(path_stem), "%s", path);
    char *dot = strrchr(path_stem, '.');
    if (dot && supported_name(dot))
        *dot = '\0';
    char artist_fields[256];
    snprintf(artist_fields, sizeof(artist_fields), "%s %s",
             tags->artist, tags->album_artist);
    out[0] = sonix_search_compile(dicts, path_stem);
    out[MUSIC_SEARCH_TITLE] = sonix_search_compile(
        dicts, tags->title[0] ? tags->title : music_basename(path_stem));
    out[MUSIC_SEARCH_ARTIST] = sonix_search_compile(dicts, artist_fields);
    out[MUSIC_SEARCH_ALBUM] = sonix_search_compile(dicts, tags->album);
    out[MUSIC_SEARCH_GENRE] = sonix_search_compile(dicts, tags->genre);
}

static bool recording_name(const char *name)
{
    const char *ext=strrchr(name,'.');
    return ext && !strcasecmp(ext,".wav");
}

bool music_library_open_recordings(music_library_t *library,const char *directory)
{
    epass_files_t files={0};
    memset(library,0,sizeof *library);
    if (!epass_files_scan(&files,directory,recording_name)) return false;
    ensure_mu(library);
    library->root=strdup(directory);
    library->tracks=calloc(files.count ? files.count : 1,sizeof *library->tracks);
    library->tags=calloc(files.count ? files.count : 1,sizeof *library->tags);
    bool ok=library->root && library->tracks && library->tags;
    for (size_t i=0;ok && i<files.count;i++) {
        char *path=join_path(directory,files.names[i]);
        if (!path) {ok=false;break;}
        library->tracks[library->count++]=path;
    }
    epass_files_clear(&files);
    if (!ok) {music_library_close(library);return false;}
    atomic_store(&library->version,1);
    return true;
}

bool music_library_open(music_library_t *library, const char *directory, const char *initial)
{
    memset(library, 0, sizeof(*library));
    ensure_mu(library);
    library->root = strdup(directory);
    if (!library->root)
        return false;
    scan_acc_t acc = {0};
    if (!scan_tree(&acc, directory)) {
        for (size_t i = 0; i < acc.count; ++i)
            free(acc.tracks[i]);
        free(acc.tracks);
        music_library_close(library);
        return false;
    }
    if (acc.count > 1)
        qsort(acc.tracks, acc.count, sizeof(*acc.tracks), track_order);
    sonix_tags_t *tags = acc.count ? calloc(acc.count, sizeof(*tags)) : NULL;
    if (acc.count && !tags) {
        for (size_t i = 0; i < acc.count; ++i)
            free(acc.tracks[i]);
        free(acc.tracks);
        music_library_close(library);
        return false;
    }
    for (size_t i = 0; i < acc.count; ++i)
        sonix_tags_read(acc.tracks[i], &tags[i]);
    mark_cue_sources(acc.tracks,acc.count,tags);

    sonix_dicts_t dicts;
    sonix_dicts_open(&dicts);
    char **search_keys = acc.count ? calloc(acc.count * MUSIC_SEARCH_SCOPES, sizeof(*search_keys)) : NULL;
    if (search_keys) {
        for (size_t i = 0; i < acc.count; ++i) {
            compile_track_scopes(&dicts, acc.tracks[i], &tags[i],
                                 &search_keys[i * MUSIC_SEARCH_SCOPES]);
        }
    }
    sonix_dicts_close(&dicts);

    library->tracks = acc.tracks;
    library->tags = tags;
    library->search_keys = search_keys;
    library->count = acc.count;
    library->truncated = acc.truncated;
    for (size_t i = 0; initial && i < library->count; ++i) {
        if (!strcmp(library->tracks[i], initial)) {
            library->selected = i;
            break;
        }
    }
    atomic_store(&library->version, 1);
    return true;
}

static void free_track_arrays(char **tracks, sonix_tags_t *tags, char **search_keys, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        free(tracks ? tracks[i] : NULL);
    for (size_t i = 0; i < count * MUSIC_SEARCH_SCOPES; ++i)
        free(search_keys ? search_keys[i] : NULL);
    free(search_keys);
    free(tracks);
    free(tags);
}

static const char sonix_db_dir[] = SONIX_DATA_DIR;
static const char sonix_db_path[] = SONIX_DATA_DIR "/library.sqlite";
static const char sonix_db_tmp_path[] = SONIX_DATA_DIR "/library.sqlite.scan_tmp";

static void sync_db_dir(void)
{
    int dfd = open(sonix_db_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) {
        (void)fsync(dfd);
        close(dfd);
    }
}

static void *async_scan_worker(void *arg)
{
    music_library_t *library = arg;
    bool force = library->force_rescan;
    /* The progress modal limits UI work. Keep scanning below the UI and
     * real-time audio workers, but avoid starving incremental checks. */
    setpriority(PRIO_PROCESS, 0, force ? 1 : 2);
    lib_report_progress(library, LIB_STAGE_SCAN_DIR, 0u, 0u,
                        force ? "[1/4] 开始扫描音乐目录..." : "[1/4] 增量检查曲库目录...");

    {
        scan_acc_t acc = {.abort = &library->abort_scan, .progress_lib = library};
        bool scanned = scan_tree(&acc, library->root);
        bool dir_aborted = atomic_load(&library->abort_scan);
        if (scanned && !dir_aborted) {
            if (acc.count > 1)
                qsort(acc.tracks, acc.count, sizeof(*acc.tracks), track_order);
            sonix_tags_t *tags = acc.count ? calloc(acc.count, sizeof(*tags)) : NULL;
            char **search_keys = acc.count ? calloc(acc.count * MUSIC_SEARCH_SCOPES, sizeof(*search_keys)) : NULL;
            if (!acc.count || (tags && search_keys)) {
                mark_cue_sources(acc.tracks,acc.count,tags);
                bool atomic_db = force;
                bool swap_later = true;
                lock_lib(library);
                swap_later = (library->count > 0) || force;
                if (!swap_later) {
                    library->tracks = acc.tracks;
                    library->tags = tags;
                    library->search_keys = search_keys;
                    library->count = acc.count;
                    library->truncated = acc.truncated;
                }
                unlock_lib(library);
                if (!swap_later) {
                    atomic_store(&library->scanning, false);
                    atomic_fetch_add(&library->version, 1);
                }

                for (int wait_i = 0; wait_i < 4 && !atomic_load(&library->abort_scan); ++wait_i) {
                    (void)mkdir(sonix_db_dir, 0755);
                    if (access(sonix_db_dir, W_OK) == 0 || errno == EROFS)
                        break;
                    struct timespec ts = {.tv_sec = 0, .tv_nsec = 200000000L};
                    nanosleep(&ts, NULL);
                }

                /* Purge any stale temporary DB before rebuilding or incremental checks. */
                if (access(sonix_db_dir, W_OK) == 0)
                    music_db_purge(sonix_db_tmp_path);

                lib_report_progress(library, LIB_STAGE_INDEX_TAGS, 0u, (unsigned)acc.count,
                                    force ? "[2/4] 解析音频标签与索引..."
                                          : "[2/4] 校验标签与搜索缓存...");

                const char *target_db = atomic_db ? sonix_db_tmp_path : sonix_db_path;
                bool rebuilt = false;
                music_db_t *db = music_db_open(target_db, &rebuilt);
                bool db_ok = db && music_db_begin(db);
                if (!db_ok && !atomic_load(&library->abort_scan) && access(sonix_db_dir, W_OK) == 0) {
                    music_db_close(db);
                    music_db_purge(target_db);
                    bool retry_rebuilt = false;
                    db = music_db_open(target_db, &retry_rebuilt);
                    db_ok = db && music_db_begin(db);
                    rebuilt = rebuilt || retry_rebuilt || db_ok;
                }
                atomic_store(&library->db_rebuilt, rebuilt || force);
                sonix_dicts_t dicts;
                sonix_dicts_open(&dicts);
                for (size_t i = 0; i < acc.count && !atomic_load(&library->abort_scan); ++i) {
                    sonix_tags_t tmp;
                    if (!music_db_track_ex(db_ok ? db : NULL, acc.tracks[i], &tmp, force)) {
                        struct stat current;
                        char media[1024];
                        if (epass_cue_ref_media(acc.tracks[i],media,sizeof media) && stat(media, &current) == 0) {
                            sonix_tags_read(acc.tracks[i], &tmp);
                            db_ok = false;
                        } else {
                            memset(&tmp, 0, sizeof(tmp));
                            atomic_fetch_add(&library->db_removed, 1);
                        }
                    }
                    tmp.cue_whole=tags[i].cue_whole;
                    char *compiled[MUSIC_SEARCH_SCOPES] = {0};
                    if (force || !(db_ok && music_db_search_get(db, acc.tracks[i], dicts.sig, compiled))) {
                        compile_track_scopes(&dicts, acc.tracks[i], &tmp, compiled);
                        if (db_ok)
                            (void)music_db_search_put(db, acc.tracks[i], dicts.sig, compiled);
                    }
                    if (!swap_later) {
                        lock_lib(library);
                        library->tags[i] = tmp;
                        for (size_t s = 0; s < MUSIC_SEARCH_SCOPES; ++s)
                            library->search_keys[i * MUSIC_SEARCH_SCOPES + s] = compiled[s];
                        unlock_lib(library);
                        if ((i + 1u) % 24u == 0u)
                            atomic_fetch_add(&library->version, 1);
                    } else {
                        tags[i] = tmp;
                        for (size_t s = 0; s < MUSIC_SEARCH_SCOPES; ++s)
                            search_keys[i * MUSIC_SEARCH_SCOPES + s] = compiled[s];
                    }
                    if (force || (i + 1u) % 8u == 0u || i + 1u == acc.count) {
                        char msg[88];
                        snprintf(msg, sizeof(msg), "[2/4] %zu/%zu: %.40s",
                                 i + 1u, acc.count, music_basename(acc.tracks[i]));
                        lib_report_progress(library, LIB_STAGE_INDEX_TAGS,
                                            (unsigned)(i + 1u), (unsigned)acc.count, msg);
                    }
                }
                sonix_dicts_close(&dicts);
                bool aborted = atomic_load(&library->abort_scan);
                if (!aborted) {
                    lib_report_progress(library, LIB_STAGE_COMMIT_DB,
                                        (unsigned)acc.count, (unsigned)acc.count,
                                        atomic_db ? "[3/4] 提交并原子切换曲库..."
                                                  : "[3/4] 提交数据库并清理缓存...");
                    if (db_ok) {
                        unsigned removed = 0;
                        db_ok = music_db_finish(db, &removed);
                        atomic_fetch_add(&library->db_removed, removed);
                    }
                }
                music_db_close(db);
                db = NULL;

                if (aborted) {
                    if (atomic_db && access(sonix_db_dir, W_OK) == 0)
                        music_db_purge(sonix_db_tmp_path);
                    if (swap_later)
                        free_track_arrays(acc.tracks, tags, search_keys, acc.count);
                    lib_report_progress(library, LIB_STAGE_IDLE, 0u, 0u,
                                        "[已取消] 保留原有曲库与缓存");
                } else {
                    if (atomic_db && db_ok) {
                        if (rename(sonix_db_tmp_path, sonix_db_path) != 0) {
                            db_ok = false;
                            snprintf(library->db_error, sizeof(library->db_error),
                                     "切换缓存失败: %d", errno);
                            music_db_purge(sonix_db_tmp_path);
                        } else {
                            sync_db_dir();
                        }
                    } else if (!db_ok) {
                        if (access(sonix_db_dir, W_OK) != 0 && errno == EROFS) {
                            snprintf(library->db_error, sizeof(library->db_error),
                                     "SD只读，未能写入缓存");
                        } else {
                            snprintf(library->db_error, sizeof(library->db_error), "%s",
                                     music_db_error()[0] ? music_db_error() : "unknown error");
                            music_db_purge(target_db);
                        }
                    }
                    atomic_store(&library->db_failed, !db_ok);

                    if (swap_later) {
                        char **old_tracks = NULL;
                        sonix_tags_t *old_tags = NULL;
                        char **old_keys = NULL;
                        size_t old_count = 0;
                        lock_lib(library);
                        old_tracks = library->tracks;
                        old_tags = library->tags;
                        old_keys = library->search_keys;
                        old_count = library->count;
                        library->tracks = acc.tracks;
                        library->tags = tags;
                        library->search_keys = search_keys;
                        library->count = acc.count;
                        library->truncated = acc.truncated;
                        unlock_lib(library);
                        free_track_arrays(old_tracks, old_tags, old_keys, old_count);
                    }
                    char done_msg[88];
                    snprintf(done_msg, sizeof(done_msg), "[4/4] 完成 · 共 %zu 首 (清理 %u 条)",
                             acc.count, atomic_load(&library->db_removed));
                    lib_report_progress(library, LIB_STAGE_DONE,
                                        (unsigned)acc.count, (unsigned)acc.count, done_msg);
                }
            } else {
                free_track_arrays(acc.tracks, tags, search_keys, acc.count);
                lib_report_progress(library, LIB_STAGE_DONE, 0u, 0u, "[4/4] 内存不足，索引中止");
            }
        } else {
            free_track_arrays(acc.tracks, NULL, NULL, acc.count);
            if (dir_aborted)
                lib_report_progress(library, LIB_STAGE_IDLE, 0u, 0u, "[已取消] 保留原有曲库");
            else
                lib_report_progress(library, LIB_STAGE_DONE, 0u, 0u, "[4/4] 扫描目录失败");
        }
    }
    atomic_store(&library->scanning, false);
    atomic_store(&library->indexing, false);
    atomic_fetch_add(&library->version, 1);
    return NULL;
}

static bool launch_scan_worker(music_library_t *library, const char *directory, bool force)
{
    /* Rescan may pass library->root itself; copy it before replacing the owner. */
    char *new_root = directory ? strdup(directory) : NULL;
    if (!new_root)
        return false;
    free(library->root);
    library->root = new_root;
    library->force_rescan = force;
    atomic_store(&library->abort_scan, false);
    atomic_store(&library->scanning, true);
    atomic_store(&library->indexing, true);
    atomic_store(&library->db_removed, 0);
    atomic_store(&library->db_rebuilt, false);
    atomic_store(&library->db_failed, false);
    library->db_error[0] = '\0';
    lib_report_progress(library, LIB_STAGE_SCAN_DIR, 0u, 0u, "[1/4] 准备扫描曲库...");
    library->worker_active = pthread_create(&library->worker, NULL, async_scan_worker, library) == 0;
    if (!library->worker_active) {
        atomic_store(&library->scanning, false);
        atomic_store(&library->indexing, false);
        atomic_store(&library->scan_stage, LIB_STAGE_IDLE);
        return false;
    }
    return true;
}

void music_library_cancel_async(music_library_t *library)
{
    if (!library)
        return;
    if (library->worker_active) {
        atomic_store(&library->abort_scan, true);
        pthread_join(library->worker, NULL);
        library->worker_active = false;
    }
    if (access(sonix_db_dir, W_OK) == 0)
        music_db_purge(sonix_db_tmp_path);
    atomic_store(&library->scanning, false);
    atomic_store(&library->indexing, false);
    atomic_fetch_add(&library->version, 1);
}

bool music_library_begin_async_ex(music_library_t *library, const char *directory, bool force)
{
    memset(library, 0, sizeof(*library));
    ensure_mu(library);
    atomic_store(&library->version, 0);
    return launch_scan_worker(library, directory, force);
}

bool music_library_begin_async(music_library_t *library, const char *directory)
{
    return music_library_begin_async_ex(library, directory, false);
}

bool music_library_rescan_async(music_library_t *library, const char *directory, bool force)
{
    if (!library->mu_ready)
        return music_library_begin_async_ex(library, directory, force);
    if (library->worker_active) {
        atomic_store(&library->abort_scan, true);
        pthread_join(library->worker, NULL);
        library->worker_active = false;
    }
    return launch_scan_worker(library, directory ? directory : library->root, force);
}

void music_library_copy_progress(music_library_t *library, lib_scan_stage_t *stage_out,
                                 unsigned *done_out, unsigned *total_out,
                                 char *msg_out, size_t msg_sz)
{
    if (!library)
        return;
    if (stage_out)
        *stage_out = (lib_scan_stage_t)atomic_load(&library->scan_stage);
    if (done_out)
        *done_out = atomic_load(&library->scan_done);
    if (total_out)
        *total_out = atomic_load(&library->scan_total);
    if (msg_out && msg_sz) {
        lock_lib(library);
        snprintf(msg_out, msg_sz, "%s", library->scan_msg);
        unlock_lib(library);
    }
}

bool music_library_copy_track(music_library_t *library, size_t index,
                              char *path_out, size_t path_cap, sonix_tags_t *tags_out)
{
    lock_lib(library);
    bool ok = index < library->count;
    if (ok) {
        if (path_out && path_cap)
            snprintf(path_out, path_cap, "%s", library->tracks[index]);
        if (tags_out) {
            if (library->tags)
                *tags_out = library->tags[index];
            else
                memset(tags_out, 0, sizeof(*tags_out));
        }
    }
    unlock_lib(library);
    return ok;
}

ssize_t music_library_find_path(music_library_t *library, const char *path)
{
    if (!path || !path[0])
        return -1;
    lock_lib(library);
    ssize_t found = -1;
    for (size_t i = 0; i < library->count; ++i) {
        if (!strcmp(library->tracks[i], path)) {
            found = (ssize_t)i;
            break;
        }
    }
    unlock_lib(library);
    return found;
}

void music_browser_close(music_browser_t *browser)
{
    for (size_t i = 0; i < browser->count; ++i)
        free(browser->entries[i].name);
    free(browser->entries);
    *browser = (music_browser_t){0};
}

static int browser_order(const void *a, const void *b)
{
    const music_browser_entry_t *left = a;
    const music_browser_entry_t *right = b;
    if (left->is_dir != right->is_dir)
        return left->is_dir ? -1 : 1;
    if(left->whole_cue!=right->whole_cue) return left->whole_cue ? -1 : 1;
    int order = strcasecmp(left->name, right->name);
    return order ? order : strcmp(left->name, right->name);
}

static bool browser_add(music_browser_t *browser, size_t *capacity,
                        const char *name, size_t length, bool is_dir, size_t track_index)
{
    if (is_dir) {
        for (size_t i = 0; i < browser->count; ++i)
            if (browser->entries[i].is_dir && strlen(browser->entries[i].name) == length &&
                !strncmp(browser->entries[i].name, name, length))
                return true;
    }
    if (browser->count == *capacity) {
        size_t next = *capacity ? *capacity * 2 : 16;
        music_browser_entry_t *entries = realloc(browser->entries, next * sizeof(*entries));
        if (!entries)
            return false;
        browser->entries = entries;
        *capacity = next;
    }
    char *copy = strndup(name, length);
    if (!copy)
        return false;
    browser->entries[browser->count++] = (music_browser_entry_t){.name=copy,.is_dir=is_dir,.track_index=track_index};
    return true;
}

static bool cue_whole_path(const char *directory,char *file,size_t cap)
{
    const char *ext=strrchr(directory,'.');
    if (!ext || strcasecmp(ext,".cue")) return false;
    epass_cue_t *cue=malloc(sizeof *cue);
    if (!cue) return false;
    bool valid=epass_cue_read(directory,cue);
    for (size_t i=1;valid && i<cue->count;i++)
        if (strcmp(cue->tracks[i].file,cue->tracks[0].file)) valid=false;
    if (valid) {
        const char *slash=strrchr(directory,'/');
        size_t n=slash ? (size_t)(slash-directory+1) : 0;
        int len=snprintf(file,cap,"%.*s%s",(int)n,directory,cue->tracks[0].file);
        valid=len>0 && (size_t)len<cap;
    }
    free(cue);return valid;
}

ssize_t music_cue_whole_index(music_library_t *library,const char *directory)
{
    char file[1024];
    return cue_whole_path(directory,file,sizeof file) ? music_library_find_path(library,file) : -1;
}

bool music_browser_open(music_library_t *library, const char *directory,
                        music_browser_t *browser)
{
    if (!library->root || !directory)
        return false;
    size_t root_len = strlen(library->root);
    if (strncmp(directory, library->root, root_len) ||
        (directory[root_len] && directory[root_len] != '/'))
        return false;
    size_t dir_len = strlen(directory);
    size_t capacity = 0;
    char physical[1024];
    bool have_whole=cue_whole_path(directory,physical,sizeof physical);
    lock_lib(library);
    ssize_t whole=-1;
    if (have_whole)
        for (size_t i=0;i<library->count;i++)
            if (!strcmp(library->tracks[i],physical)) {whole=(ssize_t)i;break;}
    bool ok = true;
    if (whole>=0 && (size_t)whole<library->count) {
        const char *title="整轨播放";
        ok=browser_add(browser,&capacity,title,strlen(title),false,(size_t)whole);
        if (ok) browser->entries[browser->count-1].whole_cue=true;
    }
    for (size_t i = 0; i < library->count; ++i) {
        const char *track = library->tracks[i];
        if (strncmp(track, directory, dir_len) || track[dir_len] != '/')
            continue;
        const char *name = track + dir_len + 1;
        const char *slash = strchr(name, '/');
        if (!browser_add(browser, &capacity, name,
                         slash ? (size_t)(slash - name) : strlen(name),
                         slash != NULL, slash ? SIZE_MAX : i)) {
            ok = false;
            break;
        }
        if (slash && epass_browse_is_cue_name(browser->entries[browser->count - 1].name))
            browser->entries[browser->count - 1].cue_group = true;
    }
    unlock_lib(library);
    if (!ok) {
        music_browser_close(browser);
        return false;
    }
    if (browser->count > 1)
        qsort(browser->entries, browser->count, sizeof(*browser->entries), browser_order);
    return true;
}



static void group_label_for_track(const sonix_tags_t *tags, music_group_kind_t kind,
                                  char *out, size_t size)
{
    switch (kind) {
    case MUSIC_GROUP_ALBUM:
        snprintf(out, size, "%s", tags && tags->album[0] ? tags->album : "未知专辑");
        break;
    case MUSIC_GROUP_ARTIST:
        snprintf(out, size, "%s", tags && tags->artist[0] ? tags->artist : "未知艺人");
        break;
    case MUSIC_GROUP_ALBUM_ARTIST: {
        const char *aa = (tags && tags->album_artist[0]) ? tags->album_artist
                         : (tags && tags->artist[0])     ? tags->artist
                                                         : "未知专辑艺人";
        snprintf(out, size, "%s", aa);
        break;
    }
    case MUSIC_GROUP_GENRE:
        snprintf(out, size, "%s", tags && tags->genre[0] ? tags->genre : "未知流派");
        break;
    case MUSIC_GROUP_PLAYLIST: *out = 0; break;
    case MUSIC_GROUP_YEAR:
        if (tags && tags->year > 0)
            snprintf(out, size, "%d", tags->year);
        else
            snprintf(out, size, "未知年份");
        break;
    }
}

#include "playlist.inc"

static int group_order(const void *a, const void *b)
{
    const music_group_entry_t *l = a;
    const music_group_entry_t *r = b;
    bool l_unk = !strncmp(l->name, "未知", 6);
    bool r_unk = !strncmp(r->name, "未知", 6);
    if (l_unk != r_unk)
        return l_unk ? 1 : -1;
    int ord = strcasecmp(l->name, r->name);
    return ord ? ord : strcmp(l->name, r->name);
}

bool music_groups_build(music_library_t *library, music_group_kind_t kind,
                        music_group_list_t *out)
{
    memset(out, 0, sizeof(*out));
    if (kind == MUSIC_GROUP_PLAYLIST)
        return playlist_scan(library->root, out);
    size_t cap = 0;
    lock_lib(library);
    for (size_t i = 0; i < library->count; ++i) {
        if ((library->tags && library->tags[i].cue_whole)) continue;
        char label[128];
        const sonix_tags_t *t = library->tags ? &library->tags[i] : NULL;
        group_label_for_track(t, kind, label, sizeof(label));
        bool found = false;
        for (size_t g = 0; g < out->count; ++g) {
            if (!strcmp(out->entries[g].name, label)) {
                ++out->entries[g].track_count;
                found = true;
                break;
            }
        }
        if (!found) {
            if (out->count == cap) {
                size_t next = cap ? cap * 2 : 32;
                music_group_entry_t *arr = realloc(out->entries, next * sizeof(*arr));
                if (!arr) {
                    unlock_lib(library);
                    music_groups_close(out);
                    return false;
                }
                out->entries = arr;
                cap = next;
            }
            char *copy = strdup(label);
            if (!copy) {
                unlock_lib(library);
                music_groups_close(out);
                return false;
            }
            out->entries[out->count++] = (music_group_entry_t){copy, 1};
        }
    }
    unlock_lib(library);
    if (out->count > 1)
        qsort(out->entries, out->count, sizeof(*out->entries), group_order);
    return true;
}

void music_groups_close(music_group_list_t *list)
{
    for (size_t i = 0; i < list->count; ++i)
        free(list->entries[i].name);
    free(list->entries);
    *list = (music_group_list_t){0};
}

static bool idx_push(music_index_list_t *list, size_t *cap, size_t value)
{
    if (list->count == *cap) {
        size_t next = *cap ? *cap * 2 : 32;
        size_t *arr = realloc(list->indices, next * sizeof(*arr));
        if (!arr)
            return false;
        list->indices = arr;
        *cap = next;
    }
    list->indices[list->count++] = value;
    return true;
}

typedef struct {
    size_t index;
    unsigned disc, track;
    const char *path;
} album_sort_entry_t;

static int album_track_order(const void *left, const void *right)
{
    const album_sort_entry_t *a = left, *b = right;
    if (a->disc != b->disc)
        return a->disc < b->disc ? -1 : 1;
    if (a->track != b->track)
        return a->track < b->track ? -1 : 1;
    int order = strcasecmp(a->path, b->path);
    return order ? order : strcmp(a->path, b->path);
}

/* Only album playback is ordered by disc/track tags. Other library views
 * keep their existing order, and tracks without these tags go last. */
static bool sort_album_tracks_locked(music_library_t *library, music_index_list_t *list)
{
    if (list->count < 2)
        return true;
    album_sort_entry_t *ordered = malloc(list->count * sizeof(*ordered));
    if (!ordered)
        return false;
    for (size_t i = 0; i < list->count; ++i) {
        size_t index = list->indices[i];
        const sonix_tags_t *tags = library->tags ? &library->tags[index] : NULL;
        ordered[i] = (album_sort_entry_t){
            .index = index,
            .disc = tags && tags->disc_number > 0 ? (unsigned)tags->disc_number : UINT_MAX,
            .track = tags && tags->track_number > 0 ? (unsigned)tags->track_number : UINT_MAX,
            .path = library->tracks[index],
        };
    }
    qsort(ordered, list->count, sizeof(*ordered), album_track_order);
    for (size_t i = 0; i < list->count; ++i)
        list->indices[i] = ordered[i].index;
    free(ordered);
    return true;
}

bool music_filter_all(music_library_t *library, music_index_list_t *out)
{
    memset(out, 0, sizeof(*out));
    lock_lib(library);
    if (library->count) {
        out->indices = malloc(library->count * sizeof(*out->indices));
        if (!out->indices) {
            unlock_lib(library);
            return false;
        }
        for (size_t i = 0; i < library->count; ++i)
            if (!(library->tags && library->tags[i].cue_whole)) out->indices[out->count++]=i;
    }
    unlock_lib(library);
    return true;
}

bool music_filter_folder(music_library_t *library, const char *dir_prefix, music_index_list_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!dir_prefix || !dir_prefix[0])
        return false;
    size_t dlen = strlen(dir_prefix);
    while (dlen > 1 && dir_prefix[dlen - 1] == '/')
        --dlen;

    lock_lib(library);
    if (library->count) {
        out->indices = malloc(library->count * sizeof(*out->indices));
        if (!out->indices) {
            unlock_lib(library);
            return false;
        }
        for (size_t i = 0; i < library->count; ++i) {
            if (library->tags && library->tags[i].cue_whole) continue;
            const char *p = library->tracks[i];
            if (strncmp(p, dir_prefix, dlen) == 0 &&
                (p[dlen] == '/' || (dlen == 1 && dir_prefix[0] == '/'))) {
                out->indices[out->count++] = i;
            }
        }
    }
    unlock_lib(library);
    return true;
}

bool music_filter_group(music_library_t *library, music_group_kind_t kind,
                        const char *group_name, music_index_list_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!group_name)
        return false;
    if (kind == MUSIC_GROUP_PLAYLIST)
        return playlist_read(library, group_name, out);
    size_t cap = 0;
    lock_lib(library);
    for (size_t i = 0; i < library->count; ++i) {
        if ((library->tags && library->tags[i].cue_whole)) continue;
        char label[128];
        const sonix_tags_t *t = library->tags ? &library->tags[i] : NULL;
        group_label_for_track(t, kind, label, sizeof(label));
        if (!strcmp(label, group_name)) {
            if (!idx_push(out, &cap, i)) {
                unlock_lib(library);
                music_index_list_close(out);
                return false;
            }
        }
    }
    if (kind == MUSIC_GROUP_ALBUM && !sort_album_tracks_locked(library, out)) {
        unlock_lib(library);
        music_index_list_close(out);
        return false;
    }
    unlock_lib(library);
    return true;
}

static bool contains_ci(const char *haystack, const char *needle)
{
    if (!needle || !needle[0])
        return true;
    if (!haystack || !haystack[0])
        return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; ++p) {
        if (!strncasecmp(p, needle, nlen))
            return true;
    }
    return false;
}

static int search_score_track(music_library_t *library, size_t i, const char *query,
                              music_search_scope_t scope)
{
    if (!query || !*query) return 3;
    const char *path = library->tracks[i];
    const sonix_tags_t *t = library->tags ? &library->tags[i] : NULL;
    if (scope >= MUSIC_SEARCH_SCOPES) scope = MUSIC_SEARCH_ALL;
    if (library->search_keys) {
        if (scope == MUSIC_SEARCH_ALL) {
            static const size_t order[MUSIC_SEARCH_SCOPES] = {
                MUSIC_SEARCH_TITLE, MUSIC_SEARCH_ARTIST,
                MUSIC_SEARCH_ALBUM, MUSIC_SEARCH_GENRE, 0u
            };
            int best = 0;
            for (size_t k = 0; k < MUSIC_SEARCH_SCOPES; ++k) {
                const char *key = library->search_keys[i * MUSIC_SEARCH_SCOPES + order[k]];
                if (!key || !key[0])
                    continue;
                int s = sonix_search_score(key, query);
                if (s >= 3)
                    return 3;
                if (s > best)
                    best = s;
            }
            return best;
        }
        const char *key = library->search_keys[i * MUSIC_SEARCH_SCOPES + scope];
        return key ? sonix_search_score(key, query) : 0;
    }
    if (scope == MUSIC_SEARCH_TITLE)
        return contains_ci(t && t->title[0] ? t->title : music_basename(path), query) ? 3 : 0;
    if (scope == MUSIC_SEARCH_ARTIST)
        return (t && (contains_ci(t->artist, query) || contains_ci(t->album_artist, query))) ? 3 : 0;
    if (scope == MUSIC_SEARCH_ALBUM) return (t && contains_ci(t->album, query)) ? 3 : 0;
    if (scope == MUSIC_SEARCH_GENRE) return (t && contains_ci(t->genre, query)) ? 3 : 0;
    return (contains_ci(path, query) ||
            (t && (contains_ci(t->title, query) || contains_ci(t->artist, query) ||
                   contains_ci(t->album, query) || contains_ci(t->album_artist, query) ||
                   contains_ci(t->genre, query)))) ? 3 : 0;
}

bool music_filter_search_scope(music_library_t *library, const char *query,
                               music_search_scope_t scope, music_index_list_t *out)
{
    memset(out, 0, sizeof(*out));
    char lowered[48];
    size_t qlen = 0;
    while (query && query[qlen] && qlen + 1 < sizeof(lowered)) {
        lowered[qlen] = (char)tolower((unsigned char)query[qlen]);
        ++qlen;
    }
    lowered[qlen] = '\0';
    music_index_list_t tiers[3] = {0};
    size_t tier_caps[3] = {0};
    bool ok = true;
    lock_lib(library);
    for (size_t i = 0; i < library->count; ++i) {
        if (library->tags && library->tags[i].cue_whole) continue;
        int score = search_score_track(library, i, lowered, scope);
        if (score > 0) {
            int b = score >= 3 ? 0 : (score == 2 ? 1 : 2);
            if (!idx_push(&tiers[b], &tier_caps[b], i)) {
                ok = false;
                break;
            }
        }
    }
    unlock_lib(library);
    if (!ok) {
        for (int b = 0; b < 3; ++b)
            music_index_list_close(&tiers[b]);
        return false;
    }
    size_t total = tiers[0].count + tiers[1].count + tiers[2].count;
    if (total > 0) {
        out->indices = malloc(total * sizeof(*out->indices));
        if (!out->indices) {
            for (int b = 0; b < 3; ++b)
                music_index_list_close(&tiers[b]);
            return false;
        }
        size_t pos = 0;
        for (int b = 0; b < 3; ++b) {
            if (tiers[b].count) {
                memcpy(out->indices + pos, tiers[b].indices,
                       tiers[b].count * sizeof(*out->indices));
                pos += tiers[b].count;
            }
        }
        out->count = total;
    }
    for (int b = 0; b < 3; ++b)
        music_index_list_close(&tiers[b]);
    return true;
}

bool music_filter_search(music_library_t *library, const char *query, music_index_list_t *out)
{
    return music_filter_search_scope(library, query, MUSIC_SEARCH_ALL, out);
}

void music_search_probe_scope(music_library_t *library, const char *query,
                              music_search_scope_t scope, music_search_probe_t *out)
{
    memset(out, 0, sizeof(*out));
    char lowered[48];
    size_t qlen = 0;
    while (query && query[qlen] && qlen + 1 < sizeof(lowered)) {
        lowered[qlen] = (char)tolower((unsigned char)query[qlen]);
        ++qlen;
    }
    lowered[qlen] = '\0';
    int best_score = 0;
    lock_lib(library);
    for (size_t i = 0; i < library->count; ++i) {
        int score = search_score_track(library, i, lowered, scope);
        if (score <= 0) continue;
        if (!out->has_first || score > best_score) {
            snprintf(out->first_path, sizeof(out->first_path), "%s", library->tracks[i]);
            if (library->tags) out->first_tags = library->tags[i];
            out->has_first = true;
            best_score = score;
        }
        ++out->count;
    }
    unlock_lib(library);
}

size_t music_search_count_scope(music_library_t *library, const char *query,
                                music_search_scope_t scope)
{
    music_search_probe_t probe;
    music_search_probe_scope(library, query, scope, &probe);
    return probe.count;
}

size_t music_search_count(music_library_t *library, const char *query)
{
    return music_search_count_scope(library, query, MUSIC_SEARCH_ALL);
}

void music_index_list_close(music_index_list_t *list)
{
    free(list->indices);
    *list = (music_index_list_t){0};
}
