#define _POSIX_C_SOURCE 200809L
#include "library_db.h"
#include "epass_cue.h"
#include "sqlite3.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct music_db {
    sqlite3 *conn;
    sqlite3_stmt *lookup, *put, *mark, *s_get, *s_put, *s_del;
    sqlite3_int64 generation;
};

static _Thread_local char last_error[160];

const char *music_db_error(void)
{
    return last_error;
}

static void sqlite_error(const char *step, sqlite3 *conn)
{
    int code = conn ? sqlite3_extended_errcode(conn) : SQLITE_CANTOPEN;
    snprintf(last_error, sizeof(last_error), "%s: %d %s", step, code,
             conn ? sqlite3_errmsg(conn) : "no database handle");
    fprintf(stderr, "[sonix_db] %s\n", last_error);
}

static bool exec_sql(sqlite3 *db, const char *sql)
{
    if (sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK)
        return true;
    sqlite_error(sql, db);
    return false;
}

static bool setup(music_db_t *db)
{
    return exec_sql(db->conn,
                    "PRAGMA busy_timeout=1500; PRAGMA journal_mode=MEMORY; "
                    "PRAGMA temp_store=MEMORY; PRAGMA synchronous=NORMAL;") &&
           sqlite3_db_readonly(db->conn, "main") == 0 &&
           exec_sql(db->conn,
               "CREATE TABLE IF NOT EXISTS tracks("
               "path TEXT PRIMARY KEY,size INTEGER NOT NULL,mtime_sec INTEGER NOT NULL,"
               "mtime_nsec INTEGER NOT NULL,title TEXT,artist TEXT,album TEXT,"
               "album_artist TEXT,genre TEXT,year INTEGER,track_no INTEGER,disc_no INTEGER,"
               "rg_gain REAL,rg_peak REAL,has_rg INTEGER,has_tags INTEGER,seen INTEGER NOT NULL);") &&
           exec_sql(db->conn, "CREATE INDEX IF NOT EXISTS tracks_album ON tracks(album);") &&
           exec_sql(db->conn, "CREATE INDEX IF NOT EXISTS tracks_artist ON tracks(artist);") &&
           exec_sql(db->conn, "CREATE INDEX IF NOT EXISTS tracks_album_artist ON tracks(album_artist);") &&
           exec_sql(db->conn, "CREATE INDEX IF NOT EXISTS tracks_genre ON tracks(genre);") &&
           exec_sql(db->conn, "CREATE INDEX IF NOT EXISTS tracks_year ON tracks(year);") &&
           exec_sql(db->conn, "CREATE INDEX IF NOT EXISTS tracks_title ON tracks(title);") &&
           exec_sql(db->conn,
               "CREATE TABLE IF NOT EXISTS search_cache("
               "path TEXT PRIMARY KEY,dict_sig TEXT NOT NULL,"
               "k_path TEXT NOT NULL,k_title TEXT NOT NULL,k_artist TEXT NOT NULL,"
               "k_album TEXT NOT NULL,k_genre TEXT NOT NULL);") &&
           sqlite3_prepare_v2(db->conn,
               "SELECT size,mtime_sec,mtime_nsec,title,artist,album,album_artist,genre,"
               "year,track_no,disc_no,rg_gain,rg_peak,has_rg,has_tags FROM tracks WHERE path=?1",
               -1, &db->lookup, NULL) == SQLITE_OK &&
           sqlite3_prepare_v2(db->conn,
               "INSERT OR REPLACE INTO tracks VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,"
               "?10,?11,?12,?13,?14,?15,?16,?17)",
               -1, &db->put, NULL) == SQLITE_OK &&
           sqlite3_prepare_v2(db->conn,
               "UPDATE tracks SET seen=?2 WHERE path=?1", -1, &db->mark, NULL) == SQLITE_OK &&
           sqlite3_prepare_v2(db->conn,
               "SELECT k_path,k_title,k_artist,k_album,k_genre FROM search_cache "
               "WHERE path=?1 AND dict_sig=?2",
               -1, &db->s_get, NULL) == SQLITE_OK &&
           sqlite3_prepare_v2(db->conn,
               "INSERT OR REPLACE INTO search_cache VALUES(?1,?2,?3,?4,?5,?6,?7)",
               -1, &db->s_put, NULL) == SQLITE_OK &&
           sqlite3_prepare_v2(db->conn,
               "DELETE FROM search_cache WHERE path=?1",
               -1, &db->s_del, NULL) == SQLITE_OK;
}

void music_db_purge(const char *path)
{
    if (!path || !path[0])
        return;
    static const char *const suffixes[] = { "", "-journal", "-wal", "-shm" };
    char side[640];
    for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); ++i) {
        snprintf(side, sizeof(side), "%.600s%s", path, suffixes[i]);
        (void)remove(side);
    }
}

static bool open_rw_conn(const char *path, sqlite3 **out_conn)
{
    int rc = sqlite3_open_v2(path, out_conn,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
    if (rc == SQLITE_OK && *out_conn && sqlite3_db_readonly(*out_conn, "main") == 0)
        return true;
    sqlite_error("open", *out_conn);
    if (*out_conn) {
        sqlite3_close(*out_conn);
        *out_conn = NULL;
    }
    return false;
}

music_db_t *music_db_open(const char *path, bool *rebuilt)
{
    last_error[0] = '\0';
    if (rebuilt)
        *rebuilt = false;
    if (!path)
        return NULL;
    struct stat prior;
    bool existed = stat(path, &prior) == 0;
    if (rebuilt && !existed)
        *rebuilt = true;
    music_db_t *db = calloc(1, sizeof(*db));
    if (!db)
        return NULL;
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        mkdir(dir, 0755);
    }
    if (!open_rw_conn(path, &db->conn)) {
        if (existed && (!slash || access(dir, W_OK) == 0)) {
            music_db_purge(path);
            if (!open_rw_conn(path, &db->conn))
                goto fail;
            if (rebuilt)
                *rebuilt = true;
            last_error[0] = '\0';
        } else {
            goto fail;
        }
    }
    sqlite3_stmt *check = NULL;
    int check_rc = sqlite3_prepare_v2(db->conn, "PRAGMA quick_check", -1, &check, NULL);
    if (check_rc == SQLITE_OK)
        check_rc = sqlite3_step(check);
    bool healthy = check_rc == SQLITE_ROW && sqlite3_column_text(check, 0) &&
                   !strcmp((const char *)sqlite3_column_text(check, 0), "ok");
    bool corrupt = check_rc == SQLITE_CORRUPT || check_rc == SQLITE_NOTADB ||
                   check_rc == SQLITE_READONLY || check_rc == SQLITE_IOERR ||
                   (check_rc == SQLITE_ROW && !healthy);
    if (!healthy)
        sqlite_error("quick_check", db->conn);
    sqlite3_finalize(check);
    if (!healthy) {
        if (!corrupt)
            goto fail;
        sqlite3_close(db->conn);
        db->conn = NULL;
        music_db_purge(path);
        if (!open_rw_conn(path, &db->conn))
            goto fail;
        if (rebuilt)
            *rebuilt = true;
        last_error[0] = '\0';
    }
    if (!setup(db)) {
        if (!last_error[0])
            sqlite_error("prepare", db->conn);
        if (existed && (!slash || access(dir, W_OK) == 0)) {
            sqlite3_finalize(db->lookup);
            sqlite3_finalize(db->put);
            sqlite3_finalize(db->mark);
            sqlite3_finalize(db->s_get);
            sqlite3_finalize(db->s_put);
            sqlite3_finalize(db->s_del);
            db->lookup = NULL;
            db->put = NULL;
            db->mark = NULL;
            db->s_get = NULL;
            db->s_put = NULL;
            db->s_del = NULL;
            sqlite3_close(db->conn);
            db->conn = NULL;
            music_db_purge(path);
            if (!open_rw_conn(path, &db->conn) || !setup(db))
                goto fail;
            if (rebuilt)
                *rebuilt = true;
            last_error[0] = '\0';
        } else {
            goto fail;
        }
    }
    db->generation = 1;
    return db;
fail:
    music_db_close(db);
    return NULL;
}

bool music_db_begin(music_db_t *db)
{
    return db && exec_sql(db->conn, "BEGIN IMMEDIATE") &&
           exec_sql(db->conn, "UPDATE tracks SET seen=0");
}

static void get_tags(sqlite3_stmt *s, sonix_tags_t *t)
{
    memset(t, 0, sizeof(*t));
    char *fields[] = {t->title, t->artist, t->album, t->album_artist, t->genre};
    size_t sizes[] = {sizeof(t->title), sizeof(t->artist), sizeof(t->album),
                      sizeof(t->album_artist), sizeof(t->genre)};
    for (int i = 0; i < 5; ++i) {
        const unsigned char *v = sqlite3_column_text(s, i + 3);
        snprintf(fields[i], sizes[i], "%s", v ? (const char *)v : "");
    }
    t->year = sqlite3_column_int(s, 8);
    t->track_number = sqlite3_column_int(s, 9);
    t->disc_number = sqlite3_column_int(s, 10);
    t->rg_gain_db = (float)sqlite3_column_double(s, 11);
    t->rg_peak = (float)sqlite3_column_double(s, 12);
    t->has_rg = sqlite3_column_int(s, 13) != 0;
    t->has_tags = sqlite3_column_int(s, 14) != 0;
}

bool music_db_exists_populated(const char *path)
{
    if (!path || !path[0])
        return false;
    sqlite3 *conn = NULL;
    if (sqlite3_open_v2(path, &conn, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        if (conn)
            sqlite3_close(conn);
        return false;
    }
    sqlite3_stmt *stmt = NULL;
    bool has_rows = sqlite3_prepare_v2(conn, "SELECT 1 FROM tracks LIMIT 1", -1, &stmt, NULL) == SQLITE_OK &&
                    sqlite3_step(stmt) == SQLITE_ROW;
    if (stmt)
        sqlite3_finalize(stmt);
    sqlite3_close(conn);
    return has_rows;
}

bool music_db_track(music_db_t *db, const char *path, sonix_tags_t *tags)
{
    return music_db_track_ex(db, path, tags, false);
}

bool music_db_track_ex(music_db_t *db, const char *path, sonix_tags_t *tags, bool force_refresh)
{
    struct stat st;
    char cue_path[1024], media[1024];
    unsigned cue_number;
    bool virtual_track=epass_cue_ref_id(path,cue_path,sizeof cue_path,&cue_number);
    if (!path || !tags || !epass_cue_ref_media(path,media,sizeof media) ||
        stat(media,&st)!=0 || !S_ISREG(st.st_mode)) return false;
    if (virtual_track) {
        struct stat cs;
        if (stat(cue_path,&cs)!=0 || !S_ISREG(cs.st_mode)) return false;
        /* The CUE metadata owns title/artist and segment boundaries. */
        if (cs.st_mtim.tv_sec > st.st_mtim.tv_sec ||
            (cs.st_mtim.tv_sec==st.st_mtim.tv_sec && cs.st_mtim.tv_nsec>st.st_mtim.tv_nsec))
            st.st_mtim=cs.st_mtim;
        st.st_size ^= cs.st_size;
    }
    if (!db) {
        sonix_tags_read(path, tags);
        return true;
    }
    bool cached = false;
    if (!force_refresh) {
        sqlite3_bind_text(db->lookup, 1, path, -1, SQLITE_TRANSIENT);
        int rc = sqlite3_step(db->lookup);
        cached = rc == SQLITE_ROW && sqlite3_column_int64(db->lookup, 0) == st.st_size &&
                 sqlite3_column_int64(db->lookup, 1) == st.st_mtim.tv_sec &&
                 sqlite3_column_int64(db->lookup, 2) == st.st_mtim.tv_nsec;
        if (cached)
            get_tags(db->lookup, tags);
        if (rc != SQLITE_ROW && rc != SQLITE_DONE)
            sqlite_error("lookup", db->conn);
        sqlite3_reset(db->lookup);
        sqlite3_clear_bindings(db->lookup);
        if (rc != SQLITE_ROW && rc != SQLITE_DONE)
            return false;
    }
    if (cached) {
        sqlite3_bind_text(db->mark, 1, path, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(db->mark, 2, db->generation);
        int rc = sqlite3_step(db->mark);
        if (rc != SQLITE_DONE)
            sqlite_error("mark", db->conn);
        sqlite3_reset(db->mark);
        sqlite3_clear_bindings(db->mark);
        return rc == SQLITE_DONE;
    }
    int rc;
    sonix_tags_read(path, tags);
    sqlite3_stmt *s = db->put;
    sqlite3_bind_text(s, 1, path, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(s, 2, st.st_size);
    sqlite3_bind_int64(s, 3, st.st_mtim.tv_sec);
    sqlite3_bind_int64(s, 4, st.st_mtim.tv_nsec);
    const char *fields[] = {tags->title, tags->artist, tags->album,
                            tags->album_artist, tags->genre};
    for (int i = 0; i < 5; ++i)
        sqlite3_bind_text(s, i + 5, fields[i], -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(s, 10, tags->year);
    sqlite3_bind_int(s, 11, tags->track_number);
    sqlite3_bind_int(s, 12, tags->disc_number);
    sqlite3_bind_double(s, 13, tags->rg_gain_db);
    sqlite3_bind_double(s, 14, tags->rg_peak);
    sqlite3_bind_int(s, 15, tags->has_rg);
    sqlite3_bind_int(s, 16, tags->has_tags);
    sqlite3_bind_int64(s, 17, db->generation);
    rc = sqlite3_step(s);
    if (rc != SQLITE_DONE)
        sqlite_error("insert", db->conn);
    sqlite3_reset(s);
    sqlite3_clear_bindings(s);
    if (rc == SQLITE_DONE && db->s_del) {
        sqlite3_bind_text(db->s_del, 1, path, -1, SQLITE_TRANSIENT);
        (void)sqlite3_step(db->s_del);
        sqlite3_reset(db->s_del);
        sqlite3_clear_bindings(db->s_del);
    }
    return rc == SQLITE_DONE;
}

bool music_db_search_get(music_db_t *db, const char *path, const char *dict_sig,
                         char *keys_out[5])
{
    if (!db || !db->s_get || !path || !dict_sig || !keys_out)
        return false;
    for (int i = 0; i < 5; ++i)
        keys_out[i] = NULL;
    sqlite3_bind_text(db->s_get, 1, path, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(db->s_get, 2, dict_sig, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(db->s_get);
    bool hit = (rc == SQLITE_ROW);
    if (hit) {
        for (int i = 0; i < 5; ++i) {
            const unsigned char *v = sqlite3_column_text(db->s_get, i);
            keys_out[i] = strdup(v ? (const char *)v : "");
            if (!keys_out[i]) {
                hit = false;
                break;
            }
        }
    }
    if (!hit) {
        for (int i = 0; i < 5; ++i) {
            free(keys_out[i]);
            keys_out[i] = NULL;
        }
    }
    sqlite3_reset(db->s_get);
    sqlite3_clear_bindings(db->s_get);
    return hit;
}

bool music_db_search_put(music_db_t *db, const char *path, const char *dict_sig,
                         char *const keys[5])
{
    if (!db || !db->s_put || !path || !dict_sig || !keys)
        return false;
    sqlite3_bind_text(db->s_put, 1, path, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(db->s_put, 2, dict_sig, -1, SQLITE_TRANSIENT);
    for (int i = 0; i < 5; ++i)
        sqlite3_bind_text(db->s_put, i + 3, keys[i] ? keys[i] : "", -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(db->s_put);
    sqlite3_reset(db->s_put);
    sqlite3_clear_bindings(db->s_put);
    return rc == SQLITE_DONE;
}

bool music_db_finish(music_db_t *db, unsigned *removed)
{
    if (!db)
        return false;
    sqlite3_stmt *s = NULL;
    bool ok = sqlite3_prepare_v2(db->conn, "DELETE FROM tracks WHERE seen<>?1", -1, &s, NULL) == SQLITE_OK;
    if (!ok)
        sqlite_error("prune prepare", db->conn);
    if (ok) {
        sqlite3_bind_int64(s, 1, db->generation);
        ok = sqlite3_step(s) == SQLITE_DONE;
        if (!ok)
            sqlite_error("prune", db->conn);
    }
    if (removed)
        *removed = ok ? (unsigned)sqlite3_changes(db->conn) : 0;
    sqlite3_finalize(s);
    if (ok) {
        (void)sqlite3_exec(db->conn,
                           "DELETE FROM search_cache WHERE path NOT IN (SELECT path FROM tracks)",
                           NULL, NULL, NULL);
    }
    return exec_sql(db->conn, ok ? "COMMIT" : "ROLLBACK") && ok;
}

void music_db_close(music_db_t *db)
{
    if (!db)
        return;
    sqlite3_finalize(db->lookup);
    sqlite3_finalize(db->put);
    sqlite3_finalize(db->mark);
    sqlite3_finalize(db->s_get);
    sqlite3_finalize(db->s_put);
    sqlite3_finalize(db->s_del);
    if (db->conn) {
        sqlite3_exec(db->conn, "ROLLBACK", NULL, NULL, NULL);
        sqlite3_close(db->conn);
    }
    free(db);
}
