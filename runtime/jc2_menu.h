// The port's own options in the game's Options page (runtime/jc2_menu.cpp).
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace bozo::libs
{
    struct PadState;
}
namespace bozo::port
{
    class Registry;
}

namespace jc2
{
    // A setting the Video page shows: its name, its values, the current one.
    struct MenuChoice
    {
        std::string name;
        std::vector<std::string> values;
        int current = 0;
    };
    // What the window's build gives the menu (jc2_main.cpp): the video settings and the way out. Without it the Video
    // page has widescreen alone (a test run) and Quit Game does nothing.
    struct MenuHost
    {
        std::function<std::vector<MenuChoice>()> video;
        std::function<void(int row, int value)> setVideo;
        std::function<void()> quit;
    };
    void setMenuHost(MenuHost host);
    // The game's pad input wrapped (after the port chose it: devices or a script).
    void installMenuPad(bozo::libs::PadState &pad);
    void installMenu(bozo::port::Registry &r);
}
