// Our settings in Liberty City Stories' own pause menu (the user's wish, 2026-11-17: the F2 menu off, what matters in
// play in the game's menu, the rest in the launcher): rows added to its screen table - Display: Aspect ratio (in the
// place of the PS2's Widescreen row, which the port keeps off), Widescreen HUD and Frame rate cap; Audio: Master volume.
// Their texts come from the game's text lookup (CText::Get, hooked for our keys), left / right / Cross on them change
// the setting instead of reaching the game. docs/LCS.md "Our settings in the pause menu". LCS_MENU_ROWS=0: the
// game's menu as it was.
#pragma once

#include <cstdint>

class PS2Runtime;

namespace lcs::options
{
    void install(PS2Runtime &runtime);
    void onFrameKick(uint8_t *rdram);                     // game thread: the rows in the table (written once, kept)
    void filterPad(uint16_t &buttons, float &lx, float &ly); // game thread, at each pad read (lcs_frontend's delegate)
    void onHostFrame();                                   // main thread: the changes asked for, applied

    // The page the menu shows, as its screen table has it (lcs_frontend's mouse; game thread): the screen (+0x588 of
    // the menu's manager), the selected row (+0x58C) and the 15 rows - action (0, 1: a label the selection skips), x / y
    // in the PSP's 480 x 272 units, alignment. False outside a page, or before the menu's input first ran.
    struct MenuRow
    {
        uint16_t action, x, y, align;
    };
    bool menuPage(int &screen, int &selected, MenuRow (&rows)[15]);
    void selectMenuRow(int row); // game thread: the menu's selection to `row`
    // A screen of the save menu (a save point, or the trainer's Save game): its title is FET_SG / FET_SAV in the table.
    // These are drawn on their own - no tab bar, the page left at 1 (Map) - with rows at 50.7 + y * 4/3 of the 640 x 448
    // picture instead of the tabbed pages' 8 + y * 5/3 (docs/LCS.md "The pause menu with the mouse").
    bool saveMenuScreen(int screen);
}
