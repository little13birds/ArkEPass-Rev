#define _POSIX_C_SOURCE 200809L

#include "state.h"
#include "epass_storage.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const unsigned font_px_table[EBOOK_FONT_CHOICE_COUNT] = {18, 20, 22, 26};

static bool output_reserve(char **data, size_t *capacity, size_t needed)
{
    if (needed <= *capacity)
        return true;
    size_t cap = *capacity ? *capacity : 256;
    while (cap < needed) {
        if (cap > SIZE_MAX / 2)
            return false;
        cap *= 2;
    }
    char *grown = realloc(*data, cap);
    if (!grown)
        return false;
    *data = grown;
    *capacity = cap;
    return true;
}

static bool output_printf(char **data, size_t *length, size_t *capacity,
                          const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int extra = vsnprintf(NULL, 0, format, args);
    va_end(args);
    if (extra < 0 || (size_t)extra > SIZE_MAX - *length - 1)
        return false;
    if (!output_reserve(data, capacity, *length + (size_t)extra + 1))
        return false;
    va_start(args, format);
    int written = vsnprintf(*data + *length, (size_t)extra + 1, format, args);
    va_end(args);
    if (written != extra)
        return false;
    *length += (size_t)extra;
    return true;
}

static bool output_hex(char **data, size_t *length, size_t *capacity, const char *value)
{
    static const char digits[] = "0123456789abcdef";
    size_t bytes = value ? strlen(value) : 0;
    if (bytes > (SIZE_MAX - *length - 1) / 2)
        return false;
    if (!output_reserve(data, capacity, *length + bytes * 2 + 1))
        return false;
    for (size_t i = 0; i < bytes; ++i) {
        unsigned char c = (unsigned char)value[i];
        (*data)[(*length)++] = digits[c >> 4];
        (*data)[(*length)++] = digits[c & 15];
    }
    (*data)[*length] = 0;
    return true;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static bool hex_decode(const char *source, char *out, size_t capacity)
{
    if (!source || !out || !capacity)
        return false;
    size_t length = strlen(source);
    if ((length & 1u) || length / 2 >= capacity)
        return false;
    size_t used = 0;
    for (size_t i = 0; i < length; i += 2) {
        int hi = hex_value(source[i]), lo = hex_value(source[i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        unsigned char c = (unsigned char)((hi << 4) | lo);
        if (!c)
            return false;
        out[used++] = (char)c;
    }
    out[used] = 0;
    return true;
}

static bool valid_book_name(const char *name)
{
    if (!name || !*name || strlen(name) >= EBOOK_NAME_MAX || name[0] == '/')
        return false;
    const char *part = name;
    for (;;) {
        const char *slash = strchr(part, '/');
        size_t length = slash ? (size_t)(slash - part) : strlen(part);
        if (!length || (length == 1 && part[0] == '.') ||
            (length == 2 && part[0] == '.' && part[1] == '.'))
            return false;
        if (!slash)
            break;
        part = slash + 1;
    }
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
        if (*p < 0x20 || *p == 0x7f || *p == '\\')
            return false;
    }
    return true;
}

static void sanitize_label(char *label, size_t capacity)
{
    if (!label || !capacity)
        return;
    label[capacity - 1] = 0;
    for (char *p = label; *p; ++p)
        if (*p == '\t' || *p == '\r' || *p == '\n')
            *p = ' ';
}

bool ebook_storage_prepare(void)
{
    bool ok = true;
    if (mkdir(EBOOK_DIR, 0755) != 0 && errno != EEXIST) {
        ok = false;
        errno = 0;
    }
    if (mkdir(EBOOK_STATE_DIR, 0755) != 0 && errno != EEXIST) {
        ok = false;
        errno = 0;
    }
    return ok;
}

void ebook_prefs_defaults(ebook_prefs_t *prefs)
{
    memset(prefs, 0, sizeof(*prefs));
    prefs->font_index = 1;
    prefs->theme = EBOOK_THEME_DAY;
    prefs->brightness = 5;
    prefs->resume = EBOOK_RESUME_ASK;
}

bool ebook_prefs_load(ebook_prefs_t *prefs)
{
    ebook_prefs_t fallback;
    ebook_prefs_defaults(&fallback);
    if (!prefs) {
        return false;
    }
    FILE *fp = fopen(EBOOK_PREFS_FILE, "rb");
    if (!fp) {
        *prefs = fallback;
        return false;
    }
    ebook_prefs_t loaded = fallback;
    bool version_ok = false, bad = false;
    unsigned seen = 0;
    char line[192];
    while (fgets(line, sizeof line, fp)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!version_ok) {
            if (!strcmp(line, "version=1")) {
                version_ok = true;
                continue;
            }
            bad = true;
            break;
        }
        char *value = strchr(line, '=');
        if (!value)
            continue;
        *value++ = 0;
        char *end = NULL;
        long number = strtol(value, &end, 10);
        if (!*value || !end || *end)
            bad = true;
        else if (!strcmp(line, "font")) {
            if (number < 0 || number >= EBOOK_FONT_CHOICE_COUNT)
                bad = true;
            else {
                loaded.font_index = (uint8_t)number;
                seen |= 1u;
            }
        } else if (!strcmp(line, "theme")) {
            if (number < EBOOK_THEME_DAY || number > EBOOK_THEME_EYE)
                bad = true;
            else {
                loaded.theme = (uint8_t)number;
                seen |= 2u;
            }
        } else if (!strcmp(line, "brightness")) {
            if (number < 1 || number > 9)
                bad = true;
            else {
                loaded.brightness = (uint8_t)number;
                seen |= 4u;
            }
        } else if (!strcmp(line, "resume")) {
            if (number < EBOOK_RESUME_ASK || number > EBOOK_RESUME_NEVER)
                bad = true;
            else {
                loaded.resume = (uint8_t)number;
                seen |= 8u;
            }
        }
        if (bad)
            break;
    }
    if (ferror(fp))
        bad = true;
    fclose(fp);
    if (bad || !version_ok || seen != 15u) {
        *prefs = fallback;
        return false;
    }
    *prefs = loaded;
    return true;
}

bool ebook_prefs_save(const ebook_prefs_t *prefs)
{
    if (!prefs || prefs->font_index >= EBOOK_FONT_CHOICE_COUNT ||
        prefs->theme > EBOOK_THEME_EYE || prefs->brightness < 1 ||
        prefs->brightness > 9 || prefs->resume > EBOOK_RESUME_NEVER)
        return false;
    if (!ebook_storage_prepare())
        return false;
    char text[192];
    int n = snprintf(text, sizeof text,
                     "version=1\nfont=%u\ntheme=%u\nbrightness=%u\nresume=%u\n",
                     (unsigned)prefs->font_index, (unsigned)prefs->theme,
                     (unsigned)prefs->brightness, (unsigned)prefs->resume);
    if (n <= 0 || (size_t)n >= sizeof text)
        return false;
    return epass_replace_file(EBOOK_PREFS_FILE, text, (size_t)n);
}

unsigned ebook_font_px_for_index(int index)
{
    if (index < 0)
        index = 0;
    if (index >= EBOOK_FONT_CHOICE_COUNT)
        index = EBOOK_FONT_CHOICE_COUNT - 1;
    return font_px_table[index];
}

unsigned ebook_pref_font_px(const ebook_prefs_t *prefs)
{
    return ebook_font_px_for_index(prefs ? prefs->font_index : 1);
}

void ebook_book_id_clear(ebook_book_id_t *id)
{
    if (id)
        memset(id, 0, sizeof(*id));
}

bool ebook_book_id_from_path(const char *path, ebook_book_id_t *id)
{
    if (!path || !id)
        return false;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return false;
    const char *name = NULL;
    size_t prefix = sizeof(EBOOK_DIR) - 1;
    if (!strncmp(path, EBOOK_DIR, prefix) && path[prefix] == '/')
        name = path + prefix + 1;
    else {
        const char *base = strrchr(path, '/');
        name = base ? base + 1 : path;
    }
    if (!valid_book_name(name) || strlen(name) >= sizeof(id->name))
        return false;
    ebook_book_id_clear(id);
    memcpy(id->name, name, strlen(name) + 1);
    id->bytes = (long long)st.st_size;
    id->mtime = (long long)st.st_mtime;
    return true;
}

void ebook_recent_clear(ebook_recent_list_t *list)
{
    if (list)
        memset(list, 0, sizeof(*list));
}

void ebook_recent_load(ebook_recent_list_t *list)
{
    if (!list)
        return;
    ebook_recent_clear(list);
    FILE *fp = fopen(EBOOK_RECENT_FILE, "rb");
    if (!fp)
        return;
    char line[1024];
    while (list->count < EBOOK_MAX_RECENTS && fgets(line, sizeof line, fp)) {
        line[strcspn(line, "\r\n")] = 0;
        char *tab = strchr(line, '\t');
        if (!tab)
            continue;
        *tab++ = 0;
        long long bytes, mtime;
        unsigned percent;
        char extra;
        if (sscanf(line, "EBR1 %lld %lld %u %c", &bytes, &mtime, &percent, &extra) != 3 ||
            percent > 100 || bytes < 0)
            continue;
        ebook_recent_t item;
        memset(&item, 0, sizeof item);
        if (!hex_decode(tab, item.name, sizeof item.name) || !valid_book_name(item.name))
            continue;
        item.bytes = bytes;
        item.mtime = mtime;
        item.percent = percent;
        bool duplicate = false;
        for (size_t i = 0; i < list->count; ++i)
            if (!strcmp(list->items[i].name, item.name))
                duplicate = true;
        if (!duplicate)
            list->items[list->count++] = item;
    }
    fclose(fp);
}

bool ebook_recent_save(const ebook_recent_list_t *list)
{
    if (!list || list->count > EBOOK_MAX_RECENTS)
        return false;
    if (!ebook_storage_prepare())
        return false;
    char *data = NULL;
    size_t length = 0, capacity = 0;
    bool ok = true;
    for (size_t i = 0; ok && i < list->count; ++i) {
        const ebook_recent_t *item = &list->items[i];
        ok = valid_book_name(item->name) && item->percent <= 100 &&
             output_printf(&data, &length, &capacity, "EBR1 %lld %lld %u\t",
                           item->bytes, item->mtime, item->percent) &&
             output_hex(&data, &length, &capacity, item->name) &&
             output_printf(&data, &length, &capacity, "\n");
    }
    if (ok)
        ok = epass_replace_file(EBOOK_RECENT_FILE, data ? data : "", length);
    free(data);
    return ok;
}

bool ebook_recent_touch(ebook_recent_list_t *list, const ebook_book_id_t *id, unsigned percent)
{
    if (!list || !id || !valid_book_name(id->name) || percent > 100)
        return false;
    size_t found = list->count;
    for (size_t i = 0; i < list->count; ++i)
        if (!strcmp(list->items[i].name, id->name)) {
            found = i;
            break;
        }
    size_t move_count;
    if (found < list->count) {
        move_count = found;
    } else {
        move_count = list->count < EBOOK_MAX_RECENTS ? list->count : EBOOK_MAX_RECENTS - 1;
        if (list->count < EBOOK_MAX_RECENTS)
            list->count++;
    }
    if (move_count)
        memmove(&list->items[1], &list->items[0], move_count * sizeof(list->items[0]));
    ebook_recent_t *first = &list->items[0];
    memset(first, 0, sizeof(*first));
    memcpy(first->name, id->name, strlen(id->name) + 1);
    first->bytes = id->bytes;
    first->mtime = id->mtime;
    first->percent = percent;
    return true;
}

bool ebook_recent_remove(ebook_recent_list_t *list, size_t index)
{
    if (!list || index >= list->count)
        return false;
    if (index + 1 < list->count)
        memmove(&list->items[index], &list->items[index + 1],
                (list->count - index - 1) * sizeof(list->items[0]));
    list->count--;
    memset(&list->items[list->count], 0, sizeof(list->items[0]));
    return true;
}

static uint64_t path_hash(const char *s)
{
    uint64_t h = UINT64_C(14695981039346656037);
    while (*s) {
        h ^= (unsigned char)*s++;
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static bool progress_path(const char *path, char out[512])
{
    if (!path || !*path)
        return false;
    int n = snprintf(out, 512, EBOOK_STATE_DIR "/%016llx.state",
                     (unsigned long long)path_hash(path));
    return n > 0 && n < 512;
}

void ebook_progress_init(ebook_progress_t *progress)
{
    if (progress)
        memset(progress, 0, sizeof(*progress));
}

bool ebook_progress_load(const char *path, ebook_progress_t *progress)
{
    if (!path || !progress)
        return false;
    ebook_progress_init(progress);
    struct stat st;
    char state_path[512];
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || !progress_path(path, state_path))
        return false;
    FILE *fp = fopen(state_path, "rb");
    if (!fp)
        return false;
    char line[1024];
    bool magic = false;
    long long bytes = 0, mtime = 0;
    unsigned page = 0, pages = 0, percent = 0;
    char location[EBOOK_LOCATION_MAX] = "";
    ebook_progress_t parsed;
    ebook_progress_init(&parsed);
    while (fgets(line, sizeof line, fp)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!magic) {
            if (strcmp(line, "EBP1"))
                goto fail;
            magic = true;
            continue;
        }
        if (!strncmp(line, "id=", 3)) {
            char extra;
            if (sscanf(line + 3, "%lld:%lld %c", &bytes, &mtime, &extra) != 2)
                goto fail;
        } else if (!strncmp(line, "page=", 5)) {
            char extra;
            if (sscanf(line + 5, "%u:%u:%u %c", &page, &pages, &percent, &extra) != 3)
                goto fail;
        } else if (!strncmp(line, "loc=", 4)) {
            if (!hex_decode(line + 4, location, sizeof location))
                goto fail;
        } else if (!strncmp(line, "bm=", 3)) {
            if (parsed.bookmark_count >= EBOOK_MAX_BOOKMARKS)
                continue;
            char *sep = strchr(line + 3, ':');
            if (!sep)
                goto fail;
            *sep++ = 0;
            ebook_bookmark_t *mark = &parsed.bookmarks[parsed.bookmark_count];
            if (!hex_decode(line + 3, mark->location, sizeof mark->location) ||
                !*mark->location || !hex_decode(sep, mark->label, sizeof mark->label))
                goto fail;
            sanitize_label(mark->label, sizeof mark->label);
            parsed.bookmark_count++;
        }
    }
    fclose(fp);
    if (!magic || bytes != (long long)st.st_size || mtime != (long long)st.st_mtime)
        return false;
    parsed.bytes = bytes;
    parsed.mtime = mtime;
    parsed.page = page;
    parsed.pages = pages;
    parsed.percent = percent > 100 ? 0 : percent;
    parsed.valid = pages > 0 && page < pages;
    if (!parsed.valid) {
        parsed.page = 0;
        parsed.pages = pages;
        parsed.percent = 0;
        location[0] = 0;
    }
    memcpy(parsed.location, location, strlen(location) + 1);
    *progress = parsed;
    return true;
fail:
    fclose(fp);
    return false;
}

bool ebook_progress_save(const char *path, const ebook_progress_t *progress)
{
    if (!path || !progress || progress->bookmark_count < 0 ||
        progress->bookmark_count > EBOOK_MAX_BOOKMARKS || progress->percent > 100)
        return false;
    char state_path[512];
    if (!progress_path(path, state_path) || !ebook_storage_prepare())
        return false;
    char *data = NULL;
    size_t length = 0, capacity = 0;
    bool ok = output_printf(&data, &length, &capacity, "EBP1\nid=%lld:%lld\npage=%u:%u:%u\nloc=",
                            progress->bytes, progress->mtime, progress->page,
                            progress->pages, progress->percent) &&
              output_hex(&data, &length, &capacity, progress->location) &&
              output_printf(&data, &length, &capacity, "\n");
    for (int i = 0; ok && i < progress->bookmark_count; ++i) {
        const ebook_bookmark_t *mark = &progress->bookmarks[i];
        ok = output_printf(&data, &length, &capacity, "bm=") &&
             output_hex(&data, &length, &capacity, mark->location) &&
             output_printf(&data, &length, &capacity, ":") &&
             output_hex(&data, &length, &capacity, mark->label) &&
             output_printf(&data, &length, &capacity, "\n");
    }
    if (ok)
        ok = epass_replace_file(state_path, data ? data : "", length);
    free(data);
    return ok;
}

ebook_bookmark_add_result_t ebook_bookmark_add(ebook_progress_t *progress,
                                               const char *location, const char *label)
{
    if (!progress || !location || !*location || strlen(location) >= EBOOK_LOCATION_MAX ||
        progress->bookmark_count < 0 || progress->bookmark_count > EBOOK_MAX_BOOKMARKS)
        return EBOOK_BOOKMARK_INVALID;
    for (int i = 0; i < progress->bookmark_count; ++i)
        if (!strcmp(progress->bookmarks[i].location, location))
            return EBOOK_BOOKMARK_DUPLICATE;
    if (progress->bookmark_count == EBOOK_MAX_BOOKMARKS)
        return EBOOK_BOOKMARK_FULL;
    ebook_bookmark_t *mark = &progress->bookmarks[progress->bookmark_count];
    memset(mark, 0, sizeof(*mark));
    memcpy(mark->location, location, strlen(location) + 1);
    char safe_label[EBOOK_BOOKMARK_LABEL_MAX];
    snprintf(safe_label, sizeof safe_label, "%s", label && *label ? label : "未命名位置");
    sanitize_label(safe_label, sizeof safe_label);
    memcpy(mark->label, safe_label, strlen(safe_label) + 1);
    progress->bookmark_count++;
    return EBOOK_BOOKMARK_ADDED;
}

bool ebook_bookmark_remove(ebook_progress_t *progress, int index)
{
    if (!progress || progress->bookmark_count < 0 ||
        progress->bookmark_count > EBOOK_MAX_BOOKMARKS ||
        index < 0 || index >= progress->bookmark_count)
        return false;
    if (index + 1 < progress->bookmark_count)
        memmove(&progress->bookmarks[index], &progress->bookmarks[index + 1],
                (size_t)(progress->bookmark_count - index - 1) * sizeof(progress->bookmarks[0]));
    progress->bookmark_count--;
    memset(&progress->bookmarks[progress->bookmark_count], 0, sizeof(progress->bookmarks[0]));
    return true;
}
