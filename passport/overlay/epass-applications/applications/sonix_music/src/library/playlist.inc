/* Only top-level local playlists. Entries must resolve to indexed tracks.
 * Do not open paths supplied by the playlist, including URIs and symlinks. */
#include "epass_storage.h"

static bool playlist_name(const char *name)
{
    if (!name || !*name || *name == '.')
        return false;
    const char *ext = strrchr(name, '.');
    return ext && ext != name && strlen(name) < 128 &&
           !strchr(name, '/') && !strchr(name, '\\') &&
           (!strcasecmp(ext, ".m3u") || !strcasecmp(ext, ".m3u8"));
}

static bool playlist_is_regular(int dir, const char *name)
{
    struct stat st;
    return fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode);
}

bool music_playlist_normalize_name(const char *raw, const char *fallback_ext,
                                   char *out, size_t out_sz)
{
    if (!raw || !out || out_sz < 8)
        return false;
    while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n')
        ++raw;
    size_t len = strlen(raw);
    while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' ||
                       raw[len - 1] == '\r' || raw[len - 1] == '\n'))
        --len;
    if (len == 0 || len >= 120 || raw[0] == '.')
        return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char ch = (unsigned char)raw[i];
        if (ch < 0x20 || ch == '/' || ch == '\\' || ch == ':' ||
            ch == '*' || ch == '?' || ch == '"' || ch == '<' ||
            ch == '>' || ch == '|')
            return false;
    }
    const char *dot = NULL;
    for (size_t i = len; i > 0; --i) {
        if (raw[i - 1] == '.') {
            dot = raw + (i - 1);
            break;
        }
    }
    bool has_ext = dot && ((len - (size_t)(dot - raw) == 4 && !strncasecmp(dot, ".m3u", 4)) ||
                           (len - (size_t)(dot - raw) == 5 && !strncasecmp(dot, ".m3u8", 5)));
    if (has_ext) {
        if (dot == raw || len >= out_sz || len >= 128)
            return false;
        memcpy(out, raw, len);
        out[len] = '\0';
        return playlist_name(out);
    }
    const char *ext = (fallback_ext && (!strcasecmp(fallback_ext, ".m3u") ||
                                        !strcasecmp(fallback_ext, ".m3u8")))
                          ? fallback_ext : ".m3u8";
    int n = snprintf(out, out_sz, "%.*s%s", (int)len, raw, ext);
    return n > 0 && (size_t)n < out_sz && (size_t)n < 128 && playlist_name(out);
}

static bool playlist_format_m3u8(music_library_t *lib, const music_index_list_t *items,
                                 char **buf_out, size_t *len_out)
{
    size_t root_len = strlen(lib->root);
    size_t cap = 64 + (items ? items->count * 32 : 0);
    if (cap > 2 * 1024 * 1024)
        cap = 2 * 1024 * 1024;
    char *buf = malloc(cap);
    if (!buf)
        return false;
    size_t used = 8;
    memcpy(buf, "#EXTM3U\n", 8);
    size_t n = items ? items->count : 0;
    if (n > MAX_TRACKS) {
        free(buf);
        return false;
    }
    for (size_t i = 0; i < n; ++i) {
        char path[1024];
        if (!music_library_copy_track(lib, items->indices[i], path, sizeof path, NULL) ||
            strncmp(path, lib->root, root_len) != 0 || path[root_len] != '/' ||
            strpbrk(path, "\r\n")) {
            free(buf);
            return false;
        }
        const char *rel = path + root_len + 1;
        size_t need = 2 + strlen(rel) + 1;
        if (used + need > 2 * 1024 * 1024) {
            free(buf);
            return false;
        }
        if (used + need + 1 > cap) {
            size_t next = cap * 2;
            if (next < used + need + 1)
                next = used + need + 1;
            if (next > 2 * 1024 * 1024 + 1)
                next = 2 * 1024 * 1024 + 1;
            char *tmp = realloc(buf, next);
            if (!tmp) {
                free(buf);
                return false;
            }
            buf = tmp;
            cap = next;
        }
        used += (size_t)snprintf(buf + used, cap - used, "./%s\n", rel);
    }
    *buf_out = buf;
    *len_out = used;
    return true;
}

static bool playlist_write_new(music_library_t *lib, const char *name,
                               const char *buf, size_t len)
{
    int dir = open(lib->root, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0)
        return false;
    int fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) {
        close(dir);
        return false;
    }
    const unsigned char *p = (const unsigned char *)buf;
    size_t rem = len;
    bool ok = true;
    while (rem) {
        ssize_t w = write(fd, p, rem);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0) {
            ok = false;
            break;
        }
        p += w;
        rem -= (size_t)w;
    }
    if (ok && fsync(fd) != 0)
        ok = false;
    if (close(fd) != 0)
        ok = false;
    if (!ok)
        unlinkat(dir, name, 0);
    else
        (void)fsync(dir);
    close(dir);
    return ok;
}

bool music_playlist_next_default_name(music_library_t *lib, char *out, size_t out_sz)
{
    if (!lib || !lib->root || !out || out_sz < 16)
        return false;
    int dir = open(lib->root, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0)
        return false;
    char cand[32];
    bool found = false;
    for (unsigned id = 1; id <= 9999; ++id) {
        snprintf(cand, sizeof cand, "Queue-%04u.m3u8", id);
        if (faccessat(dir, cand, F_OK, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT) {
            snprintf(out, out_sz, "Queue-%04u", id);
            found = true;
            break;
        }
    }
    close(dir);
    return found;
}

bool music_playlist_create_empty(music_library_t *lib, const char *raw_name,
                                 char *created_out, size_t created_sz)
{
    if (!lib || !lib->root)
        return false;
    char name[128];
    if (!music_playlist_normalize_name(raw_name, ".m3u8", name, sizeof name))
        return false;
    static const char header[] = "#EXTM3U\n";
    if (!playlist_write_new(lib, name, header, sizeof(header) - 1))
        return false;
    if (created_out && created_sz)
        snprintf(created_out, created_sz, "%s", name);
    return true;
}

bool music_playlist_save_named(music_library_t *lib, const music_index_list_t *items,
                               const char *raw_name, char *saved_out, size_t saved_sz)
{
    if (!lib || !lib->root || !items || !items->count || items->count > MAX_TRACKS)
        return false;
    char name[128];
    if (!music_playlist_normalize_name(raw_name, ".m3u8", name, sizeof name))
        return false;
    char *buf = NULL;
    size_t len = 0;
    if (!playlist_format_m3u8(lib, items, &buf, &len))
        return false;
    bool ok = playlist_write_new(lib, name, buf, len);
    free(buf);
    if (ok && saved_out && saved_sz)
        snprintf(saved_out, saved_sz, "%s", name);
    return ok;
}

bool music_playlist_write(music_library_t *lib, const char *name,
                          const music_index_list_t *items)
{
    if (!lib || !lib->root || !playlist_name(name))
        return false;
    int dir = open(lib->root, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0)
        return false;
    bool reg = playlist_is_regular(dir, name);
    close(dir);
    if (!reg)
        return false;
    char *buf = NULL;
    size_t len = 0;
    if (!playlist_format_m3u8(lib, items, &buf, &len))
        return false;
    char full[1200];
    int n = snprintf(full, sizeof full, "%s/%s", lib->root, name);
    bool ok = n > 0 && (size_t)n < sizeof full && epass_replace_file(full, buf, len);
    free(buf);
    return ok;
}

bool music_playlist_rename(music_library_t *lib, const char *old_name,
                           const char *new_raw, char *renamed_out, size_t renamed_sz)
{
    if (!lib || !lib->root || !playlist_name(old_name))
        return false;
    const char *old_ext = strrchr(old_name, '.');
    char new_name[128];
    if (!music_playlist_normalize_name(new_raw, old_ext, new_name, sizeof new_name))
        return false;
    if (strcmp(old_name, new_name) == 0) {
        if (renamed_out && renamed_sz)
            snprintf(renamed_out, renamed_sz, "%s", new_name);
        return true;
    }
    int dir = open(lib->root, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0)
        return false;
    bool ok = false;
    if (playlist_is_regular(dir, old_name)) {
        struct stat st;
        /* Case-only rename on the same inode is allowed; overwriting another file is not. */
        bool same_case = strcasecmp(old_name, new_name) == 0;
        bool exists = fstatat(dir, new_name, &st, AT_SYMLINK_NOFOLLOW) == 0;
        if (!exists || same_case) {
            ok = renameat(dir, old_name, dir, new_name) == 0;
            if (ok)
                (void)fsync(dir);
        } else {
            errno = EEXIST;
        }
    }
    close(dir);
    if (ok && renamed_out && renamed_sz)
        snprintf(renamed_out, renamed_sz, "%s", new_name);
    return ok;
}

bool music_playlist_delete(music_library_t *lib, const char *name)
{
    if (!lib || !lib->root || !playlist_name(name))
        return false;
    int dir = open(lib->root, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0)
        return false;
    bool ok = playlist_is_regular(dir, name) && unlinkat(dir, name, 0) == 0;
    if (ok)
        (void)fsync(dir);
    close(dir);
    return ok;
}

static bool playlist_read(music_library_t *lib, const char *name, music_index_list_t *out);

bool music_playlist_add_items(music_library_t *lib,const char *name,const music_index_list_t *added)
{
    if (!lib || !playlist_name(name) || !added || !added->count || added->count>MAX_TRACKS)
        return false;
    for (size_t i=0;i<added->count;i++)
        if (added->indices[i]>=lib->count) return false;
    music_index_list_t items={0};
    if (!playlist_read(lib,name,&items)) return false;
    if (items.count>MAX_TRACKS-added->count) {
        music_index_list_close(&items);return false;
    }
    size_t *next=realloc(items.indices,(items.count+added->count)*sizeof *next);
    if (!next) {music_index_list_close(&items);return false;}
    items.indices=next;
    memcpy(items.indices+items.count,added->indices,added->count*sizeof *next);
    items.count+=added->count;
    bool ok=music_playlist_write(lib,name,&items);
    music_index_list_close(&items);
    return ok;
}

bool music_playlist_add_track(music_library_t *lib,const char *name,size_t track_index)
{
    music_index_list_t one={.indices=&track_index,.count=1};
    return music_playlist_add_items(lib,name,&one);
}

bool music_playlist_remove_at(music_library_t *lib, const char *name, size_t pos)
{
    if (!lib || !playlist_name(name))
        return false;
    music_index_list_t items = {0};
    if (!playlist_read(lib, name, &items))
        return false;
    bool ok = false;
    if (pos < items.count) {
        memmove(items.indices + pos, items.indices + pos + 1,
                (items.count - pos - 1) * sizeof(*items.indices));
        --items.count;
        ok = music_playlist_write(lib, name, &items);
    }
    music_index_list_close(&items);
    return ok;
}

bool music_playlist_move_at(music_library_t *lib, const char *name, size_t pos, int dir)
{
    if (!lib || !playlist_name(name) || (dir != -1 && dir != 1))
        return false;
    music_index_list_t items = {0};
    if (!playlist_read(lib, name, &items))
        return false;
    bool ok = false;
    if (pos < items.count && ((dir < 0 && pos > 0) || (dir > 0 && pos + 1 < items.count))) {
        size_t dst = dir < 0 ? pos - 1 : pos + 1;
        size_t tmp = items.indices[pos];
        items.indices[pos] = items.indices[dst];
        items.indices[dst] = tmp;
        ok = music_playlist_write(lib, name, &items);
    }
    music_index_list_close(&items);
    return ok;
}

static bool playlist_scan(const char *root, music_group_list_t *out)
{
    epass_files_t files = {0};
    if (!root || !epass_files_scan(&files, root, playlist_name))
        return false;
    if (files.count) {
        out->entries = calloc(files.count, sizeof(*out->entries));
        if (out->entries) {
            for (size_t i = 0; i < files.count; i++) {
                out->entries[i].name = files.names[i];
                files.names[i] = NULL;
            }
            out->count = files.count;
        }
    }
    bool ok = out->count == files.count;
    epass_files_clear(&files);
    return ok;
}

static bool playlist_read(music_library_t *lib, const char *name, music_index_list_t *out)
{
    if (!lib->root || !playlist_name(name))
        return false;
    int dir = open(lib->root, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0)
        return false;
    int fd = openat(dir, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    close(dir);
    if (fd < 0)
        return false;
    struct stat st;
    FILE *file = NULL;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size <= 2 * 1024 * 1024)
        file = fdopen(fd, "r");
    if (!file) {
        close(fd);
        return false;
    }
    char line[1100], path[1400];
    size_t cap = 0;
    bool ok = true;
    while (out->count < MAX_TRACKS && fgets(line, sizeof line, file)) {
        if (!strchr(line, '\n') && !feof(file)) {
            int ch;
            do { ch = getc(file); } while (ch != EOF && ch != '\n');
            continue;
        }
        line[strcspn(line, "\r\n")] = 0;
        char *p = line;
        if (!strncmp(p, "\xef\xbb\xbf", 3))
            p += 3;
        for (char *c = p; *c; ++c)
            if (*c == '\\') *c = '/';
        if (!*p || *p == '#' || strstr(p, "://"))
            continue;
        while (!strncmp(p, "./", 2)) p += 2;
        if (*p != '/') {
            int n = snprintf(path, sizeof path, "%s/%s", lib->root, p);
            if (n < 0 || (size_t)n >= sizeof path)
                continue;
            p = path;
        }
        ssize_t idx = music_library_find_path(lib, p);
        if (idx < 0)
            continue;
        if (out->count == cap) {
            cap = cap ? 2 * cap : 32;
            size_t *tmp = realloc(out->indices, cap * sizeof(*tmp));
            if (!tmp) { ok = false; break; }
            out->indices = tmp;
        }
        out->indices[out->count++] = (size_t)idx;
    }
    ok = ok && !ferror(file);
    fclose(file);
    if (!ok)
        music_index_list_close(out);
    return ok;
}

unsigned music_save_playlist(music_library_t *lib, const music_index_list_t *items)
{
    if (!lib->root || !items->count || items->count > MAX_TRACKS)
        return 0;
    int dir = open(lib->root, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0)
        return 0;
    char name[32];
    int fd = -1;
    unsigned id;
    for (id = 1; id <= 9999; ++id) {
        snprintf(name, sizeof name, "Queue-%04u.m3u8", id);
        fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd >= 0 || errno != EEXIST)
            break;
    }
    if (fd < 0) { close(dir); return 0; }
    FILE *file = fdopen(fd, "w");
    bool ok = file && fputs("#EXTM3U\n", file) >= 0;
    size_t len = strlen(lib->root), bytes = 8;
    for (size_t i = 0; ok && i < items->count; ++i) {
        char path[1024];
        ok = music_library_copy_track(lib, items->indices[i], path, sizeof path, NULL) &&
             !strncmp(path, lib->root, len) && path[len] == '/' && !strpbrk(path, "\r\n");
        if (ok) {
            bytes += strlen(path + len + 1) + 3;
            ok = bytes <= 2 * 1024 * 1024 && fprintf(file, "./%s\n", path + len + 1) > 0;
        }
    }
    if (file) {
        if (fclose(file)) ok = false;
    } else close(fd);
    if (!ok) unlinkat(dir, name, 0);
    close(dir);
    return ok ? id : 0;
}
