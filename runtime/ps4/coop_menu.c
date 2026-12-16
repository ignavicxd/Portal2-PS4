// Fork PS4, offline menus: the main menu's "Co-op" button starts split-screen co-op
// directly (tools/lift.py NATIVE_OVERRIDES, client.so 0xcc5390).
//
// client.so (Steam Linux build), BaseModUI:
//   0xcc5390  MainMenu vtable slot 0x49c, called by MainMenu::OnCommand("CoopPlay"): opens
//             the CoopMode dialog ("Standard" / "Challenge"). "Standard" then searches
//             Steam friends (online), which never ends with our offline Steam stub.
//   0xc7e660  CoopMode::OnKeyCodePressed(this, code): for code 0x74 (button 2 of a
//             joystick, 0x72 + 32 * n + 2) it sets sc_coop 1 (and sc_mouse_coop 1 with a
//             single joystick) and runs "ss_map mp_coop_lobby_3": the PC game's split-screen
//             start (the co-op hub with two players). It does not read `this` on that path.
// The override calls that path instead of opening the dialog. P2_NATIVE_COOP_SPLITSCREEN=0
// restores the original dialog.
#include "rt.h"
#include "modules.h"   // rt_invoke
#include <stdio.h>

#define MAIN_MENU_OPEN_COOP 0xcc5390u
#define COOP_MODE_KEY_PRESSED 0xc7e660u
#define KEY_JOYSTICK_BUTTON_2 0x74u

int rt_native_coop_splitscreen(CPU *c, uint32_t entry);
int rt_native_coop_splitscreen(CPU *c, uint32_t entry) {
    uint32_t self = R32(c->esp + 4);
    uint32_t args[2] = { self, KEY_JOYSTICK_BUTTON_2 };
    fprintf(stderr, "[menu] PS4: Co-op -> split screen (sc_coop 1; ss_map mp_coop_lobby_3)\n");
    rt_invoke(c, entry - MAIN_MENU_OPEN_COOP + COOP_MODE_KEY_PRESSED, args, 2);
    rt_return(c);
    return 1;
}
