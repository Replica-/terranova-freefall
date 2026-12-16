/* autosave.c -- Freefall: the campaign saved by itself after every mission and every cutscene,
 * into slots of the game's own Save / Load list (save01..save09.res), so the game's Load screen
 * offers them like any other saved game.
 *
 * The game thread calls port_autosave at the end of a mission (ffmain.c main_2451D0: the mission
 * torn down, its results in the campaign, as a save between missions holds them) and after each
 * movie between missions (movie.c intro_2DC254: the story's cutscenes, and the briefings').  The
 * same campaign state as the last autosave is not saved again (a briefing's movie after the
 * mission's autosave), so each new step of the campaign is one autosave.
 *
 * The autosaves rotate through AS_KEEP slots taken from the bottom of the list up (9, 8, 7, ...),
 * skipping any slot that holds the player's own saved game: an empty slot first, else the oldest
 * autosave.  Which slots are autosaves, and in what order they were made, is kept in
 * Saves/autosave.ini (and each one's description begins "AUTOSAVE"); a slot the player saves over
 * is the player's again.  Not in custom missions, lockstep, --play or benchmark runs, nor before a
 * campaign is begun or loaded. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>
#include "port.h"

#define AS_KEEP 3                       /* autosaves kept at least */
#define AS_SLOTS 9                      /* the game's Save / Load list */
#define AS_PREFIX "AUTOSAVE"

extern char port_user_dir[1024];
extern int port_lockstep, port_bench;
extern long port_play_mission;
extern long game_35CD9C;                /* custom mission (rescustm.res) */
extern unsigned char game_in_mission;
int port_save_slot_desc(long slot, char *desc, long n);     /* saveload.c */
int port_save_write(long slot, const char *desc);
unsigned long port_save_state_hash(void);

static int campaign_on;                 /* a campaign begun or loaded */
static int have_hash;
static unsigned long last_hash;         /* the state last autosaved (or loaded) */

static void as_file(char *out, size_t n)
{
    SDL_snprintf(out, n, "%s/autosave.ini", port_user_dir);
}

static void as_read(long seq[AS_SLOTS + 1])
{
    char path[1100], line[64];
    FILE *f;
    int s;
    long q;
    memset(seq, 0, sizeof(long) * (AS_SLOTS + 1));
    as_file(path, sizeof path);
    if (!(f = fopen(path, "r")))
        return;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "slot%d=%ld", &s, &q) == 2 && s >= 1 && s <= AS_SLOTS && q > 0)
            seq[s] = q;
    fclose(f);
}

static void as_write(const long seq[AS_SLOTS + 1])
{
    char path[1100];
    FILE *f;
    int s;
    as_file(path, sizeof path);
    if (!(f = fopen(path, "w")))
        return;
    fprintf(f, "; Terra Nova: Freefall - the autosaves' slots (save01..09.res) and their order, newest highest\n");
    for (s = 1; s <= AS_SLOTS; s++)
        if (seq[s])
            fprintf(f, "slot%d=%ld\n", s, seq[s]);
    fclose(f);
}

/* a campaign was begun (loaded: 2, its state already saved) */
void port_autosave_campaign(int how)
{
    campaign_on = 1;
    have_hash = 0;
    if (how == 2) {
        last_hash = port_save_state_hash();
        have_hash = 1;
    }
}

void port_autosave(const char *why)
{
    long seq[AS_SLOTS + 1], newest = 0, best_q = 0;
    int cand[AS_SLOTS], nc = 0, s, i, slot = 0;
    char desc[0x40], name[0x40];
    unsigned long h;

    static int test = -1;               /* FREEFALL_AUTOSAVE_TEST=1: every few seconds of a --play run */
    if (test < 0)
        test = SDL_getenv("FREEFALL_AUTOSAVE_TEST") != NULL;
    if (!test && (!campaign_on || game_in_mission || game_35CD9C || port_lockstep || port_bench || port_play_mission))
        return;
    h = port_save_state_hash();
    if (have_hash && h == last_hash)
        return;
    as_read(seq);
    for (s = 1; s <= AS_SLOTS; s++)
        newest = seq[s] > newest ? seq[s] : newest;
    /* the slots it may use: from the bottom up, empty or its own, AS_KEEP of them */
    for (s = AS_SLOTS; s >= 1 && nc < AS_KEEP; s--) {
        int r = port_save_slot_desc(s, desc, sizeof desc);
        if (r == 0) {
            seq[s] = 0;
            cand[nc++] = s;
        } else if (r == 1 && seq[s] && !SDL_strncasecmp(desc, AS_PREFIX, strlen(AS_PREFIX)))
            cand[nc++] = s;
        else
            seq[s] = 0;                 /* (the player's: saved over an autosave, or never one) */
    }
    for (i = 0; i < nc && !slot; i++)   /* an empty one first */
        if (!seq[cand[i]])
            slot = cand[i];
    if (!slot)                          /* else the oldest autosave */
        for (i = 0; i < nc; i++)
            if (!slot || seq[cand[i]] < best_q) {
                slot = cand[i];
                best_q = seq[cand[i]];
            }
    if (!slot) {
        port_log("Autosave: no slot free (all 9 hold your own saved games)\n");
        return;
    }
    SDL_snprintf(name, sizeof name, "%s %s", AS_PREFIX, why);
    if (!port_save_write(slot, name)) {
        port_log("Autosave: could not write save%02d.res\n", slot);
        return;
    }
    seq[slot] = newest + 1;
    as_write(seq);
    last_hash = h;
    have_hash = 1;
    port_log("Autosave: %s in slot %d (save%02d.res)\n", name, slot, slot);
}

/* game thread, each frame of a --play run: FREEFALL_AUTOSAVE_TEST=1 autosaves every 2 s (the
 * slots' choice and rotation, testing) */
void port_autosave_test_frame(void)
{
    static int test = -1;
    static uint64_t next;
    uint64_t now = SDL_GetTicks();
    if (test < 0)
        test = SDL_getenv("FREEFALL_AUTOSAVE_TEST") != NULL;
    if (!test || now < next)
        return;
    next = now + 2000;
    have_hash = 0;                      /* (the mission's state changes anyway) */
    port_autosave("TEST");
}
