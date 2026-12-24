#include "wp_library.h"
#include "cJSON.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Host tests isolate the production protocol from Linux-specific fsync/rename. */
bool epass_replace_file(const char *path, const void *data, size_t length)
{
    FILE *f = fopen(path,"wb");
    if (!f) return false;
    bool ok = fwrite(data,1,length,f)==length;
    return !fclose(f) && ok;
}

static int ordinary, embedded, external, silent, grids, rotated;
static wp_asset_t sample;
static void check(void *ctx, const wp_asset_t *p, const char *dir, const char *name)
{
    (void)ctx;
    assert(*name && *dir);
    if (p->grid.columns) {
        ++grids;
        assert(p->grid.columns == 41 && p->grid.rows == 41 && p->grid.center == 840);
        if (p->grid.rotated_clockwise) ++rotated;
        if (p->audio[0]) sample = *p;
    } else {
        ++ordinary;
        embedded += p->embedded;
        external += *p->audio != 0;
        silent += p->missing_audio;
    }
}

static void write_file(const char *path, const char *data)
{
    FILE *f = fopen(path,"wb");
    assert(f && fwrite(data,1,strlen(data),f) == strlen(data));
    assert(!fclose(f));
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1],"samples")) {
        assert(wp_packages_visit(check,NULL) == 5);
        assert(ordinary == 3 && embedded == 1 && external == 1 && !silent);
        assert(grids == 2 && rotated == 1);
        puts("PASS: official fallback, both native grid and both audio packages");
        return 0;
    }
    /* The configured dimensions determine the frame count, bounded only by
       the signed index type. Reject multiplication overflow before computing it. */
    cJSON *dense = cJSON_Parse("{\"version\":2,\"uuid\":\"01234567-1234-abcd-abcd-000000000099\",\"loop\":{\"file\":\"grid.mp4\",\"view_grid\":{\"columns\":200,\"rows\":200}}}");
    wp_asset_t dense_asset;
    assert(dense && !wp_parse_package(dense,"sd/assets/grid0",&dense_asset));
    assert(dense_asset.grid.columns == 200 && dense_asset.grid.rows == 200 && dense_asset.grid.center == 20100);
    cJSON *grid = cJSON_GetObjectItem(cJSON_GetObjectItem(dense,"loop"),"view_grid");
    cJSON_AddNumberToObject(grid,"center",39999);
    assert(!wp_parse_package(dense,"sd/assets/grid0",&dense_asset) && dense_asset.grid.center == 39999);
    cJSON_SetNumberValue(cJSON_GetObjectItem(grid,"center"),40000);
    assert(wp_parse_package(dense,"sd/assets/grid0",&dense_asset));
    cJSON_SetNumberValue(cJSON_GetObjectItem(grid,"columns"),2147483647);
    assert(wp_parse_package(dense,"sd/assets/grid0",&dense_asset));
    cJSON_Delete(dense);
    puts("PASS: 200x200 grid, center bounds, integer overflow");
    cJSON *dynamic = cJSON_Parse("{\"version\":2,\"uuid\":\"01234567-1234-abcd-abcd-000000000099\",\"loop\":{\"file\":\"grid.mp4\",\"view_grid\":{\"columns\":20,\"rows\":20,\"time_frames\":124,\"timeline_fps\":24,\"packing\":\"view_major\"}}}");
    assert(dynamic && !wp_parse_package(dynamic,"sd/assets/grid0",&dense_asset));
    assert(dense_asset.grid.center == 210 && dense_asset.grid.time_frames == 124 && dense_asset.grid.timeline_fps == 24);
    assert(wp_grid_sample_count(20,20,124) == 49600);
    assert(wp_grid_sample_count(200,200,0) == 40000);
    assert(!wp_grid_sample_count(200,200,2147483647));
    assert(wp_grid_sample_index(210,124,24,0) == 26040);
    assert(wp_grid_sample_index(399,124,24,5166) == 49599);
    assert(wp_grid_sample_index(210,124,24,5167) == 26040);
    assert(wp_grid_sample_index(0,124,24,42) == 1);
    assert(wp_grid_sample_index(12,0,0,99999999) == 12);
    cJSON *timeline = cJSON_GetObjectItem(cJSON_GetObjectItem(dynamic,"loop"),"view_grid");
    cJSON_DeleteItemFromObject(timeline,"timeline_fps");
    assert(wp_parse_package(dynamic,"sd/assets/grid0",&dense_asset));
    cJSON_Delete(dynamic);
    puts("PASS: dynamic grid sample count, pose-independent timeline, wrap, static compatibility");

    static wp_library_t lib;
    assert(wp_packages_visit(check,NULL) == 6);
    assert(ordinary == 4 && embedded == 1 && external == 1 && silent == 1);
    assert(grids == 2 && rotated == 1 && sample.uuid[0]);
    wp_session_t home = {0}, app, changed = {0};
    const char *stock = "01234567-1234-abcd-abcd-000000000001";
    const char *other = "01234567-1234-abcd-abcd-000000000002";
    strcpy(home.current,sample.uuid);
    strcpy(home.order[0],other);
    strcpy(home.order[1],stock);
    strcpy(home.order[2],sample.uuid);
    assert(wp_session_begin(&home) && wp_session_read(&app));
    assert(wp_library_scan(&lib,&app) == 8);
    assert(lib.invalid_packages == 4 && lib.duplicate_packages == 1);
    int lib_audio = 0, lib_missing = 0;
    for (int i = 0; i < lib.count; ++i) {
        if (lib.items[i].has_audio) ++lib_audio;
        if (lib.items[i].missing_audio) ++lib_missing;
    }
    assert(lib_audio == 3 && lib_missing == 1);
    assert(!strcmp(lib.items[0].uuid,other));
    assert(lib.items[1].video_only && !strcmp(lib.items[1].uuid,stock));
    assert(!strcmp(lib.items[2].uuid,sample.uuid));
    assert(wp_library_focus(&lib,"","")==2);
    assert(wp_library_focus(&lib,stock,"")==1);
    assert(wp_library_focus(&lib,"","sd/wallpaper/flat.mp4")>=6);
    assert(wp_next_preview(&lib,0,1)==2 && wp_next_preview(&lib,2,-1)==0);
    assert(!wp_session_apply(&app,""));
    assert(!wp_session_apply(&app,"../invalid"));
    assert(wp_desktop_resume(&home)==2); /* Exit without change. */
    assert(!wp_session_read(&app) && wp_desktop_resume(&home)==0);
    assert(wp_session_begin(&home) && wp_session_read(&app));
    assert(wp_session_apply(&app,stock));
    strcpy(changed.order[0],other);
    strcpy(changed.order[1],sample.uuid);
    strcpy(changed.order[2],stock);
    assert(wp_desktop_resume(&changed)==2); /* Rescan reordered while away. */
    assert(wp_desktop_resume(&home)==1); /* Reboot persists explicit selection. */
    assert(wp_session_begin(&home) && wp_session_read(&app));
    assert(wp_session_apply(&app,other));
    strcpy(changed.order[0],stock);
    *changed.order[2]=0;
    assert(wp_desktop_resume(&changed)==1); /* Removed target -> previous wallpaper. */
    assert(wp_desktop_resume(&changed)==0); /* Never persist missing UUID. */
    write_file("session","short");
    assert(!wp_session_read(&app));
    assert(wp_desktop_resume(&home)==1);
    puts("PASS: desktop order, focus, preview skip, cancel, apply, reboot, lost SD, damaged session");
    int legacy = 0;
    for (int i = 0; i < lib.count; ++i) {
        wp_entry_t *e = &lib.items[i];
        if (!*e->uuid) {
            assert(e->grid_nx == 3 && e->grid_ny == 3);
            ++legacy;
        }
    }
    assert(legacy == 2);
    char path[128], data[640];
    wp_options_t d = sample.defaults;
    assert(d.recenter == 1 && d.sensitivity == 1);
    wp_options_t user = {4,1,270};
    assert(wp_pref_path(path,sizeof path,sample.uuid,sample.video));
    assert(wp_options_encode(data,sizeof data,sample.uuid,sample.video,d,user) > 0);
    write_file(path,data);
    d.sensitivity = 2;
    wp_options_t p = wp_options_load(sample.uuid,"renamed/grid.mp4",d);
    assert(p.preview_angle == 270 && p.sensitivity == 2 && p.recenter == 4);
    write_file(path,"V2 7 3 90 1\nwrong");
    assert(wp_options_load(sample.uuid,sample.video,d).recenter == 1);
    write_file(path,"broken");
    assert(wp_options_load(sample.uuid,sample.video,d).sensitivity == 2);
    assert(!wp_pref_path(path,sizeof path,"../escape",""));
    assert(wp_pref_path(path,sizeof path,"","old.mp4"));
    write_file(path,"V1 0 180 2\nold.mp4");
    p = wp_options_load("","old.mp4",d);
    assert(!p.recenter && p.preview_angle == 180 && p.sensitivity == 2);
    float x,y;
    wp_project(0.1f,0,20,90,1,&x,&y);
    assert(x == 0 && y < -0.29f && y > -0.30f && wp_recenter_speed(1) == 0.25f);
    wp_project(0.1f,0,20,0,2,&x,&y);
    assert(x > 0.44f && y == 0);
    puts("PASS: v1/v2, duplicate UUID, grid axes, audio, invalid assets, legacy and UUID preferences");
    return 0;
}
