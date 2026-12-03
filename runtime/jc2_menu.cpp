// The port's own options in the game's Options page, drawn in the game's look (its button and panel pictures, its fonts
// and cursor: runtime/jc2_ui.h), no overlay window.
//
// The Options page (Settings, Sound, Adjust TV, Initialize) is the game's object `page` updated each frame by
// 0x48B830(task, page): page +0 its sub-page (0 the list; 1.. Settings and the others), +0x24 the list's cursor, +0x28
// the list widget (0x2BAE50 reads the pad and moves the cursor). Its four buttons are prebuilt layout elements (no spare
// one to add), so the port's entries are drawn under them as the game draws a button: a style 2 box fill, picture 0x631's
// frame, the label in font 1 (colour 3, 7 when selected), the cursor picture 0x632 part 0 at the selected one. With the
// list's cursor on Initialize, Down moves into the port's entries (Video, Cheats, Quit Game): the port then has the pad
// (the game reads an idle one) until Up from Video or Triangle / Circle gives it back, and the game's own highlight on
// Initialize and its description are hidden while the port's are drawn. Video and Cheats open a panel of settings
// (Up/Down, Left/Right or Cross to change, Triangle / Circle back); Quit Game asks first.
#include "jc2_menu.h"
#include "jc2_ui.h"
#include "bozo/libs/pad.h"
#include "bozo/port.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace jc2
{
    bool winBattles();
    void requestWinBattles(bool on);
    bool exitsOpen();
    void requestStory(int kind, int value, bool set);
    bool widescreenSetting();
    void setWidescreen(bool on);

    namespace
    {
        MenuHost g_host;

        // ---- The pad: the game's input source wrapped; while the port's menu has the pad, the game reads it idle ----
        class MenuPad final : public bozo::libs::PadInput
        {
        public:
            bozo::libs::PadInput *inner = nullptr;
            uint16_t raw = 0;    // player 1's buttons at the last read
            bool blocked = false; // the game reads an idle pad
            // The game's cursor on Initialize, the list in place: a Down newly pressed is the port's (taken here, before
            // the game reads it: its list would wrap to Settings).
            bool armed = false, entered = false;
            uint16_t last = 0; // player 1's buttons at the read before
            void read(uint32_t frame, int player, bozo::libs::PadInputState &out) override
            {
                if (inner)
                    inner->read(frame, player, out);
                else
                    out = bozo::libs::PadInputState{};
                if (player == 0)
                {
                    raw = out.buttons;
                    if (armed && !blocked && (raw & bozo::libs::kPadDown) && !(last & bozo::libs::kPadDown))
                        blocked = true, entered = true;
                    last = raw;
                }
                if (blocked)
                {
                    const bool connected = out.connected;
                    out = bozo::libs::PadInputState{};
                    out.connected = connected;
                }
            }
            void rumble(int player, bool small, uint8_t large) override
            {
                if (inner)
                    inner->rumble(player, small, large);
            }
        };
        MenuPad g_pad;

        using namespace bozo::libs;
        constexpr uint16_t kConfirm = kPadCross, kBack = kPadTriangle | kPadCircle;

        enum class Focus
        {
            Game,  // the game's list has the pad
            List,  // the port's entries
            Video, // the port's pages
            Cheats,
            Quit,
        };
        Focus g_focus = Focus::Game;
        int g_entry = 0, g_row = 0;
        uint16_t g_previous = 0;
        bool g_release = false; // the pad goes back to the game once every button is up

        // What the game drew last frame (the filter): the list visible, Initialize's label (its slide), the cursor.
        bool g_seen = false, g_visible = false;
        int32_t g_initX = 136, g_initY = 174, g_seenX = 136, g_seenY = 174;
        uint32_t g_cursorPalette = 1, g_seenPalette = 1;

        const char *const kEntries[3] = {"Video", "Cheats", "Quit Game"};
        const char *const kEntryHelp[3][2] = {
            {"Picture: widescreen,", "resolution, filters."},
            {"Debug cheats: win", "battles, open exits."},
            {"Quit the game and", "close the window."},
        };

        std::vector<MenuChoice> videoRows()
        {
            if (g_host.video)
                return g_host.video();
            return {{"Widescreen", {"Off", "On"}, widescreenSetting() ? 1 : 0}};
        }
        void setVideo(int row, int value)
        {
            if (g_host.setVideo)
                g_host.setVideo(row, value);
            else if (row == 0)
                setWidescreen(value == 1);
        }
        std::vector<MenuChoice> cheatRows()
        {
            return {{"Win battles", {"Off", "On"}, winBattles() ? 1 : 0},
                    {"Forest exits", {"Normal", "Open"}, exitsOpen() ? 1 : 0},
                    {"Warp to exit", {"Go"}, 0}};
        }
        void setCheat(int row, int value)
        {
            if (row == 0)
                requestWinBattles(value == 1);
            else if (row == 1)
                requestStory(5, 0, value == 1); // the forest exits kept open
            else if (row == 2)
                requestStory(7, 0, true); // beside the forest level's exit
        }

        // ---- The game's draws while the port has the pad: its Initialize unlit, its cursor and description hidden ----
        bool onText(ui::Text &t)
        {
            if (t.slot == 1 && t.str == "Initialize")
            {
                g_seen = true;
                g_seenX = t.x, g_seenY = t.y;
                if (g_focus != Focus::Game)
                    t.colour = 3;
                return true;
            }
            // The description panel's two lines (240, 16, 320 x 80; text at x 256, y 32 and 56).
            if (g_focus != Focus::Game && g_visible && t.slot == 0 && t.x == 256 && (t.y == 32 || t.y == 56))
                return false;
            return true;
        }
        bool onPicture(ui::Picture &p)
        {
            if (p.id == 0x632 && p.part == 0 && (p.colour & 0xFFu) != 0 && g_visible)
            {
                g_seenPalette = p.palette;
                if (g_focus != Focus::Game)
                    p.colour &= ~0xFFu;
            }
            return true;
        }
        bool onBox(ui::Box &b)
        {
            // Initialize's button, lit while selected: drawn as the others while the port's entry is.
            if (g_focus != Focus::Game && g_visible && b.style == 2 && b.w == 176 && b.h == 48 && b.y == g_initY - 14)
            {
                b.colours[0] = b.colours[2] = 0x42345B80u;
                b.colours[1] = b.colours[3] = 0x130E1A80u;
            }
            return true;
        }

        // ---- Drawing ----
        void button(int32_t x, int32_t y, const char *label, bool selected)
        {
            ui::panel(x, y, 176, 48, selected);
            ui::Text t;
            t.slot = 1, t.x = x + 88, t.y = y + 14, t.align = 2, t.colour = selected ? 7 : 3, t.str = label;
            ui::text(t);
        }
        void cursor(int32_t x, int32_t y)
        {
            ui::Picture c;
            c.id = 0x632, c.part = 0, c.x = x, c.y = y, c.palette = g_cursorPalette;
            ui::picture(c);
        }
        void line(int32_t x, int32_t y, const std::string &s, uint32_t colour = 3, uint32_t align = 0)
        {
            ui::Text t;
            t.slot = 0, t.x = x, t.y = y, t.str = s, t.colour = colour, t.align = align;
            ui::text(t);
        }
        void description(const char *first, const char *second)
        {
            line(256, 32, first);
            line(256, 56, second);
        }

        constexpr int32_t kPanelX = 288, kPanelY = 112, kPanelW = 304, kRowH = 28;
        void choicesPanel(const std::vector<MenuChoice> &rows, int selectedRow)
        {
            const int32_t h = 40 + kRowH * int32_t(rows.size());
            ui::panel(kPanelX, kPanelY, kPanelW, h);
            for (size_t r = 0; r < rows.size(); ++r)
            {
                const int32_t y = kPanelY + 20 + kRowH * int32_t(r);
                const bool selected = int(r) == selectedRow;
                line(kPanelX + 44, y, rows[r].name, selected ? 7 : 3);
                const MenuChoice &c = rows[r];
                if (c.current >= 0 && c.current < int(c.values.size()))
                    line(kPanelX + kPanelW - 20, y, c.values[size_t(c.current)], selected ? 7 : 3, 1);
                if (selected)
                    cursor(kPanelX - 48, y - 6); // its tip over the panel's edge, as on the game's buttons
            }
        }

        void draw(const uint8_t *ram, uint32_t page)
        {
            (void)ram;
            (void)page;
            const int32_t dx = g_initX - 136;
            const int32_t top = g_initY - 14;
            for (int k = 0; k < 3; ++k)
            {
                const int32_t y = top + 48 * (k + 1);
                const bool selected = g_focus != Focus::Game && g_entry == k;
                button(48 + dx, y, kEntries[k], selected);
                if (selected && g_focus == Focus::List)
                    cursor(dx, y + 8);
            }
            switch (g_focus)
            {
            case Focus::Game:
                break;
            case Focus::List:
                description(kEntryHelp[g_entry][0], kEntryHelp[g_entry][1]);
                break;
            case Focus::Video:
                description("Up/Down: choose,", "Left/Right: change.");
                choicesPanel(videoRows(), g_row);
                break;
            case Focus::Cheats:
                description("Cheats for testing:", "Cross: change or go.");
                choicesPanel(cheatRows(), g_row);
                break;
            case Focus::Quit:
                description("Quit the game?", "Unsaved progress ends.");
                choicesPanel({{"Quit the game", {"No", "Yes"}, g_row == 1 ? 1 : 0}}, 0);
                break;
            }
        }

        // ---- Input ----
        void clearGamePad(uint8_t *ram)
        {
            // The game's pad records (*0x6C4898, *0x6C489C: +0 held, +8 newly pressed...): what it read this frame,
            // before its list sees it.
            for (uint32_t slot = 0; slot < 2; ++slot)
            {
                uint32_t record;
                std::memcpy(&record, ram + 0x6C4898u + 4 * slot, 4);
                if (record >= 0x100000u && record + 0x40u < 0x2000000u)
                    std::memset(ram + record, 0, 0x40);
            }
        }

        void step(uint8_t *ram, uint32_t page)
        {
            const uint16_t raw = g_pad.raw, pressed = uint16_t(raw & ~g_previous);
            g_previous = raw;
            int32_t sub, cursorIndex;
            std::memcpy(&sub, ram + page, 4);
            std::memcpy(&cursorIndex, ram + page + 0x24, 4);
            if (g_release && raw == 0)
                g_release = false, g_pad.blocked = false;
            if (g_focus == Focus::Game)
            {
                if (g_pad.entered)
                {
                    g_pad.entered = false;
                    g_focus = Focus::List, g_entry = 0;
                    clearGamePad(ram);
                    return; // the Down that entered is not also a move in the list
                }
                g_pad.armed = g_focus == Focus::Game && g_visible && sub == 0 && cursorIndex == 3 && g_initX == 136 && !g_release;
                if (g_focus == Focus::Game)
                    return;
            }
            g_pad.armed = false;
            clearGamePad(ram);
            if (!g_visible || sub != 0)
            {
                g_focus = Focus::Game, g_release = true;
                return;
            }
            auto rowsOf = [&]() -> std::vector<MenuChoice> {
                if (g_focus == Focus::Video)
                    return videoRows();
                if (g_focus == Focus::Cheats)
                    return cheatRows();
                return {{"Quit the game", {"No", "Yes"}, g_row == 1 ? 1 : 0}};
            };
            if (g_focus == Focus::List)
            {
                if (pressed & kPadUp)
                {
                    if (g_entry == 0)
                        g_focus = Focus::Game, g_release = true; // back to Initialize, the game's cursor still on it
                    else
                        --g_entry;
                }
                else if ((pressed & kPadDown) && g_entry < 2)
                    ++g_entry;
                else if (pressed & kBack)
                    g_focus = Focus::Game, g_release = true;
                else if (pressed & kConfirm)
                {
                    g_focus = g_entry == 0 ? Focus::Video : g_entry == 1 ? Focus::Cheats : Focus::Quit;
                    g_row = 0;
                }
                return;
            }
            const std::vector<MenuChoice> rows = rowsOf();
            const int count = g_focus == Focus::Quit ? 1 : int(rows.size());
            if (pressed & kBack)
            {
                g_focus = Focus::List;
                return;
            }
            if (g_focus == Focus::Quit)
            {
                if (pressed & (kPadLeft | kPadRight | kPadUp | kPadDown))
                    g_row = g_row == 1 ? 0 : 1;
                else if (pressed & kConfirm)
                {
                    if (g_row == 1 && g_host.quit)
                        g_host.quit();
                    else
                        g_focus = Focus::List;
                }
                return;
            }
            if ((pressed & kPadUp) && g_row > 0)
                --g_row;
            else if ((pressed & kPadDown) && g_row + 1 < count)
                ++g_row;
            else if (g_row < count && (pressed & (kPadLeft | kPadRight | kConfirm)))
            {
                const MenuChoice &c = rows[size_t(g_row)];
                const int n = int(c.values.size());
                if (n > 0)
                {
                    const int next = (pressed & kPadLeft) ? (c.current + n - 1) % n : (c.current + 1) % n;
                    if (g_focus == Focus::Video)
                        setVideo(g_row, next);
                    else if (n > 1 || (pressed & kConfirm))
                        setCheat(g_row, next);
                }
            }
        }

        // 0x48B830(task, page): the Options page's frame.
        constexpr uint32_t kOptionsUpdate = 0x0048B830u;
        void optionsUpdate(uint8_t *ram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t page = ctx->r[5].uw[0];
            // What the game drew last frame.
            g_visible = g_seen;
            g_seen = false;
            g_initX = g_seenX, g_initY = g_seenY;
            g_cursorPalette = g_seenPalette;
            if (page >= 0x100000u && page + 0x40u < 0x2000000u)
            {
                step(ram, page);
                int32_t sub;
                std::memcpy(&sub, ram + page, 4);
                if (g_visible && sub == 0)
                    draw(ram, page);
            }
            rt->functions.generated(kOptionsUpdate)(ram, ctx, rt);
        }
    } // namespace

    void setMenuHost(MenuHost host) { g_host = std::move(host); }

    void installMenuPad(bozo::libs::PadState &pad)
    {
        if (pad.input != &g_pad)
            g_pad.inner = pad.input;
        pad.input = &g_pad;
    }

    void installMenu(bozo::port::Registry &r)
    {
        ui::Filter filter;
        filter.picture = onPicture;
        filter.text = onText;
        filter.box = onBox;
        ui::setFilter(filter);
        r.registerFunction(kOptionsUpdate, optionsUpdate);
    }
} // namespace jc2
