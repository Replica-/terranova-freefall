/* playtest.c -- Freefall: --play test[,MAP] (main.c): a battle for testing, straight in.
 *
 * The game's Random Scenario Builder (src/game/shell/rescustm.c) is set up as its screen would
 * be, without the screen: its file (rescustm.res) opened, its unit lists and its defaults loaded
 * (rsb_2D0340, rsb_2CEF9C), then every one of its five unit slots at its most (6 each: the
 * defaults' soldiers, vehicles and aircraft), the map MAP (0..14, the builder's list; 3 by
 * default: trees, buildings and roads; 0, an arena, is a firefight within seconds) and the
 * scenario flag set, as the main menu's script does for a custom mission.
 * lockstep.c then starts the scenario's mission (0x2A, 0x2C or 0x2B by the builder's side) the
 * way --play starts any mission, and MissionSetup places the units (rsb_2D0F90, ffmain.c).
 * --play calm[,MAP] (port_play_calm): a quiet one instead, for looking at things: three enemies, one
 * of each kind (a squad, a vehicle and an aircraft, each the last of its builder list, not the
 * defaults' types), the other two slots empty, on map MAP (11 by default, main.c: a pale rocky
 * world under a green sky, a lake, alien plants; 7 is a red desert with a base). */
#include "g10_c.h"
#include "port.h"

long port_play_test = -1;               /* the map, -1: not a test battle */
int port_play_calm;                     /* --play calm: a quiet one */

/* the game's thread, the first frame (the shell running): the mission to start */
long port_play_test_setup(void)
{
    long i, n = 0;
    rsb_resfile = ResOpenResFile("rescustm.res", 0, 0);
    rsb_2D0340();                       /* the unit lists */
    rsb_2CEF9C();                       /* the builder's defaults (and its weapon grid) */
    rescustm_idx = (uchar)(port_play_test >= 0 && port_play_test < 0xF ? port_play_test : 3);
    if (port_play_calm) {               /* a squad, a vehicle and an aircraft: their lists' last */
        static const uchar *const lists[3] = { rsb_list1, rsb_list2, rsb_list3 };
        uchar len[3];
        len[0] = rsb_n1;
        len[1] = rsb_n2;
        len[2] = rsb_n3;
        for (i = 0; i < 5; i++) {
            RsbSlot *s = &rsb_slots[i];
            if (i < 3 && len[i] > 0) {
                s->cls = (uchar)(i + 1);
                s->idx = (uchar)((i > 0 ? rsb_n1 : 0) + (i > 1 ? rsb_n2 : 0) + len[i] - 1);
                s->type = lists[i][len[i] - 1];
                s->count = 1;
            } else
                s->count = 0;
            n += s->count;
        }
    } else
        for (i = 0; i < 5; i++) {
            if (rsb_slots[i].cls >= 1 && rsb_slots[i].cls <= 3)
                rsb_slots[i].count = 6;
            n += rsb_slots[i].count;
        }
    ResLock(0x960);                     /* the map's regions, where the units go (rsb_2D02A8) */
    rsb_nregions = ((uchar *)RefGet(0x9600000))[rescustm_idx];
    ResUnlock(0x960);
    ResCloseFile(rsb_resfile);
    game_35CD9C = 1;                    /* a custom mission: MissionSetup places the units */
    port_log("--play %s: map %d, %ld units in 5 groups (types %d %d %d %d %d), %d regions\n", port_play_calm ? "calm" : "test",
             rescustm_idx, n, rsb_slots[0].type, rsb_slots[1].type, rsb_slots[2].type, rsb_slots[3].type, rsb_slots[4].type,
             rsb_nregions);
    return rsb_side & 1 ? 0x2A : rsb_side & 2 ? 0x2C : 0x2B;
}
