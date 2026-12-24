#pragma once
#include <lvgl.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* Draw the markers in a small transparent sibling over the existing progress bar.
 * Times are absolute milliseconds; the caller owns playback and seek policy. */
typedef struct {
    lv_obj_t *view;
    const lv_font_t *font;
    uint32_t duration, cursor, a, b;
    bool cursor_visible, cursor_dim, range_visible;
    const uint32_t *marks;
    const unsigned *mark_numbers;
    unsigned mark_count; int selected_mark;
} epass_timeline_t;

static inline uint32_t epass_timeline_move(uint32_t pos, uint32_t duration,
                                           int direction, uint32_t step)
{
    int64_t next = (int64_t)pos + (int64_t)direction * step;
    if (next < 0) return 0;
    if ((uint64_t)next > duration) return duration;
    return (uint32_t)next;
}

static inline int32_t epass_timeline_x(const lv_area_t *r, uint32_t pos, uint32_t duration)
{
    int32_t margin = lv_area_get_width(r)/55;
    int32_t width = lv_area_get_width(r) - 2*margin;
    if (pos > duration) pos = duration;
    return r->x1 + margin + (duration ? (int32_t)((uint64_t)pos * width / duration) : 0);
}

static inline void epass_timeline_triangle(lv_layer_t *layer, int32_t x, int32_t y,
                                           int32_t w, int32_t h, uint32_t color, lv_opa_t opa)
{
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.color = lv_color_hex(color);
    d.opa = opa;
    d.p[0].x = x-w; d.p[0].y = y;
    d.p[1].x = x+w; d.p[1].y = y;
    d.p[2].x = x;   d.p[2].y = y+h;
    lv_draw_triangle(layer,&d);
}

/* Rectangular handle + isosceles tip + thin precise locator line. */
static inline void epass_timeline_pointer(lv_layer_t *layer,int32_t x,int32_t top,
                                         int32_t baseline,int32_t bottom,int32_t unit,
                                         uint32_t color,lv_opa_t opa)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color=lv_color_hex(color);
    d.bg_opa=opa;
    int32_t head=top+7*unit,tip=head+5*unit;
    if (tip>=baseline) tip=baseline-1;
    lv_area_t rect={x-6*unit,top,x+6*unit,head-1};
    lv_draw_rect(layer,&d,&rect);
    epass_timeline_triangle(layer,x,head,6*unit,tip-head,color,opa);
    lv_area_t line={x,tip,x+unit-1,bottom};
    lv_draw_rect(layer,&d,&line);
}

static inline void epass_timeline_caption(lv_layer_t *layer,const epass_timeline_t *t,
                                           const lv_area_t *bounds,int32_t x,int32_t y,
                                           const char *text,uint32_t color)
{
    if (!t->font) return;
    int32_t w=lv_font_get_line_height(t->font)*2;
    lv_area_t a={x-w/2,y,x+w/2,y+lv_font_get_line_height(t->font)-1};
    if (a.x1<bounds->x1) {a.x2+=bounds->x1-a.x1;a.x1=bounds->x1;}
    if (a.x2>bounds->x2) {a.x1-=a.x2-bounds->x2;a.x2=bounds->x2;}
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font=t->font;d.text=text;d.text_local=1;d.align=LV_TEXT_ALIGN_CENTER;
    d.color=lv_color_hex(color);
    lv_draw_label(layer,&d,&a);
}

static inline void epass_timeline_draw(lv_event_t *event)
{
    epass_timeline_t *t = lv_event_get_user_data(event);
    if (!t->duration) return;
    lv_area_t r;
    lv_obj_get_coords(t->view,&r);
    lv_layer_t *layer = lv_event_get_layer(event);
    int32_t unit = lv_area_get_height(&r)/28;
    if (unit<1) unit=1;
    int32_t y = r.y2-8*unit;
    if (t->range_visible) {
        int32_t a = epass_timeline_x(&r,t->a,t->duration);
        int32_t b = epass_timeline_x(&r,t->b,t->duration);
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = lv_color_hex(0x9bc8ff);
        d.bg_opa = LV_OPA_30;
        if (b>a) {
            lv_area_t range = {a,y,b,r.y2};
            lv_draw_rect(layer,&d,&range);
        }
        epass_timeline_triangle(layer,a,y-5*unit,4*unit,5*unit,0x50d890,LV_OPA_COVER);
        epass_timeline_triangle(layer,b,y-5*unit,4*unit,5*unit,0xf4b942,LV_OPA_COVER);
        epass_timeline_caption(layer,t,&r,a,r.y1,"A",0x50d890);
        if (b-a>=12*unit) epass_timeline_caption(layer,t,&r,b,r.y1,"B",0xf4b942);

    }
    int32_t last_label=r.x1-40*unit;
    for (unsigned i=0;i<t->mark_count;i++) {
        int32_t x=epass_timeline_x(&r,t->marks[i],t->duration);
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color=lv_color_hex((int)i==t->selected_mark ? 0x9bc8ff : 0xa6abae);
        d.bg_opa=LV_OPA_COVER;
        lv_area_t line={x,y-4*unit,x+unit,r.y2};
        lv_draw_rect(layer,&d,&line);
        bool selected=(int)i==t->selected_mark;
        bool separated=true;
        if (t->selected_mark>=0 && (unsigned)t->selected_mark<t->mark_count && !selected) {
            int32_t distance=epass_timeline_x(&r,t->marks[t->selected_mark],t->duration)-x;
            separated=distance<=-20*unit || distance>=20*unit;
        }
        if (!t->range_visible && (selected || (separated && x-last_label>=22*unit))) {
            char label[12];
            snprintf(label,sizeof label,"%02u",t->mark_numbers ? t->mark_numbers[i] : i+1);
            epass_timeline_caption(layer,t,&r,x,r.y1,label,
                                    (int)i==t->selected_mark ? 0x9bc8ff : 0xa6abae);
            last_label=x;
        }
    }
    if (t->cursor_visible)
        epass_timeline_pointer(layer,epass_timeline_x(&r,t->cursor,t->duration),
                               r.y1,y,r.y2,unit,0xffffff,
                               t->cursor_dim ? LV_OPA_40 : LV_OPA_COVER);
}

static inline void epass_timeline_init(epass_timeline_t *t, lv_obj_t *parent,
                                       int x,int y,int w,int h,const lv_font_t *font)
{
    t->font=font;
    t->view = lv_obj_create(parent);
    lv_obj_remove_style_all(t->view);
    lv_obj_remove_flag(t->view,LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(t->view,x,y);
    lv_obj_set_size(t->view,w,h);
    lv_obj_add_event_cb(t->view,epass_timeline_draw,LV_EVENT_DRAW_MAIN,t);
}

static inline void epass_timeline_update(epass_timeline_t *t, uint32_t duration, uint32_t cursor,
                                        bool visible,bool dim,bool range,uint32_t a,uint32_t b)
{
    if (!t->view) return;
    if (t->duration==duration && t->cursor==cursor && t->cursor_visible==visible &&
        t->cursor_dim==dim && t->range_visible==range && t->a==a && t->b==b) return;
    t->duration=duration; t->cursor=cursor; t->cursor_visible=visible;
    t->cursor_dim=dim; t->range_visible=range; t->a=a; t->b=b;
    lv_obj_invalidate(t->view);
}

static inline void epass_timeline_marks(epass_timeline_t *t,const uint32_t *marks,
                                         const unsigned *numbers,unsigned count,int selected)
{
    if (!t->view) return;
    if (t->marks==marks && t->mark_numbers==numbers && t->mark_count==count && t->selected_mark==selected) return;
    t->marks=marks; t->mark_numbers=numbers; t->mark_count=count;t->selected_mark=selected;
    lv_obj_invalidate(t->view);
}
