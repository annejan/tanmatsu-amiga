// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Amiga's menu (components/port/amenu.c) on the PC, through the badge's
// own input structures: the port kit's scripted badge (tpk_menu/test/script.h)
// plays every page three times, by the keys only, by a gamepad only and by a
// mouse only, and each must do the same things. The Amiga's work (disks,
// states, restarts) is a stand-in that writes down what it was asked.
//   amenutest [folder for pictures]
#include "amenu.h"
#include "script.h"
#include "tpk_menu_draw.h"

static int failed;
#define CHECK(what)                                                           \
    do {                                                                      \
        if (!(what)) {                                                        \
            printf("FAILED %s, line %d: %s\n", script_test, __LINE__, #what); \
            failed++;                                                         \
        }                                                                     \
    } while (0)

// ---- The Amiga's side ----------------------------------------------------------

static char did_log[600];
static void did(const char* format, int a, int b) {
    const size_t n = strlen(did_log);
    snprintf(did_log + n, sizeof(did_log) - n, format, a, b);
}

static const char* const disks[] = {
    "Extras 1.3.adf",       "Glenz (Disk 1 of 2).adf", "Glenz (Disk 2 of 2).adf", "Harbour Lights.dms",
    "Lantern (Side A).adz", "Lantern (Side B).adz",    "Moss Garden.adf",         "Orbit Demo.adf",
    "Paint Box.adf",        "Quiet Engines.adf",       "Workbench 1.3.adf",       "Xylophone Music Disk.dms",
};
static const char* const hds[]      = {"games.hdf", "workbench31.hdf"};
static const char* const kicks[]    = {"kick13.rom", "kick31-a1200.rom", "kick31-cd32.rom"};
static const char* const memories[] = {
    "A500: 512 KB chip + 512 KB slow",
    "A500: 1 MB chip",
    "A1200: 2 MB chip",
    "A1200: 2 MB chip + 4 MB fast",
    "CD32: 2 MB chip",
};
static const char* const views[] = {"pal", "plain", "overscan"};
static const char* const cds[]   = {"Copper Canyon.cue", "Night Ferry.iso"};
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static amenu_host_t host;
static bool         slot_used[AMENU_SLOTS];
static const char*  fails;  // what the next piece of the Amiga's work answers (NULL: it is done)

static const char* answer(void) {
    const char* why = fails;
    fails           = NULL;
    return why;
}

static bool app_slot(int slot, char* text, size_t size) {
    static const char* const when[AMENU_SLOTS] = {"27 Dec 14:32", "28 Dec 09:10", "26 Dec 21:05", "28 Dec 09:10"};
    snprintf(text, size, "%s", when[slot]);
    return slot_used[slot];
}
static const char* app_save(int slot) {
    did("save %d; ", slot, 0);
    const char* why = answer();
    if (why == NULL) {
        slot_used[slot] = true;
        snprintf(host.toast, sizeof(host.toast), "Saved in slot %d", slot + 1);
    }
    return why;
}
static const char* app_load(int slot) {
    did("load %d; ", slot, 0);
    snprintf(host.toast, sizeof(host.toast), "Loaded slot %d", slot + 1);
    return answer();
}
static const char* app_disk(int drive, int index) {
    did("disk %d %d; ", drive, index);
    const char* why = answer();
    // (a disk that cannot be used leaves the drive empty, as on the badge)
    host.df[drive] = why == NULL ? index : -1;
    return why;
}
static const char* app_cd(int index) {
    did("cd %d; ", index, 0);
    host.cd = index;
    return answer();
}
static const char* app_restart(int kick, int memory) {
    did("restart %d %d; ", kick, memory);
    const char* why = answer();
    if (why == NULL) {
        host.kick       = kick;
        host.memory     = memory;
        host.cd_machine = memory == 4;
    }
    return why;
}
static const char* app_hard_disk(int index, int new_mb) {
    did("hd %d %d; ", index, new_mb);
    const char* why = answer();
    if (why == NULL) {
        host.hd = new_mb > 0 ? 0 : index;
    }
    return why;
}
static const char* app_reset(void) {
    did("reset; ", 0, 0);
    return answer();
}
static const char* app_other(int disk) {
    did("other %d; ", disk, 0);
    const char* why = answer();
    if (why == NULL && host.cd_machine) host.cd = disk;
    if (why == NULL && !host.cd_machine) host.df[0] = disk;
    return why;
}
static const char* app_set(amenu_set_t what) {
    did("set %d; ", (int)what, 0);
    const char* why = answer();
    if (why != NULL && what == AMENU_SET_FD_WRITE) {
        host.fd_write = !host.fd_write;  // as it was
    }
    return why;
}

static tpk_menu_config_t config = {
    .machine = "Amiga",
    .picture = script_picture,
    .show    = script_show,
    .volume  = amenu_volume_key,
    .accent  = AMENU_ACCENT,  // as the app has them
    .mark    = AMENU_MARK,
};

// ---- The same things by each device ----------------------------------------------

typedef enum {
    BY_KEYS,
    BY_PAD,
    BY_MOUSE
} by_t;
static const char* const by_name[] = {"keys", "pad", "mouse"};
static by_t              by;
static tpk_page_t        now;  // the page the player is on, as far as the place of its rows goes: for the mouse
static tpk_row_t         now_rows[100];
static int               now_row;  // the chosen row, for the keys and the pad
static char              now_text[16];

// The player is on a page with `count` rows, of which those in `values` (a
// bit each) have a value to change; `lines` of text over the rows of a
// question or an error (0: none); `row`: the row that is chosen.
static void on(int count, unsigned values, int lines, int row) {
    memset(now_rows, 0, sizeof(now_rows));
    for (int i = 0; i < count; i++) {
        now_rows[i].label = "";
        if (i < 32 && (values >> i & 1)) {
            now_rows[i].value  = "";
            now_rows[i].change = true;
        }
    }
    now_text[0] = '\0';
    for (int i = 1; i < lines; i++) strcat(now_text, "\n");
    if (lines > 0) strcat(now_text, ".");
    now = (tpk_page_t){.rows = now_rows, .count = count};
    if (lines > 0) {
        now.head = "?";
        now.text = now_text;
    }
    now_row = row;
    // A list that is longer than the page stands so that its chosen row shows
    const int fit = tpk_menu_rows_fit(&now);
    if (count > fit && row >= fit) {
        now.first = count - fit;
    }
}
#define MENU_VALUES    0x0E    // Disk, Save, Load
#define OPTIONS_VALUES 0x0F87  // all but the four names, Keys and Restart
static void on_menu(void) {
    on(7, MENU_VALUES, 0, 0);
}
static void on_options(void) {
    on(14, OPTIONS_VALUES, 0, 0);
}

// Moves the pointer onto a part of a row
static void mouse_row(int row, tpk_part_t part) {
    for (int y = 0; y < TPK_MENU_H; y += 2) {
        for (int x = 30; x < TPK_MENU_W - 30; x += 6) {
            tpk_part_t got;
            if (tpk_menu_row_at(&now, x, y, &got) == row && got == part) {
                mouse_to(x + 2, y + 6);
                return;
            }
        }
    }
    printf("FAILED %s: row %d is not on the page\n", script_test, row);
    exit(1);
}

// Goes to a row of the page, from the row the player is on
static void go(int row) {
    if (by == BY_MOUSE) {
        // A row that does not show: the wheel goes to the list's end or to
        // its start, and the list stands there
        const int fit = tpk_menu_rows_fit(&now);
        if (row >= now.first + fit) {
            wheel(-now.count);
            wait_ms(20 * now.count);  // the menu takes a step of the wheel at each look
            now.first = now.count - fit;
        } else if (row < now.first) {
            wheel(now.count);
            wait_ms(20 * now.count);
            now.first = 0;
        }
        mouse_row(row, TPK_PART_ROW);
    }
    for (; now_row < row; now_row++) {
        if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_DOWN);
        if (by == BY_PAD) pad("d");
    }
    for (; now_row > row; now_row--) {
        if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_UP);
        if (by == BY_PAD) pad("u");
    }
    now_row = row;
}
static void choose(void) {
    if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_RETURN);
    if (by == BY_PAD) pad("a");  // the bottom button
    if (by == BY_MOUSE) {
        mouse_row(now_row, TPK_PART_ROW);  // not on its value: a click there changes it
        click(1);
    }
}
static void back(void) {
    if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_ESC);
    if (by == BY_PAD) pad("b");  // the right button
    if (by == BY_MOUSE) click(2);
}
// Back to the Amiga from any page: the power button, the pad's Home. A mouse
// has no such button: it goes back a page, `pages` times.
static void close_menu(int pages) {
    if (by == BY_KEYS) power();
    if (by == BY_PAD) pad("h");
    for (int i = 0; by == BY_MOUSE && i < pages; i++) click(2);
}
// Left or right on the row the player is on
static void change(int step) {
    if (by == BY_KEYS) key(step < 0 ? BSP_INPUT_NAVIGATION_KEY_LEFT : BSP_INPUT_NAVIGATION_KEY_RIGHT);
    if (by == BY_PAD) pad(step < 0 ? "l" : "r");
    if (by == BY_MOUSE) {
        mouse_row(now_row, step < 0 ? TPK_PART_LESS : TPK_PART_MORE);
        click(1);
    }
}
// A question stands, with "No" chosen: the player reads it first
static void on_question(int lines) {
    on(2, 0, lines, 0);
    wait_ms(600);
}
static void shot_by(const char* name) {
    char full[48];
    snprintf(full, sizeof(full), "%s-%s", name, by_name[by]);
    if (by == BY_MOUSE) mouse_row(now_row, TPK_PART_ROW);  // (so that the row shows as chosen)
    shot(full);
}

static void expect(const char* log) {
    if (strcmp(did_log, log) != 0) {
        printf("FAILED %s:\n  did:    %s\n  expect: %s\n", script_test, did_log, log);
        failed++;
    }
}

// The Amiga runs (an A1200 with the first Glenz disk in DF0:) and the menu opens
static void begin(const char* test) {
    static char name[80];
    snprintf(name, sizeof(name), "%s by %s", test, by_name[by]);
    host = (amenu_host_t){
        .disks        = disks,
        .disk_count   = COUNT(disks),
        .hds          = hds,
        .hd_count     = COUNT(hds),
        .kicks        = kicks,
        .kick_count   = COUNT(kicks),
        .memories     = memories,
        .memory_count = COUNT(memories),
        .views        = views,
        .view_count   = COUNT(views),
        .cds          = cds,
        .cd_count     = COUNT(cds),
        .df           = {1, -1},
        .hd           = -1,
        .hd_write     = true,
        .kick         = 1,
        .memory       = 3,
        .draw_now     = 1,
        .volume       = 60,
        .crt          = true,
        .cd           = -1,
        .slot_text    = app_slot,
        .save         = app_save,
        .load         = app_load,
        .disk         = app_disk,
        .cd_in        = app_cd,
        .restart      = app_restart,
        .hard_disk    = app_hard_disk,
        .reset        = app_reset,
        .other        = app_other,
        .set          = app_set,
    };
    amenu_keys(&config.keys, &config.key_count);
    tpk_menu_init(&config);  // no list stands anywhere
    script_begin(name);
    wait_ms(30);  // the menu opens: the player needs a moment
    tpk_menu_device(by == BY_KEYS ? TPK_KEYS : by == BY_PAD ? TPK_PAD : TPK_MOUSE);
    memset(slot_used, 0, sizeof(slot_used));
    slot_used[0] = slot_used[2] = true;
    fails                       = NULL;
    did_log[0]                  = '\0';
    on_menu();
}

static void every_page(void) {
    // Back to the game: the first row is chosen
    begin("back to the game");
    if (by == BY_MOUSE) go(0);
    shot_by("menu");
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("");
    CHECK(host.toast[0] == '\0');

    // The power button, the pad's Home and the right mouse button close it
    begin("closes");
    close_menu(1);
    CHECK(amenu_run(&host) == AMENU_BACK);
    // ... and so does the way back
    begin("back closes");
    back();
    CHECK(amenu_run(&host) == AMENU_BACK);

    // The next disk: Right on the Disk row puts it in and the menu stays.
    // Left twice from there is the disk before the first one.
    begin("the next disk");
    go(1);
    change(1);
    shot_by("menu-disk");
    change(-1);
    change(-1);
    close_menu(1);
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("disk 0 2; disk 0 1; disk 0 0; ");
    CHECK(host.df[0] == 0);
    // ... and round the end
    begin("the next disk, round");
    host.df[0] = COUNT(disks) - 1;
    go(1);
    change(1);
    close_menu(1);
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("disk 0 0; ");
    // From an empty drive, Right is the first disk and Left the last
    begin("the next disk, from none");
    host.df[0] = -1;
    go(1);
    change(-1);
    close_menu(1);
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("disk 0 11; ");

    // All disks: the list stands at the disk in the drive ("No disk" is row
    // 0). Another one goes in, and the Amiga goes on.
    begin("a disk from the list");
    go(1);
    choose();
    on(1 + COUNT(disks), 0, 0, 2);
    if (by == BY_MOUSE) go(2);
    shot_by("disks");
    go(3);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("disk 0 2; ");
    // The last one of the list, which does not show at first
    begin("the last disk of the list");
    go(1);
    choose();
    on(1 + COUNT(disks), 0, 0, 2);
    go(COUNT(disks));
    shot_by("disks-end");
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("disk 0 11; ");
    // "No disk" takes it out
    begin("no disk");
    go(1);
    choose();
    on(1 + COUNT(disks), 0, 0, 2);
    go(0);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("disk 0 -1; ");
    // The disk that is in, chosen again: nothing is asked of the Amiga
    begin("the same disk");
    go(1);
    choose();
    on(1 + COUNT(disks), 0, 0, 2);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("");
    // Back from the list is the menu; the power button in it the Amiga
    begin("back from the disks");
    go(1);
    choose();
    on(1 + COUNT(disks), 0, 0, 2);
    back();
    on_menu();
    now_row = 1;
    go(6);
    choose();
    CHECK(amenu_run(&host) == AMENU_LEAVE);
    expect("");
    begin("the disks close");
    go(1);
    choose();
    close_menu(2);
    CHECK(amenu_run(&host) == AMENU_BACK);

    // A disk that the Amiga cannot use: the menu stays and says so
    begin("a disk that fails");
    fails = "DF0: cannot use Glenz (Disk 2 of 2).adf";
    go(1);
    choose();
    on(1 + COUNT(disks), 0, 0, 2);
    go(3);
    choose();
    on_menu();
    now_row = 1;
    shot_by("menu-disk-fails");
    back();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("disk 0 2; ");
    CHECK(host.df[0] == -1);

    // Save in slot 3: two to the right on the row. The menu closes, with a
    // line for over the Amiga's picture.
    begin("save in slot 3");
    go(2);
    shot_by("menu-save");
    change(1);
    shot_by("menu-save-empty");  // slot 2 holds nothing
    change(1);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("save 2; ");
    CHECK(host.slot == 2 && strcmp(host.toast, "Saved in slot 3") == 0);

    // A save that fails: the menu stays and says why
    begin("a save that fails");
    fails = "Not saved: the card is full";
    go(2);
    choose();
    shot_by("menu-not-saved");
    back();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("save 0; ");
    CHECK(host.toast[0] == '\0');

    // Load: slot 4 is empty (one to the left, round the end) and the menu
    // says so; slot 3 loads
    begin("load");
    slot_used[1] = true;  // so that a step the wrong way would load
    go(3);
    change(-1);
    choose();
    shot_by("menu-load-empty");
    change(-1);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("load 2; ");
    CHECK(host.slot == 2 && strcmp(host.toast, "Loaded slot 3") == 0);

    // Options: every value once, then Leave
    begin("options");
    go(4);
    choose();
    on_options();
    if (by == BY_MOUSE) go(0);
    shot_by("options");
    change(1);   // volume 65
    change(-1);  // 60
    change(-1);  // 55
    go(1);
    change(-1);  // picture: round the end, overscan
    go(2);
    change(1);  // port 1: a joystick
    shot_by("options-port1");
    go(7);
    change(1);  // disk writes on
    shot_by("options-disk-writes");
    go(8);
    change(1);  // hard disk writes off
    go(9);
    change(1);  // colours: direct
    go(10);
    change(-1);  // draw rate: round the end, every 4th frame
    go(11);
    change(1);  // speed figures on
    shot_by("options-end");
    back();
    on_menu();
    now_row = 4;
    go(6);
    choose();
    CHECK(amenu_run(&host) == AMENU_LEAVE);
    expect("set 0; set 0; set 0; set 1; set 2; set 3; set 4; set 5; set 6; set 7; ");
    CHECK(host.volume == 55 && host.view == 2 && host.port1_joy && host.fd_write && !host.hd_write);
    CHECK(!host.crt && host.draw == 4 && host.figures);

    // Enter, the pad's bottom button or a click on a value's row is its next value
    begin("choose changes");
    go(4);
    choose();
    on_options();
    go(1);
    choose();
    go(10);
    choose();
    close_menu(2);
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("set 1; set 6; ");
    CHECK(host.view == 1 && host.draw == 1);

    // Disk writes that the Amiga cannot turn on: the row says off again,
    // and the page why
    begin("disk writes that fail");
    fails = "DF0: the card does not take writes";
    go(4);
    choose();
    on_options();
    go(7);
    change(1);
    shot_by("options-fails");
    close_menu(2);
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("set 3; ");
    CHECK(!host.fd_write);

    // The second drive: a disk from the list
    begin("the second drive");
    go(4);
    choose();
    on_options();
    go(3);
    choose();
    on(1 + COUNT(disks), 0, 0, 0);
    if (by == BY_MOUSE) go(0);
    shot_by("second-drive");
    go(3);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("disk 1 2; ");

    // A hard disk: the question first. No: the list again. Yes: the Amiga
    // restarts with it.
    begin("a hard disk");
    go(4);
    choose();
    on_options();
    go(4);
    choose();
    on(1 + COUNT(hds) + AMENU_NEW_HDS, 0, 0, 0);
    if (by == BY_MOUSE) go(0);
    shot_by("hard-disks");
    go(2);
    choose();
    on_question(7);
    if (by == BY_MOUSE) go(0);
    shot_by("hard-disk-question");
    choose();  // "No" is chosen
    on(1 + COUNT(hds) + AMENU_NEW_HDS, 0, 0, 0);
    now_row = 2;
    if (by == BY_MOUSE) go(2);
    choose();
    on_question(7);
    go(1);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("hd 1 0; ");
    // A new one of 100 MB
    begin("a new hard disk");
    go(4);
    choose();
    on_options();
    go(4);
    choose();
    on(1 + COUNT(hds) + AMENU_NEW_HDS, 0, 0, 0);
    go(4);
    choose();
    on_question(8);
    if (by == BY_MOUSE) go(0);
    shot_by("hard-disk-new");
    go(1);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("hd -1 100; ");
    // With a hard disk in there is no Save and no Load; "No hard disk"
    // takes it out
    begin("no hard disk");
    host.hd = 0;
    on(5, 0x02, 0, 0);
    if (by == BY_MOUSE) go(0);
    shot_by("menu-hard-disk");
    go(2);
    choose();
    on_options();
    go(4);
    shot_by("options-hard-disk");
    choose();
    on(1 + COUNT(hds) + AMENU_NEW_HDS, 0, 0, 1);
    go(0);
    choose();
    on_question(4);
    go(1);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("hd -1 0; ");
    // The one that is in, chosen again: no question, the options again
    begin("the same hard disk");
    host.hd = 1;
    on(5, 0x02, 0, 0);
    go(2);
    choose();
    on_options();
    go(4);
    choose();
    on(1 + COUNT(hds) + AMENU_NEW_HDS, 0, 0, 2);
    choose();
    on_options();
    now_row = 4;
    close_menu(2);
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("");

    // Another Kickstart: the question, then the Amiga restarts
    begin("a kickstart");
    go(4);
    choose();
    on_options();
    go(5);
    choose();
    on(COUNT(kicks), 0, 0, 1);
    if (by == BY_MOUSE) go(1);
    shot_by("kickstarts");
    go(0);
    choose();
    on_question(4);
    if (by == BY_MOUSE) go(0);
    shot_by("kickstart-question");
    go(1);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("restart 0 3; ");
    // The power button in the question: the Amiga goes on as it was
    begin("a kickstart, not after all");
    go(4);
    choose();
    on_options();
    go(5);
    choose();
    on(COUNT(kicks), 0, 0, 1);
    go(0);
    choose();
    on_question(4);
    close_menu(4);
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("");

    // Another machine, which this Kickstart cannot run: the options stay
    // and say why
    begin("a machine that fails");
    fails = "This Kickstart does not run on the CD32";
    go(4);
    choose();
    on_options();
    go(6);
    choose();
    on(COUNT(memories), 0, 0, 3);
    if (by == BY_MOUSE) go(3);
    shot_by("machines");
    go(4);
    choose();
    on_question(4);
    go(1);
    choose();
    on_options();
    now_row = 6;
    shot_by("options-machine-fails");
    close_menu(2);
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("restart 1 4; ");
    CHECK(host.memory == 3);
    // ... and one that it can
    begin("a machine");
    go(4);
    choose();
    on_options();
    go(6);
    choose();
    on(COUNT(memories), 0, 0, 3);
    go(2);
    choose();
    on_question(4);
    go(1);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("restart 1 2; ");

    // The keys, and back from them; then Restart: first no, then yes
    begin("keys and restart");
    go(4);
    choose();
    on_options();
    go(12);
    choose();
    shot(by == BY_KEYS ? "keys-keys" : by == BY_PAD ? "keys-pad" : "keys-mouse");
    back();
    go(13);
    choose();
    on_question(2);
    if (by == BY_MOUSE) go(0);
    shot_by("restart");
    choose();  // "No" is chosen
    on_options();
    now_row   = 13;
    now.first = 14 - tpk_menu_rows_fit(&now);
    if (by == BY_MOUSE) go(13);
    choose();
    on_question(2);
    go(1);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("reset; ");

    // Other game: the list of the disks, without "No disk", at the one in
    // the drive. The Amiga starts again with the chosen one, after a
    // question with "No" chosen.
    begin("other game");
    go(5);
    choose();
    on(COUNT(disks), 0, 0, 1);
    if (by == BY_MOUSE) go(1);
    shot_by("other-game");
    go(6);
    choose();
    on_question(4);
    if (by == BY_MOUSE) go(0);
    shot_by("other-game-question");
    go(1);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("other 6; ");
    // Enter three times on Other game does not throw the running game away:
    // the list opens on it, and the question on "No"
    begin("other game, the same one, by Enter alone");
    go(5);
    choose();
    on(COUNT(disks), 0, 0, 1);
    go(1);
    choose();
    on_question(4);
    go(0);
    choose();
    on(COUNT(disks), 0, 0, 1);
    close_menu(2);
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("");
    begin("back from other game");
    go(5);
    choose();
    on(COUNT(disks), 0, 0, 1);
    back();
    on_menu();
    now_row = 5;
    go(6);
    choose();
    CHECK(amenu_run(&host) == AMENU_LEAVE);
    expect("");

    // The CD32: a CD in the place of the disks, and no second drive
    begin("the CD32");
    host.cd_machine = true;
    host.memory     = 4;
    host.cd         = 0;
    on(7, 0x0C, 0, 0);  // (the CD has no next one by Left and Right: it would restart)
    if (by == BY_MOUSE) go(0);
    shot_by("menu-cd32");
    go(1);
    choose();
    on(1 + COUNT(cds), 0, 0, 1);
    if (by == BY_MOUSE) go(1);
    shot_by("cds");
    go(2);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("cd 1; ");
    begin("the CD32's options");
    host.cd_machine = true;
    host.memory     = 4;
    host.cd         = 0;
    on(7, 0x0C, 0, 0);
    go(4);
    choose();
    on(13, 0x07C7, 0, 0);
    if (by == BY_MOUSE) go(0);
    shot_by("options-cd32");
    go(12);
    choose();
    on_question(2);
    go(1);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("reset; ");
    begin("the CD32's other game");
    host.cd_machine = true;
    host.cd         = 0;
    on(7, 0x0C, 0, 0);
    go(5);
    choose();
    on(COUNT(cds), 0, 0, 0);
    go(1);
    choose();
    on_question(4);
    go(1);
    choose();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("other 1; ");

    // No disk image on the card: no Disk row and no Other game
    begin("no disks");
    host.disk_count = 0;
    host.df[0]      = -1;
    on(5, 0x06, 0, 0);
    if (by == BY_MOUSE) go(0);
    shot_by("menu-no-disks");
    go(3);
    choose();
    on(13, 0x07C7, 0, 0);
    if (by == BY_MOUSE) go(0);
    shot_by("options-no-disks");
    back();
    on(5, 0x06, 0, 3);
    go(4);
    choose();
    CHECK(amenu_run(&host) == AMENU_LEAVE);
    expect("");
}

// The volume keys while a page stands: the Volume row follows
static void volume_keys(void) {
    by = BY_KEYS;
    begin("the volume keys");
    go(4);
    choose();
    on_options();
    key(BSP_INPUT_NAVIGATION_KEY_VOLUME_UP);
    key(BSP_INPUT_NAVIGATION_KEY_VOLUME_UP);
    key(BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN);
    shot("options-volume-keys");
    power();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("set 0; set 0; set 0; ");
    CHECK(host.volume == 65);
    // At the end of the range nothing is asked of the Amiga
    begin("the volume's end");
    host.volume = 100;
    key(BSP_INPUT_NAVIGATION_KEY_VOLUME_UP);
    power();
    CHECK(amenu_run(&host) == AMENU_BACK);
    expect("");
}

// ---- A badge script on the PC ------------------------------------------------

// The "keys" line that a debug build plays on the badge (port.c,
// player_task()), played here against the stand-in Amiga: which rows it
// lands on, and what it asks of the Amiga, is known before a slot on the
// badge is spent. Outside the menu a wait and a picture do nothing and the
// power button opens the menu, as on the badge. The Amiga here is begin()'s:
// an A1200 with this test's disks, hard disk images and Kickstarts.
//   amenutest --keys "<steps>" [folder for the menu's pictures]
static int replay(const char* steps) {
    static const struct {
        const char*                name;
        bsp_input_navigation_key_t key;
    } keys[] = {
        {"esc", BSP_INPUT_NAVIGATION_KEY_ESC},        {"up", BSP_INPUT_NAVIGATION_KEY_UP},
        {"down", BSP_INPUT_NAVIGATION_KEY_DOWN},      {"left", BSP_INPUT_NAVIGATION_KEY_LEFT},
        {"right", BSP_INPUT_NAVIGATION_KEY_RIGHT},    {"enter", BSP_INPUT_NAVIGATION_KEY_RETURN},
        {"back", BSP_INPUT_NAVIGATION_KEY_BACKSPACE}, {"home", BSP_INPUT_NAVIGATION_KEY_HOME},
        {"end", BSP_INPUT_NAVIGATION_KEY_END},        {"f1", BSP_INPUT_NAVIGATION_KEY_F1},
    };
    static char words[400][24];
    static int  word_of[MAX_STEPS];
    int         count = 0, shots = 0, at = 0;
    for (const char* c = steps; *c != '\0' && count < 400;) {
        const size_t n = strcspn(c, ",");
        snprintf(words[count++], sizeof(words[0]), "%.*s", (int)(n < 23 ? n : 23), c);
        c += n + (c[n] == ',');
    }
    by = BY_KEYS;
    begin("a badge script");
    script_steps = script_at = 0;
    while (at < count) {
        // Outside the menu
        if (strcmp(words[at], "shot") == 0) {
            printf("  %3d shot-%c: the Amiga's picture\n", at, 'a' + shots++ % 26);
        }
        if (strcmp(words[at++], "power") != 0) {
            continue;
        }
        // The menu opens: the rest of the steps are for it, as far as it takes them
        script_steps = script_at = 0;
        wait_ms(60);
        const int shots_before   = shots;
        for (int w = at; w < count; w++) {
            const int from = script_steps;
            char      word[24];
            snprintf(word, sizeof(word), "%s", words[w]);
            char* star = strchr(word, '*');
            if (star != NULL) *star = '\0';
            if (word[0] >= '0' && word[0] <= '9') {
                wait_ms(atoi(word));
            } else if (strcmp(word, "shot") == 0) {
                char name[16];
                snprintf(name, sizeof(name), "shot-%c", 'a' + shots++ % 26);
                wait_ms(150);
                shot(name);
            } else if (strcmp(word, "power") == 0) {
                power();
                wait_ms(120);
            } else if (word[0] == '=') {
                letter(word[1]);
                wait_ms(60);
            } else {
                bsp_input_navigation_key_t k = BSP_INPUT_NAVIGATION_KEY_NONE;
                for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
                    if (strcmp(word, keys[i].name) == 0) k = keys[i].key;
                }
                if (k == BSP_INPUT_NAVIGATION_KEY_NONE) {
                    printf("no key \"%s\"\n", word);
                    return 1;
                }
                nav_event(k, true, 0);
                wait_ms(star != NULL ? atoi(star + 1) : 60);
                nav_event(k, false, 0);
                wait_ms(60);
            }
            for (int i = from; i < script_steps; i++) word_of[i] = w;
        }
        wait_ms(5000);  // (the badge's player closes a menu that the steps left open)
        word_of[script_steps - 1] = count;
        did_log[0]                = '\0';
        host.toast[0]             = '\0';
        const amenu_did_t did_now = amenu_run(&host);
        const int         used    = script_at > 0 ? word_of[script_at - 1] : at - 1;
        // (the pictures of the steps that the menu did not take are not taken)
        int taken = shots_before;
        for (int w = at; w <= used && w < count; w++) taken += strcmp(words[w], "shot") == 0;
        shots = taken;
        printf("  %3d the menu closes after \"%s\" (%s): asked: %s%s%s\n", used < count ? used : count - 1,
               used < count ? words[used] : "the end of the steps", did_now == AMENU_LEAVE ? "LEAVE" : "back to the Amiga",
               did_log[0] ? did_log : "nothing", host.toast[0] ? "; says: " : "", host.toast);
        if (used >= count) {
            printf("the steps ended inside the menu\n");
            return 1;
        }
        if (did_now == AMENU_LEAVE) {
            printf("  the app leaves; %d steps were not used\n", count - used - 1);
            return 0;
        }
        at = used + 1;
    }
    printf("  the steps are done, the Amiga runs\n");
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 2 && strcmp(argv[1], "--keys") == 0) {
        script_shots = argc > 3 ? argv[3] : NULL;
        return replay(argv[2]);
    }
    script_shots = argc > 1 ? argv[1] : NULL;
    for (by = BY_KEYS; by <= BY_MOUSE; by++) {
        every_page();
    }
    volume_keys();
    if (failed) {
        printf("the Amiga's menu: %d FAILED\n", failed);
        return 1;
    }
    printf("the Amiga's menu: every page by keys, by pad and by mouse: ok (%d pictures drawn)\n", script_shows);
    return 0;
}
