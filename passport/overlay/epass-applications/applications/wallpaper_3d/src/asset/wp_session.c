#include "wp_session.h"
#include "epass_storage.h"
#include <stdio.h>
#include <string.h>

#ifndef WP_SESSION_PATH
#define WP_SESSION_PATH "/tmp/passport-wallpaper-v1"
#endif
#ifndef WP_DESKTOP_PATH
#define WP_DESKTOP_PATH "/root/epass_wallpaper"
#endif

static bool read_exact(const char *path, void *dst, size_t size)
{
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    bool ok = fread(dst,1,size,file) == size && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    return ok;
}

static bool id_ok(const wp_id_t id)
{
    return id[WP_UUID_LEN-1] == 0 && wp_valid_uuid(id);
}

int wp_session_rank(const wp_session_t *s, const char *id)
{
    if (id && *id)
        for (int i=0; i<WP_LIMIT && *s->order[i]; ++i)
            if (!strcmp(s->order[i],id)) return i;
    return -1;
}

void wp_session_clear(void) { remove(WP_SESSION_PATH); }

bool wp_session_begin(const wp_session_t *s)
{
    wp_session_clear();
    return id_ok(s->current) && !*s->requested && wp_session_rank(s,s->current)>=0 &&
           epass_replace_file(WP_SESSION_PATH,s,sizeof *s);
}

bool wp_session_read(wp_session_t *s)
{
    if (read_exact(WP_SESSION_PATH,s,sizeof *s) && id_ok(s->current) &&
        (!*s->requested || id_ok(s->requested))) {
        int i=0;
        while (i<WP_LIMIT && *s->order[i] && id_ok(s->order[i])) ++i;
        if ((i==WP_LIMIT || !*s->order[i]) && wp_session_rank(s,s->current)>=0)
            return true;
    }
    memset(s,0,sizeof *s);
    return false;
}

bool wp_session_apply(const wp_session_t *s, const char *id)
{
    if (!*s->current || !wp_valid_uuid(id)) return false;
    wp_session_t next = *s;
    strcpy(next.requested,id);
    return epass_replace_file(WP_SESSION_PATH,&next,sizeof next);
}

bool wp_desktop_save(const char *id)
{
    wp_id_t old;
    if (!wp_valid_uuid(id)) return false;
    if (read_exact(WP_DESKTOP_PATH,old,sizeof old) && !memcmp(old,id,sizeof old))
        return true;
    return epass_replace_file(WP_DESKTOP_PATH,id,sizeof old);
}

int wp_desktop_resume(const wp_session_t *available)
{
    wp_session_t last;
    bool valid = wp_session_read(&last);
    wp_session_clear();
    if (valid) {
        int idx = wp_session_rank(available,last.requested);
        if (idx >= 0) {
            if (!wp_desktop_save(last.requested))
                fprintf(stderr,"wallpaper: cannot persist desktop selection\n");
            return idx;
        }
        idx = wp_session_rank(available,last.current);
        if (idx >= 0) return idx;
    }
    wp_id_t id;
    if (read_exact(WP_DESKTOP_PATH,id,sizeof id) && id_ok(id)) {
        int idx = wp_session_rank(available,id);
        if (idx >= 0) return idx;
    }
    return 0;
}
