// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See amenu.h.

#include "amenu.h"

#include <stdio.h>
#include <string.h>

const int amenu_new_hd_mb[AMENU_NEW_HDS] = {40, 100, 500};

enum {
    ROW_BACK,
    ROW_DISK,
    ROW_SAVE,
    ROW_LOAD,
    ROW_OPTIONS,
    ROW_OTHER,
    ROW_LEAVE
};
enum {
    OPT_VOLUME,
    OPT_PICTURE,
    OPT_PORT1,
    OPT_DF1,
    OPT_HD,
    OPT_KICK,
    OPT_MACHINE,
    OPT_FD_WRITE,
    OPT_HD_WRITE,
    OPT_COLOURS,
    OPT_DRAW,
    OPT_FIGURES,
    OPT_KEYS,
    OPT_RESTART
};
// How a page under the menu ended
enum {
    GO_ON,   // back to the page above
    CLOSED,  // the power button: back to the Amiga
    DONE     // the Amiga did what was asked: back to it
};

#define MAX_ROWS 16
typedef struct {
    tpk_row_t rows[MAX_ROWS];
    int       ids[MAX_ROWS];
    int       count;
    char      slot[40];
    char      draw[80];
} page_t;

// The longest list: the disks, the CDs or the Kickstarts (64 of each at
// most), or the hard disks with the new ones, and one row before them
#define MAX_LIST 96
static tpk_row_t list_rows[MAX_LIST];
static char      list_made[AMENU_NEW_HDS][40];

static amenu_host_t* shown;           // the host of the menu that shows now
static char          volume_text[8];  // the Volume row's value: the volume keys change it while the page stands
static char          title[64];

static tpk_row_t* add(page_t* p, int id, const char* label) {
    tpk_row_t* row = &p->rows[p->count];
    memset(row, 0, sizeof(*row));
    row->label         = label;
    p->ids[p->count++] = id;
    return row;
}

static tpk_row_t* add_value(page_t* p, int id, const char* label, const char* value, const char* help) {
    tpk_row_t* row = add(p, id, label);
    row->value     = value;
    row->change    = true;
    row->help      = help;
    return row;
}

// A row whose value is a name: Enter opens a list
static tpk_row_t* add_name(page_t* p, int id, const char* label, const char* name, const char* none, const char* help) {
    tpk_row_t* row = add(p, id, label);
    row->value     = name != NULL ? name : none;
    row->quiet     = name == NULL;
    row->help      = help;
    return row;
}

static const char* name_of(const char* const* names, int count, int i) {
    return names != NULL && i >= 0 && i < count ? names[i] : NULL;
}

// The top bar: what is in the Amiga, without the ending of its file
static const char* title_of(const amenu_host_t* h) {
    const char* name = h->cd_machine ? name_of(h->cds, h->cd_count, h->cd) : name_of(h->disks, h->disk_count, h->df[0]);
    if (name == NULL) {
        name = name_of(h->hds, h->hd_count, h->hd);
    }
    if (name == NULL) {
        return "Amiga";
    }
    snprintf(title, sizeof(title), "%s", name);
    char* dot = strrchr(title, '.');
    if (dot != NULL && dot != title) {
        *dot = '\0';
    }
    return title;
}

// The Amiga was asked something. True: it is done. False: the page that
// comes next says why not.
static bool done(const char* why) {
    if (why != NULL) {
        tpk_menu_note(why, true);
        return false;
    }
    tpk_menu_note(NULL, false);
    return true;
}

// ---- Lists of names ---------------------------------------------------------

// A list: `first` (NULL: no such row), then the names. `in` is the one in
// use now (-1: the first row) and says so. The list opens at *choice.
// Returns GO_ON or CLOSED, or DONE with the chosen name in *choice (-1: the
// first row).
static const char* list_head;  // the list that was chosen from last, for working()
static int         list_count, list_at;

static int name_list(const char* head, const char* first, const char* const* names, int count, int in,
                     const char* in_text, int* choice) {
    const int before = first != NULL ? 1 : 0;
    if (count > MAX_LIST - before) {
        count = MAX_LIST - before;
    }
    memset(list_rows, 0, sizeof(list_rows));
    if (first != NULL) {
        list_rows[0].label = first;
    }
    for (int i = 0; i < count; i++) {
        list_rows[before + i].label = names[i];
    }
    int row = *choice + before;
    if (row < 0 || row >= before + count) {
        row = 0;
    }
    // (not on "No disk": "No disk, in the drive" says the wrong thing. The
    // list opens on the row as it is now.)
    if (in >= 0 && in < count) {
        list_rows[in + before].value = in_text;
    }
    for (;;) {
        const tpk_did_t did = tpk_menu_list(head, list_rows, before + count, &row);
        if (did == TPK_CLOSE) return CLOSED;
        if (did == TPK_BACK) return GO_ON;
        if (did == TPK_CHOOSE) {
            *choice    = row - before;
            list_head  = head;
            list_count = before + count;
            list_at    = row;
            return DONE;
        }
    }
}

// The Amiga's work takes seconds (a new hard disk of 500 MB: much longer).
// Say what goes on, on the list that the player chose from: the question's
// page went with its answer.
static void working(const char* note) {
    tpk_menu_note(note, false);
    tpk_menu_list_show(list_head, list_rows, list_count, list_at);
}

// A disk for a drive, from the list. "No disk" takes the disk out.
static int disk_list(amenu_host_t* h, int drive) {
    int       choice = h->df[drive];
    const int went   = name_list(drive == 0 ? "Disk" : "Second drive", "No disk", h->disks, h->disk_count, h->df[drive],
                                 "in the drive", &choice);
    if (went != DONE) {
        return went;
    }
    if (choice == h->df[drive]) {
        return DONE;  // it is in already: play on
    }
    return done(h->disk(drive, choice)) ? DONE : GO_ON;
}

static int cd_list(amenu_host_t* h) {
    int       choice = h->cd;
    const int went   = name_list("CD", "No CD", h->cds, h->cd_count, h->cd, "in the drive", &choice);
    if (went != DONE) {
        return went;
    }
    if (choice == h->cd) {
        return DONE;
    }
    return done(h->cd_in(choice)) ? DONE : GO_ON;
}

// Left or Right on the Disk row: the next disk goes in, and the menu stays
static void next_disk(amenu_host_t* h, int step) {
    if (h->disk_count <= 0) {
        return;
    }
    const int index =
        h->df[0] < 0 ? (step > 0 ? 0 : h->disk_count - 1) : (h->df[0] + step + h->disk_count) % h->disk_count;
    done(h->disk(0, index));
}

// Other game: a disk into DF0:, or a CD into its drive, and the Amiga
// starts again
static int other_game(amenu_host_t* h) {
    int choice = h->cd_machine ? h->cd : h->df[0];
    for (;;) {
        const int went =
            h->cd_machine ? name_list("Other game", NULL, h->cds, h->cd_count, h->cd, "in the drive", &choice)
                          : name_list("Other game", NULL, h->disks, h->disk_count, h->df[0], "in the drive", &choice);
        if (went != DONE) {
            return went;
        }
        // The Amiga starts again: ask, as Restart does. (The list opens on
        // the game that runs: Enter twice must not throw it away.)
        static char text[200];
        snprintf(text, sizeof(text), "%s\n\nThe Amiga starts again with this %s.\nWhat it was doing is lost.",
                 h->cd_machine ? h->cds[choice] : h->disks[choice], h->cd_machine ? "CD in the drive" : "disk in DF0:");
        const tpk_did_t answer = tpk_menu_ask("Other game", "Start this game?", text, "Start");
        if (answer == TPK_CLOSE) return CLOSED;
        if (answer == TPK_CHOOSE) {
            working("Starting the Amiga again");
            return done(h->other(choice)) ? DONE : GO_ON;
        }
    }
}

#define RESTARTS "The Amiga restarts: what it was doing is lost.\nThe disks stay in the drives."

// A question before the Amiga restarts. GO_ON: no. DONE: yes. CLOSED.
static int ask_restart(const char* head, const char* question, const char* name, const char* more) {
    static char text[400];
    snprintf(text, sizeof(text), "%s\n\n" RESTARTS "%s%s", name, more[0] ? "\n\n" : "", more);
    const tpk_did_t answer = tpk_menu_ask(head, question, text, "Restart");
    return answer == TPK_CHOOSE ? DONE : answer == TPK_CLOSE ? CLOSED : GO_ON;
}

static int kick_list(amenu_host_t* h) {
    int choice = h->kick;
    for (;;) {
        const int went = name_list("Kickstart", NULL, h->kicks, h->kick_count, h->kick, "in use", &choice);
        if (went != DONE || choice == h->kick) {
            return went == DONE ? GO_ON : went;
        }
        const int answer = ask_restart("Kickstart", "Start the Amiga with this Kickstart?", h->kicks[choice], "");
        if (answer == CLOSED) return CLOSED;
        if (answer == DONE) {
            working("Starting the Amiga again");
            return done(h->restart(choice, h->memory)) ? DONE : GO_ON;
        }
    }
}

static int machine_list(amenu_host_t* h) {
    int choice = h->memory;
    for (;;) {
        const int went = name_list("Machine", NULL, h->memories, h->memory_count, h->memory, "in use", &choice);
        if (went != DONE || choice == h->memory) {
            return went == DONE ? GO_ON : went;
        }
        const int answer = ask_restart("Machine", "Start the Amiga as this machine?", h->memories[choice], "");
        if (answer == CLOSED) return CLOSED;
        if (answer == DONE) {
            working("Starting the Amiga again");
            return done(h->restart(h->kick, choice)) ? DONE : GO_ON;
        }
    }
}

static int hd_list(amenu_host_t* h) {
    // "No hard disk", the images on the card, then the new ones
    static const char* names[MAX_LIST];
    int                count = 0;
    for (int i = 0; i < h->hd_count && count < MAX_LIST - 1 - AMENU_NEW_HDS; i++) {
        names[count++] = h->hds[i];
    }
    const int images = count;
    for (int i = 0; i < AMENU_NEW_HDS; i++) {
        snprintf(list_made[i], sizeof(list_made[i]), "New blank hard disk of %d MB", amenu_new_hd_mb[i]);
        names[count++] = list_made[i];
    }
    int choice = h->hd;
    for (;;) {
        const int went = name_list("Hard disk", "No hard disk", names, count, h->hd, "in use", &choice);
        if (went != DONE || choice == h->hd) {
            return went == DONE ? GO_ON : went;
        }
        const bool made   = choice >= images;
        const int  answer = ask_restart(
            "Hard disk",
            choice < 0 ? "Start the Amiga without a hard disk?"
            : made     ? "Make this hard disk and start the Amiga with it?"
                       : "Start the Amiga with this hard disk?",
            choice < 0 ? "No hard disk" : names[choice],
            choice < 0 ? ""
            : made     ? "The Amiga writes to a hard disk image at once, as to a real disk:\nkeep a copy of it. No "
                         "save states while it is in.\nIn Workbench, format the new disk (DH0:) before you use it."
                       : "The Amiga writes to a hard disk image at once, as to a real disk:\nkeep a copy of it. No "
                         "save states while it is in.");
        if (answer == CLOSED) return CLOSED;
        if (answer == DONE) {
            working(made ? "Making the hard disk: this can take a while" : "Starting the Amiga again");
            const char* why = made ? h->hard_disk(-1, amenu_new_hd_mb[choice - images]) : h->hard_disk(choice, 0);
            return done(why) ? DONE : GO_ON;
        }
    }
}

// ---- Options ----------------------------------------------------------------

static void change_volume(amenu_host_t* h, int step) {
    int volume = h->volume + 5 * step;
    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;
    if (volume != h->volume) {
        h->volume = volume;
        h->set(AMENU_SET_VOLUME);
    }
    snprintf(volume_text, sizeof(volume_text), "%d", h->volume);
}

void amenu_volume_key(int step) {
    if (shown != NULL) {
        change_volume(shown, step);
    }
}

static const char* every(int draw) {
    return draw == 4 ? "every 4th frame" : draw == 2 ? "every 2nd frame" : "every frame";
}

static void options_page(amenu_host_t* h, page_t* p) {
    p->count = 0;
    snprintf(volume_text, sizeof(volume_text), "%d", h->volume);
    add_value(p, OPT_VOLUME, "Volume", volume_text, NULL);
    const char* view = name_of(h->views, h->view_count, h->view);
    add_value(p, OPT_PICTURE, "Picture", view != NULL ? view : "-", NULL);
    add_value(p, OPT_PORT1, "Port 1", h->port1_joy ? "joystick" : "mouse",
              h->port1_joy ? "The arrow keys and left space are a joystick in port 1"
                           : "Joystick: for two players, or a game that reads port 1");
    if (!h->cd_machine && h->disk_count > 0) {
        add_name(p, OPT_DF1, "Second drive", name_of(h->disks, h->disk_count, h->df[1]), "(empty)", NULL);
    }
    add_name(p, OPT_HD, "Hard disk", name_of(h->hds, h->hd_count, h->hd), "(none)",
             h->hd >= 0 ? "Written at once: keep a copy. No save states while it is in" : NULL);
    add_name(p, OPT_KICK, "Kickstart", name_of(h->kicks, h->kick_count, h->kick), "-", NULL);
    add_name(p, OPT_MACHINE, "Machine", name_of(h->memories, h->memory_count, h->memory), "-", NULL);
    add_value(p, OPT_FD_WRITE, "Disk writes", h->fd_write ? "on" : "off",
              h->fd_write ? "The Amiga writes to the disk images: keep a copy"
                          : "Off: the disk images are write protected")
        ->quiet = !h->fd_write;
    add_value(p, OPT_HD_WRITE, "Hard disk writes", h->hd_write ? "on" : "off",
              h->hd_write ? "The Amiga writes to the hard disk image: keep a copy"
                          : "Off: the hard disk is write protected")
        ->quiet = !h->hd_write;
    add_value(p, OPT_COLOURS, "Colours", h->crt ? "monitor" : "direct",
              h->crt ? "Monitor: darker middle steps, as on a PAL screen" : NULL);
    if (h->draw == 0) {
        snprintf(p->draw, sizeof(p->draw), "Auto: fewer pictures when the Amiga is slow. Now %s",
                 every(h->draw_now));
    }
    add_value(p, OPT_DRAW, "Draw rate", h->draw == 0 ? "auto" : every(h->draw), h->draw == 0 ? p->draw : NULL);
    add_value(p, OPT_FIGURES, "Speed figures", h->figures ? "on" : "off", NULL)->quiet = !h->figures;
    add(p, OPT_KEYS, "Keys");
    add(p, OPT_RESTART, "Restart");
}

// A value was changed: the Amiga takes it, or the page says why not
static void set(amenu_host_t* h, amenu_set_t what) {
    done(h->set(what));
}

static int options(amenu_host_t* h, int* row) {
    for (;;) {
        page_t p;
        options_page(h, &p);
        const tpk_did_t did = tpk_menu_list("Options", p.rows, p.count, row);
        if (did == TPK_CLOSE) return CLOSED;
        if (did == TPK_BACK) return GO_ON;
        // Enter on a value is the next one
        const int step = did == TPK_LEFT ? -1 : 1;
        int       went = GO_ON;
        switch (p.ids[*row]) {
            case OPT_VOLUME:
                change_volume(h, step);
                break;
            case OPT_PICTURE:
                if (h->view_count > 0) {
                    h->view = (h->view + h->view_count + step) % h->view_count;
                    set(h, AMENU_SET_VIEW);
                }
                break;
            case OPT_PORT1:
                h->port1_joy = !h->port1_joy;
                set(h, AMENU_SET_PORT1);
                break;
            case OPT_DF1:
                went = disk_list(h, 1);
                break;
            case OPT_HD:
                went = hd_list(h);
                break;
            case OPT_KICK:
                went = kick_list(h);
                break;
            case OPT_MACHINE:
                went = machine_list(h);
                break;
            case OPT_FD_WRITE:
                h->fd_write = !h->fd_write;
                set(h, AMENU_SET_FD_WRITE);
                break;
            case OPT_HD_WRITE:
                h->hd_write = !h->hd_write;
                set(h, AMENU_SET_HD_WRITE);
                break;
            case OPT_COLOURS:
                h->crt = !h->crt;
                set(h, AMENU_SET_COLOURS);
                break;
            case OPT_DRAW: {
                // auto, every frame, every 2nd, every 4th, and round
                static const int order[4] = {0, 1, 2, 4};
                int              i        = 0;
                while (i < 3 && order[i] != h->draw) {
                    i++;
                }
                h->draw = order[(i + 4 + step) % 4];
                set(h, AMENU_SET_DRAW);
                break;
            }
            case OPT_FIGURES:
                h->figures = !h->figures;
                set(h, AMENU_SET_FIGURES);
                break;
            case OPT_KEYS:
                if (tpk_menu_keys() == TPK_CLOSE) return CLOSED;
                break;
            case OPT_RESTART: {
                const tpk_did_t answer =
                    tpk_menu_ask(title_of(h), "Restart the Amiga?",
                                 "It starts again, as after its power switch.\nWhat it did not save to a disk is lost."
                                 " The disks stay in the drives.",
                                 "Restart");
                if (answer == TPK_CLOSE) return CLOSED;
                if (answer == TPK_CHOOSE && done(h->reset())) return DONE;
                break;
            }
            default:
                break;
        }
        if (went != GO_ON) {
            return went;
        }
    }
}

// ---- The menu ---------------------------------------------------------------

static void menu_page(amenu_host_t* h, page_t* p) {
    p->count = 0;
    add(p, ROW_BACK, "Back to the game");
    if (h->cd_machine) {
        if (h->cd_count > 0) {
            add_name(p, ROW_DISK, "CD", name_of(h->cds, h->cd_count, h->cd), "(none)", NULL);
        }
    } else if (h->disk_count > 0) {
        tpk_row_t* row = add_name(p, ROW_DISK, "Disk", name_of(h->disks, h->disk_count, h->df[0]), "(empty)",
                                  h->disk_count > 1 ? "Left, Right: the next disk goes in. Enter: all disks" : NULL);
        row->change    = h->disk_count > 1;
    }
    if (h->hd < 0) {
        // (with a hard disk in there are no save states: the image changes as the Amiga runs)
        char       when[24];
        const bool used = h->slot_text(h->slot, when, sizeof(when));
        snprintf(p->slot, sizeof(p->slot), "%d   %s", h->slot + 1, used ? when : "empty");
        add_value(p, ROW_SAVE, "Save", p->slot, NULL)->quiet = !used;
        add_value(p, ROW_LOAD, "Load", p->slot, NULL)->quiet = !used;
    }
    add(p, ROW_OPTIONS, "Options");
    if (h->cd_machine ? h->cd_count > 0 : h->disk_count > 0) {
        add(p, ROW_OTHER, "Other game");
    }
    add(p, ROW_LEAVE, "Leave");
}

// Save or Load was chosen. True: it is done, and the menu closes.
static bool save_or_load(amenu_host_t* h, const page_t* p, int row, bool save) {
    static char note[48];
    const int   slot = h->slot;
    char        when[24];
    if (!save && !h->slot_text(slot, when, sizeof(when))) {
        snprintf(note, sizeof(note), "Slot %d is empty", slot + 1);
        tpk_menu_note(note, false);
        return false;
    }
    // The card takes seconds for a whole Amiga: say so on the page that stands
    snprintf(note, sizeof(note), save ? "Saving in slot %d" : "Loading slot %d", slot + 1);
    tpk_menu_note(note, false);
    tpk_menu_list_show(title_of(h), p->rows, p->count, row);
    return done(save ? h->save(slot) : h->load(slot));
}

amenu_did_t amenu_run(amenu_host_t* h) {
    int         row = 0, option_row = 0;
    amenu_did_t result = AMENU_BACK;
    h->toast[0]        = '\0';
    shown              = h;
    for (;;) {
        page_t p;
        menu_page(h, &p);
        if (row >= p.count) {
            row = p.count - 1;  // (Save and Load went away with a hard disk)
        }
        const tpk_did_t did = tpk_menu_list(title_of(h), p.rows, p.count, &row);
        if (did == TPK_CLOSE || did == TPK_BACK) {
            break;
        }
        const int id   = p.ids[row];
        int       went = GO_ON;
        if (id == ROW_SAVE || id == ROW_LOAD) {
            if (did == TPK_CHOOSE) {
                if (save_or_load(h, &p, row, id == ROW_SAVE)) break;
            } else {
                h->slot = (h->slot + AMENU_SLOTS + (did == TPK_LEFT ? -1 : 1)) % AMENU_SLOTS;
            }
            continue;
        }
        if (id == ROW_DISK && did != TPK_CHOOSE) {
            next_disk(h, did == TPK_LEFT ? -1 : 1);
            continue;
        }
        if (did != TPK_CHOOSE) {
            continue;
        }
        if (id == ROW_BACK) {
            break;
        }
        if (id == ROW_LEAVE) {
            result = AMENU_LEAVE;
            break;
        }
        if (id == ROW_DISK) {
            went = h->cd_machine ? cd_list(h) : disk_list(h, 0);
        } else if (id == ROW_OPTIONS) {
            went = options(h, &option_row);
        } else if (id == ROW_OTHER) {
            went = other_game(h);
        }
        if (went != GO_ON) {
            break;
        }
    }
    shown = NULL;
    return result;
}

// ---- The keys ---------------------------------------------------------------

// (twelve rows: all of them show at once; a column takes about 20, 27 and 29 letters)
static const tpk_key_row_t keys[] = {
    {"Joystick", "Arrow keys", "D-pad or left stick"},
    {"Fire", "Left space", "Any of the first four buttons"},
    {"Mouse", "A USB mouse", "Right stick"},
    {"Mouse buttons", "Logo+left or middle space", "Press the right or left stick"},
    {"Menu", "Power, Logo+M, wheel click", "Home, or Select with Start"},
    {"Next disk", "Logo+N", "In the menu"},
    {"Picture, draw rate", "Logo+V, Logo+D", "In Options"},
    {"Figures, restart", "Logo+F, Logo+R", "In Options"},
    {"Volume", "Volume keys", "In Options"},
    {"F7 to F10", "Logo+F1 to F4", ""},
    {"Help, Del", "Logo+Tab, Logo+Backspace", ""},
    {"Amiga keys", "Logo+left Alt, right Alt", ""},
};

void amenu_keys(const tpk_key_row_t** rows, int* count) {
    *rows  = keys;
    *count = (int)(sizeof(keys) / sizeof(keys[0]));
}
