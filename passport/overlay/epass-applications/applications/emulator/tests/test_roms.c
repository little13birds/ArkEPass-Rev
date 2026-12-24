#define _POSIX_C_SOURCE 200809L

#include "roms.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);    \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

static void make_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
}

static void make_dir(const char *path)
{
    if (mkdir(path, 0700) != 0 && errno != EEXIST) {
        perror(path);
        exit(2);
    }
}

static void remove_tree(const char *root)
{
    char path[512];
    static const char *const files[] = {
        "gb/a.GB", "gb/b.gb", "gb/ccc.gbc", "gb/d.dmg", "gb/e.nes",
        "gb/bad.txt", "gb/noext", "gb/link.gb", "gb/.hidden.gb",
        "gb/dir.gb", "nes/e.nes", "nes/a.gb", "nes/link.nes",
        "gba/game.gba", "gba/notgbc.gb",
    };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i) {
        snprintf(path, sizeof(path), "%s/%s", root, files[i]);
        remove(path);
    }
    snprintf(path, sizeof(path), "%s/gb/dir.gb", root);
    rmdir(path);
    snprintf(path, sizeof(path), "%s/gb", root);
    rmdir(path);
    snprintf(path, sizeof(path), "%s/nes", root);
    rmdir(path);
    snprintf(path, sizeof(path), "%s/gba", root);
    rmdir(path);
    rmdir(root);
}

int main(void)
{
    char root[] = "/tmp/emulator-roms-XXXXXX";
    if (!mkdtemp(root)) {
        perror("mkdtemp");
        return 2;
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/gb", root);
    make_dir(path);
    snprintf(path, sizeof(path), "%s/nes", root);
    make_dir(path);
    snprintf(path, sizeof(path), "%s/gba", root);
    make_dir(path);
    snprintf(path, sizeof(path), "%s/gb/a.GB", root);
    make_file(path, "alpha");
    snprintf(path, sizeof(path), "%s/gb/b.gb", root);
    make_file(path, "beta");
    snprintf(path, sizeof(path), "%s/gb/ccc.gbc", root);
    make_file(path, "color");
    snprintf(path, sizeof(path), "%s/gb/d.dmg", root);
    make_file(path, "dmg");
    snprintf(path, sizeof(path), "%s/gb/e.nes", root);
    make_file(path, "wrong system");
    snprintf(path, sizeof(path), "%s/gb/bad.txt", root);
    make_file(path, "wrong extension");
    snprintf(path, sizeof(path), "%s/gb/noext", root);
    make_file(path, "no extension");
    snprintf(path, sizeof(path), "%s/gb/.hidden.gb", root);
    make_file(path, "hidden");
    snprintf(path, sizeof(path), "%s/gb/dir.gb", root);
    make_dir(path);
    snprintf(path, sizeof(path), "%s/gb/link.gb", root);
    CHECK(symlink("a.GB", path) == 0);
    snprintf(path, sizeof(path), "%s/nes/e.nes", root);
    make_file(path, "nes");
    snprintf(path, sizeof(path), "%s/nes/a.gb", root);
    make_file(path, "wrong system");
    snprintf(path, sizeof(path), "%s/nes/link.nes", root);
    CHECK(symlink("e.nes", path) == 0);
    snprintf(path, sizeof(path), "%s/gba/game.gba", root);
    make_file(path, "gba");
    snprintf(path, sizeof(path), "%s/gba/notgbc.gb", root);
    make_file(path, "wrong system");

    const emu_system_t *gb = emu_system_get(EMU_SYSTEM_GB);
    const emu_system_t *nes = emu_system_get(EMU_SYSTEM_NES);
    const emu_system_t *gba = emu_system_get(EMU_SYSTEM_GBA);
    CHECK(gb && nes && gba);
    CHECK(!emu_system_get(EMU_SYSTEM_COUNT));

    CHECK(emu_system_accept(gb, "a.gb"));
    CHECK(emu_system_accept(gb, "A.GB"));
    CHECK(emu_system_accept(gb, "a.gbc"));
    CHECK(emu_system_accept(gb, "a.DMG"));
    CHECK(!emu_system_accept(gb, "a.nes"));
    CHECK(!emu_system_accept(gb, "a.gb.bak"));
    CHECK(!emu_system_accept(gb, ".gb"));
    CHECK(!emu_system_accept(gb, "gb"));
    CHECK(!emu_system_accept(gb, NULL));
    CHECK(emu_system_accept(nes, "e.nes"));
    CHECK(!emu_system_accept(nes, "e.NES.bak"));
    CHECK(emu_system_accept(gba, "GAME.GBA"));
    CHECK(!emu_system_accept(gba, "game.gb"));
    CHECK(!emu_system_accept(gba, "game.gba.bak"));
    CHECK(!emu_system_accept(gb, "game.gba"));
    CHECK(gba->buttons & EMU_BUTTON_BIT(EMU_BUTTON_L));
    CHECK(gba->buttons & EMU_BUTTON_BIT(EMU_BUTTON_R));
    CHECK(!(gb->buttons & EMU_BUTTON_BIT(EMU_BUTTON_L)));
    CHECK(!(nes->buttons & EMU_BUTTON_BIT(EMU_BUTTON_R)));
    CHECK(strcmp(emu_button_label(EMU_BUTTON_SELECT), "SELECT") == 0);
    CHECK(strcmp(emu_button_label(EMU_BUTTON_COUNT), "?") == 0);

    emu_rom_list_t list;
    memset(&list, 0, sizeof(list));
    CHECK(!emu_rom_list_open(&list, gb, "/tmp/definitely-missing-emulator-roms-dir"));
    CHECK(!list.opened && list.files.count == 0 && list.error != 0);
    emu_rom_list_close(&list);

    CHECK(emu_rom_list_open(&list, gb, root));
    CHECK(list.opened && list.error == 0 && list.files.count == 4);
    if (list.files.count == 4) {
        CHECK(strcmp(list.files.names[0], "a.GB") == 0);
        CHECK(strcmp(list.files.names[1], "b.gb") == 0);
        CHECK(strcmp(list.files.names[2], "ccc.gbc") == 0);
        CHECK(strcmp(list.files.names[3], "d.dmg") == 0);
    }
    CHECK(strstr(list.directory, "/gb") != NULL);
    CHECK(!emu_rom_list_path(NULL, 0, path, sizeof(path)));
    char got[768];
    CHECK(emu_rom_list_path(&list, 0, got, sizeof(got)));
    char want[768];
    snprintf(want, sizeof(want), "%s/gb/a.GB", root);
    CHECK(strcmp(got, want) == 0);
    CHECK(!emu_rom_list_path(&list, 4, got, sizeof(got)));
    CHECK(!emu_rom_list_path(&list, 0, got, 8));
    emu_rom_list_close(&list);
    CHECK(!list.opened && list.files.count == 0);
    emu_rom_list_close(&list);

    CHECK(emu_rom_list_open(&list, gba, root));
    CHECK(list.opened && list.files.count == 1);
    if (list.files.count == 1)
        CHECK(strcmp(list.files.names[0], "game.gba") == 0);
    emu_rom_list_close(&list);

    /* Trailing slashes are normalised before joining. */
    char with_slashes[512];
    snprintf(with_slashes, sizeof(with_slashes), "%s///", root);
    CHECK(emu_rom_list_open(&list, nes, with_slashes));
    CHECK(list.opened && list.files.count == 1);
    if (list.files.count == 1)
        CHECK(strcmp(list.files.names[0], "e.nes") == 0);
    emu_rom_list_close(&list);

    /* An existing but empty directory is a successful, empty scan. */
    snprintf(path, sizeof(path), "%s/empty", root);
    make_dir(path);
    char empty_root[512];
    snprintf(empty_root, sizeof(empty_root), "%s/empty", root);
    /* No gb subfolder here: open fails, which differs from "folder has no matching files". */
    CHECK(!emu_rom_list_open(&list, gb, empty_root));
    CHECK(!list.opened && list.error != 0);
    emu_rom_list_close(&list);
    rmdir(path);

    remove_tree(root);
    if (failures) {
        fprintf(stderr, "test_roms: %d failure(s)\n", failures);
        return EXIT_FAILURE;
    }
    printf("test_roms: PASS\n");
    return EXIT_SUCCESS;
}
