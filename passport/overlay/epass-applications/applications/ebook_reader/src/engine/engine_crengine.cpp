// crengine-ng backend for the ebook_reader engine C ABI.
//
// crengine-ng is GPL-2.0-or-later. Keep its C++ types private to this file:
// the UI and state code only see engine.h. A single engine is used by the UI
// thread and its render worker one at a time; this adapter adds no threads.

#include "engine.h"

#include "crengine.h"
#include "lvdocview.h"
#include "lvdocviewprops.h"
#include "lvfntman.h"
#include "crlog.h"
#include "ldomnodecallback.h"
#include "ldomxrange.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

struct ebook_engine {
    LVDocView *view;
    ebook_metadata_t metadata;
    ebook_style_t style;
    std::vector<LVTocItem *> toc;
};

namespace {

int g_font_state = 0; // 0 = not tried, 1 = ready, -1 = failed

const char *font_file()
{
    const char *env = std::getenv("EBOOK_FONT_PATH");
    if (env && *env && access(env, R_OK) == 0)
        return env;
#ifdef FONT_BODY_PATH
    if (access(FONT_BODY_PATH, R_OK) == 0)
        return FONT_BODY_PATH;
#endif
    static const char *const candidates[] = {
        "/usr/share/fonts/epass/SourceHanSansSC-Regular.otf",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        if (access(candidates[i], R_OK) == 0)
            return candidates[i];
    }
    return NULL;
}

const char *font_face()
{
    const char *env = std::getenv("EBOOK_FONT_FACE");
    if (env && *env)
        return env;
    return "Source Han Sans SC";
}

bool ensure_font_manager()
{
    if (g_font_state > 0)
        return true;
    if (g_font_state < 0)
        return false;
    if (std::getenv("EBOOK_DEBUG"))
        CRLog::setStdoutLogger();
    else
        CRLog::setLogger(NULL);
    const char *path = font_file();
    if (!path || !InitFontManager(lString8::empty_str, false)) {
        g_font_state = -1;
        return false;
    }
    if (!fontMan->RegisterFont(lString8(path))) {
        ShutdownFontManager();
        g_font_state = -1;
        return false;
    }
    g_font_state = 1;
    return true;
}

bool valid_style(const ebook_style_t *style)
{
    return style && style->width >= 120 && style->width <= 4096 &&
           style->height >= 120 && style->height <= 4096 &&
           style->font_px >= 8 && style->font_px <= 160;
}

void copy_bytes(const char *src, size_t len, char *dst, size_t capacity)
{
    if (!dst || !capacity)
        return;
    if (!src) {
        dst[0] = 0;
        return;
    }
    if (len >= capacity) {
        len = capacity - 1;
        // Do not leave a partial multibyte UTF-8 sequence at the end.
        while (len > 0 && ((unsigned char)src[len] & 0xc0) == 0x80)
            --len;
    }
    std::memcpy(dst, src, len);
    dst[len] = 0;
}

void copy_unicode(const lString32 &text, char *dst, size_t capacity)
{
    if (!dst || !capacity)
        return;
    lString8 utf8 = UnicodeToUtf8(text);
    copy_bytes(utf8.c_str(), utf8.length(), dst, capacity);
}

void refresh_toc(ebook_engine_t *engine)
{
    engine->toc.clear();
    LVPtrVector<LVTocItem, false> items;
    if (engine->view->getFlatToc(items)) {
        for (int i = 0; i < items.length(); ++i)
            engine->toc.push_back(items[i]);
    }
}

ebook_result_t apply_style(LVDocView *view, const ebook_style_t &style)
{
    CRPropRef props = LVCreatePropsContainer();
    props->setInt(PROP_FONT_SIZE, style.font_px);
    props->setInt(PROP_PAGE_MARGIN_TOP, 12);
    props->setInt(PROP_PAGE_MARGIN_BOTTOM, 12);
    props->setInt(PROP_PAGE_MARGIN_LEFT, 12);
    props->setInt(PROP_PAGE_MARGIN_RIGHT, 12);
    props->setString(PROP_FONT_FACE, lString8(font_face()));
    view->propsApply(props);
    view->setTextColor(style.text_color);
    view->setBackgroundColor(style.background_color);
    view->Resize(style.width, style.height);
    return EBOOK_OK;
}

const char *format_from_path(const char *path)
{
    const char *dot = path ? std::strrchr(path, '.') : NULL;
    if (dot && strcasecmp(dot, ".epub") == 0)
        return "EPUB";
    if (dot && strcasecmp(dot, ".txt") == 0)
        return "TXT";
    return "";
}

void fill_metadata(ebook_engine_t *engine, const char *path, uint64_t file_size)
{
    LVDocView *view = engine->view;
    std::memset(&engine->metadata, 0, sizeof(engine->metadata));
    copy_unicode(view->getTitle(), engine->metadata.title, sizeof(engine->metadata.title));
    if (!engine->metadata.title[0]) {
        const char *base = std::strrchr(path, '/');
        base = base ? base + 1 : path;
        const char *dot = std::strrchr(base, '.');
        size_t len = dot && dot > base ? (size_t)(dot - base) : std::strlen(base);
        copy_bytes(base, len, engine->metadata.title, sizeof(engine->metadata.title));
    }
    copy_unicode(view->getAuthors(), engine->metadata.author, sizeof(engine->metadata.author));
    copy_unicode(view->getLanguage(), engine->metadata.language,
                 sizeof(engine->metadata.language));
    std::snprintf(engine->metadata.format, sizeof(engine->metadata.format), "%s",
                  format_from_path(path));
    engine->metadata.file_size = file_size;
}

uint16_t rgb565(uint32_t color)
{
    unsigned r = (color >> 16) & 0xffu;
    unsigned g = (color >> 8) & 0xffu;
    unsigned b = color & 0xffu;
    return (uint16_t)(((r & 0xf8u) << 8) | ((g & 0xfcu) << 3) | (b >> 3));
}

void delete_engine(ebook_engine_t *engine)
{
    if (!engine)
        return;
    delete engine->view;
    delete engine;
}

class PageImageCollector final : public ldomNodeCallback {
public:
    explicit PageImageCollector(std::vector<LVImageSourceRef> *images) : images_(images) {}
    void onText(ldomXRange *) override {}
    bool onElement(ldomXPointerEx *ptr) override
    {
        ldomNode *node = ptr->getNode();
        if (!node)
            return true;
        const lString32 name = node->getNodeName();
        if (name != "img" && name != "image")
            return true;
        LVImageSourceRef image = node->getObjectImageSource();
        if (!image.isNull())
            images_->push_back(image);
        return true;
    }
private:
    std::vector<LVImageSourceRef> *images_;
};

std::vector<LVImageSourceRef> page_images(LVDocView *view)
{
    std::vector<LVImageSourceRef> images;
    if (!view)
        return images;
    LVRef<ldomXRange> range = view->getPageDocumentRange(-1);
    if (range.isNull())
        return images;
    PageImageCollector collector(&images);
    range->forEach(&collector);
    return images;
}

} // namespace

ebook_engine_t *ebook_engine_open(const char *path, const ebook_style_t *style,
                                  ebook_result_t *result)
{
    if (result)
        *result = EBOOK_OK;
    if (!path || !*path || !valid_style(style)) {
        if (result)
            *result = EBOOK_ERR_ARGUMENT;
        return NULL;
    }
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        if (result)
            *result = EBOOK_ERR_IO;
        return NULL;
    }
    const char *format = format_from_path(path);
    if (!*format) {
        if (result)
            *result = EBOOK_ERR_UNSUPPORTED;
        return NULL;
    }
    if (!ensure_font_manager()) {
        if (result)
            *result = EBOOK_ERR_INTERNAL;
        return NULL;
    }

    ebook_engine_t *engine = new (std::nothrow) ebook_engine_t();
    if (!engine) {
        if (result)
            *result = EBOOK_ERR_MEMORY;
        return NULL;
    }
    engine->view = NULL;
    try {
        engine->view = new LVDocView(16, true);
        LVDocView *view = engine->view;
        view->setMinFontSize(8);
        view->setMaxFontSize(160);
        view->setViewMode(DVM_PAGES, 1);
        // The app draws its own bottom status bar; do not let crengine add a
        // second page header with clock/title/page numbers.
        view->setStatusMode(0, false, false, false, false, false, false, false, false);
        apply_style(view, *style);
        if (!view->LoadDocument(path, false)) {
            delete_engine(engine);
            if (result)
                *result = EBOOK_ERR_INVALID_BOOK;
            return NULL;
        }
        int pages = view->getPageCount();
        if (pages <= 0) {
            view->Render(0, 0);
            pages = view->getPageCount();
        }
        if (pages <= 0) {
            // E.g. non-standard image-only spine EPUBs: the engine has no
            // reflowable text to lay out. Return a clean capability failure.
            delete_engine(engine);
            if (result)
                *result = EBOOK_ERR_UNSUPPORTED;
            return NULL;
        }
        engine->style = *style;
        view->goToPage(0, false);
        fill_metadata(engine, path, (uint64_t)st.st_size);
        refresh_toc(engine);
        return engine;
    } catch (const std::bad_alloc &) {
        delete_engine(engine);
        if (result)
            *result = EBOOK_ERR_MEMORY;
        return NULL;
    } catch (...) {
        delete_engine(engine);
        if (result)
            *result = EBOOK_ERR_INTERNAL;
        return NULL;
    }
}

void ebook_engine_close(ebook_engine_t *engine)
{
    delete_engine(engine);
}

const ebook_metadata_t *ebook_engine_metadata(const ebook_engine_t *engine)
{
    return engine ? &engine->metadata : NULL;
}

ebook_result_t ebook_engine_set_style(ebook_engine_t *engine, const ebook_style_t *style)
{
    if (!engine || !engine->view || !valid_style(style))
        return EBOOK_ERR_ARGUMENT;
    if (std::memcmp(&engine->style, style, sizeof(*style)) == 0)
        return EBOOK_OK;
    try {
        apply_style(engine->view, *style);
        engine->view->Render(0, 0);
        if (engine->view->getPageCount() <= 0)
            return EBOOK_ERR_RENDER;
        engine->style = *style;
        refresh_toc(engine);
        return EBOOK_OK;
    } catch (...) {
        return EBOOK_ERR_INTERNAL;
    }
}

size_t ebook_engine_page_count(const ebook_engine_t *engine)
{
    if (!engine || !engine->view)
        return 0;
    int pages = const_cast<LVDocView *>(engine->view)->getPageCount();
    return pages > 0 ? (size_t)pages : 0;
}

size_t ebook_engine_current_page(const ebook_engine_t *engine)
{
    if (!engine || !engine->view)
        return 0;
    int page = const_cast<LVDocView *>(engine->view)->getCurPage();
    return page > 0 ? (size_t)page : 0;
}

ebook_result_t ebook_engine_go_to_page(ebook_engine_t *engine, size_t page)
{
    if (!engine || !engine->view)
        return EBOOK_ERR_ARGUMENT;
    size_t pages = ebook_engine_page_count(engine);
    if (page >= pages)
        return EBOOK_ERR_STATE;
    if (!engine->view->goToPage((int)page, false))
        return EBOOK_ERR_STATE;
    return EBOOK_OK;
}

ebook_result_t ebook_engine_render_page(ebook_engine_t *engine, uint16_t *pixels,
                                        size_t pixel_capacity,
                                        ebook_render_progress_t progress, void *progress_user)
{
    if (!engine || !engine->view || !pixels)
        return EBOOK_ERR_ARGUMENT;
    size_t needed = (size_t)engine->style.width * (size_t)engine->style.height;
    if (pixel_capacity < needed)
        return EBOOK_ERR_ARGUMENT;
    if (progress)
        progress(progress_user, 0);
    std::fill(pixels, pixels + needed, rgb565(engine->style.background_color));
    try {
        LVColorDrawBuf buffer(engine->style.width, engine->style.height,
                              (lUInt8 *)pixels, 16);
        // autoResize=false: the caller-owned RGB565 buffer is already exactly
        // width x height; Draw must not replace it.
        engine->view->Draw(buffer, false);
    } catch (...) {
        return EBOOK_ERR_RENDER;
    }
    if (progress)
        progress(progress_user, 100);
    return EBOOK_OK;
}

size_t ebook_engine_page_image_count(const ebook_engine_t *engine)
{
    if (!engine || !engine->view)
        return 0;
    try {
        return page_images(const_cast<LVDocView *>(engine->view)).size();
    } catch (...) {
        return 0;
    }
}

ebook_result_t ebook_engine_render_page_image(const ebook_engine_t *engine, size_t index,
                                              uint16_t *pixels, size_t pixel_capacity,
                                              int width, int height)
{
    if (!engine || !engine->view || !pixels || width < 1 || height < 1 ||
        width > 4096 || height > 4096)
        return EBOOK_ERR_ARGUMENT;
    size_t needed = (size_t)width * (size_t)height;
    if (pixel_capacity < needed)
        return EBOOK_ERR_ARGUMENT;
    try {
        std::vector<LVImageSourceRef> images = page_images(const_cast<LVDocView *>(engine->view));
        if (index >= images.size())
            return EBOOK_ERR_STATE;
        LVImageSourceRef image = images[index];
        if (image.isNull())
            return EBOOK_ERR_UNSUPPORTED;
        int source_width = image->GetWidth();
        int source_height = image->GetHeight();
        if (source_width <= 0 || source_height <= 0)
            return EBOOK_ERR_UNSUPPORTED;
        double scale = std::min((double)width / (double)source_width,
                                (double)height / (double)source_height);
        int draw_width = std::max(1, (int)(source_width * scale + 0.5));
        int draw_height = std::max(1, (int)(source_height * scale + 0.5));
        draw_width = std::min(draw_width, width);
        draw_height = std::min(draw_height, height);
        int x = (width - draw_width) / 2;
        int y = (height - draw_height) / 2;
        std::fill(pixels, pixels + needed, rgb565(0x000000));
        LVColorDrawBuf buffer(width, height, (lUInt8 *)pixels, 16);
        buffer.Draw(image, x, y, draw_width, draw_height, true);
        return EBOOK_OK;
    } catch (const std::bad_alloc &) {
        return EBOOK_ERR_MEMORY;
    } catch (...) {
        return EBOOK_ERR_RENDER;
    }
}

size_t ebook_engine_toc_count(const ebook_engine_t *engine)
{
    return engine ? engine->toc.size() : 0;
}

ebook_result_t ebook_engine_toc_get(const ebook_engine_t *engine, size_t index,
                                    char *label, size_t capacity)
{
    if (!engine || !label || !capacity)
        return EBOOK_ERR_ARGUMENT;
    label[0] = 0;
    if (index >= engine->toc.size())
        return EBOOK_ERR_STATE;
    copy_unicode(engine->toc[index]->getName(), label, capacity);
    if (!label[0])
        std::snprintf(label, capacity, "%zu", index + 1);
    return EBOOK_OK;
}

ebook_result_t ebook_engine_go_to_toc(ebook_engine_t *engine, size_t index)
{
    if (!engine || !engine->view)
        return EBOOK_ERR_ARGUMENT;
    if (index >= engine->toc.size())
        return EBOOK_ERR_STATE;
    try {
        ldomXPointer pointer = engine->toc[index]->getXPointer();
        if (pointer.isNull())
            return EBOOK_ERR_STATE;
        int pages = engine->view->getPageCount();
        int page = engine->view->getBookmarkPage(pointer);
        if (pages <= 0 || page < 0 || page >= pages)
            return EBOOK_ERR_STATE;
        if (!engine->view->goToPage(page, false))
            return EBOOK_ERR_STATE;
        return EBOOK_OK;
    } catch (...) {
        return EBOOK_ERR_INTERNAL;
    }
}

ebook_result_t ebook_engine_get_location(const ebook_engine_t *engine,
                                         char *out, size_t capacity)
{
    if (!engine || !engine->view || !out || !capacity)
        return EBOOK_ERR_ARGUMENT;
    out[0] = 0;
    try {
        ldomXPointer pointer =
            const_cast<LVDocView *>(engine->view)->getBookmark(true);
        if (pointer.isNull())
            return EBOOK_ERR_STATE;
        lString32 text = pointer.toString();
        lString8 utf8 = UnicodeToUtf8(text);
        if (utf8.length() <= 0 || (size_t)utf8.length() >= capacity)
            return EBOOK_ERR_STATE;
        std::memcpy(out, utf8.c_str(), utf8.length() + 1);
        return EBOOK_OK;
    } catch (...) {
        return EBOOK_ERR_INTERNAL;
    }
}

ebook_result_t ebook_engine_go_to_location(ebook_engine_t *engine, const char *location,
                                           bool *clamped)
{
    if (!engine || !engine->view || !location)
        return EBOOK_ERR_ARGUMENT;
    if (clamped)
        *clamped = false;
    if (!*location)
        return EBOOK_ERR_STATE;
    try {
        ldomDocument *document = engine->view->getDocument();
        if (!document)
            return EBOOK_ERR_STATE;
        int pages = engine->view->getPageCount();
        if (pages <= 0)
            return EBOOK_ERR_STATE;
        ldomXPointer pointer = document->createXPointer(Utf8ToUnicode(location));
        if (pointer.isNull())
            return EBOOK_ERR_STATE;
        int page = engine->view->getBookmarkPage(pointer);
        bool adjusted = false;
        if (page < 0) {
            page = 0;
            adjusted = true;
        } else if (page >= pages) {
            page = pages - 1;
            adjusted = true;
        }
        if (!engine->view->goToPage(page, false))
            return EBOOK_ERR_STATE;
        if (clamped)
            *clamped = adjusted;
        return EBOOK_OK;
    } catch (...) {
        return EBOOK_ERR_INTERNAL;
    }
}

ebook_result_t ebook_engine_describe_current(const ebook_engine_t *engine,
                                             char *out, size_t capacity)
{
    if (!engine || !engine->view || !out || !capacity)
        return EBOOK_ERR_ARGUMENT;
    out[0] = 0;
    try {
        LVDocView *view = const_cast<LVDocView *>(engine->view);
        int page = view->getCurPage();
        if (page < 0)
            page = 0;
        char chapter[EBOOK_ENGINE_TITLE_MAX] = "";
        int best_page = -1;
        for (size_t i = 0; i < engine->toc.size(); ++i) {
            LVTocItem *item = engine->toc[i];
            int item_page = view->getBookmarkPage(item->getXPointer());
            if (item_page <= page && item_page >= best_page) {
                copy_unicode(item->getName(), chapter, sizeof(chapter));
                for (char *p = chapter; *p; ++p) {
                    if (*p == '\n' || *p == '\r' || *p == '\t')
                        *p = ' ';
                }
                best_page = item_page;
            }
        }
        if (chapter[0])
            std::snprintf(out, capacity, "%s · 第 %d 页", chapter, page + 1);
        else
            std::snprintf(out, capacity, "第 %d 页", page + 1);
        return EBOOK_OK;
    } catch (...) {
        return EBOOK_ERR_INTERNAL;
    }
}
