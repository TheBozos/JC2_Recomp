// Jade Cocoon 2's 2D drawers as a native API (runtime/jc2_2d.cpp): the game's own pictures, fonts and box fills, for
// the port's own screens drawn in the game's look (runtime/jc2_menu.cpp), and a filter the port's screens use to change
// or drop what the game draws in a frame. Coordinates are the game's: the 640 x 448 frame from its top-left corner.
#pragma once

#include <cstdint>
#include <string>

namespace jc2::ui
{
    // A part of a picture resource (0x161D50's object): w / h -1 the part's own size.
    struct Picture
    {
        uint32_t id = 0, part = 0;
        int32_t x = 0, y = 0, w = -1, h = -1;
        uint32_t colour = 0x80808080u; // 0xRRGGBBAA, 0x80 = 1.0
        uint32_t palette = 0, layer = 28, flips = 0;
    };

    // A string in one of the game's fonts (0x1636E0's object). colour: the game's colour index (3 white, 7 yellow);
    // align: 0 left, 1 right, 2 centred.
    struct Text
    {
        std::string str;
        uint32_t slot = 0;
        int32_t x = 0, y = 0;
        uint32_t layer = 28, alpha = 0x80, colour = 3, align = 0;
        int32_t extra = 0;
    };

    // A box's gradient fill (0x167270's object): colours top left, bottom left, top right, bottom right (0xRRGGBBAA).
    struct Box
    {
        uint32_t style = 2;
        int32_t x = 0, y = 0, w = 0, h = 0;
        uint32_t colours[4] = {0x42345B80u, 0x130E1A80u, 0x42345B80u, 0x130E1A80u};
        uint32_t mod = 0x80808080u, layer = 29;
        int32_t animW = -1, animH = -1; // the box's opening animation: its size this frame (-1: at rest)
    };

    // Called for each of the game's draws of the frame, before it is drawn: may change it; false drops it.
    struct Filter
    {
        bool (*picture)(Picture &) = nullptr;
        bool (*text)(Text &) = nullptr;
        bool (*box)(Box &) = nullptr;
    };
    void setFilter(const Filter &filter);

    // The port's own draws, in this frame with the game's (game thread). False when the picture's resource is not loaded.
    bool picture(const Picture &picture);
    void text(const Text &text);
    void box(const Box &box);
    // A framed panel as the game draws its menus' boxes: the fill (style 2) and the frame from picture 0x631.
    void panel(int32_t x, int32_t y, int32_t w, int32_t h, bool selected = false, uint32_t layer = 29);
    // The width of a string in a font (pixels).
    int32_t textWidth(uint32_t slot, const std::string &str);
}
