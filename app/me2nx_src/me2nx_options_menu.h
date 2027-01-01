// DAO-NX (2026-12-28, gpu-fsr-shadows): DAO's options menu, opened and closed with L+R+Minus (the SDK's
// input_app_menu_shortcut presses F8) and driven by touch or the controller. See me2nx_options_menu.cpp.
#pragma once

#include <filesystem>

struct ImFontAtlas;

namespace rex::ui {
class ImGuiDrawer;
}

namespace me2nx::options {

// OnConfigureFonts: the menu's fonts (the console's own, at sizes for 720p and 1080p).
void AddFonts(ImFontAtlas* atlas);

// UI thread, from OnCreateDialogs: binds F8 to the menu and shows the frame counter if me2nx_show_fps is on.
// 'config_path' is the file Save writes (me2.toml).
void Install(rex::ui::ImGuiDrawer* drawer, std::filesystem::path config_path);

// UI thread, from OnShutdown (before the ImGui drawer goes): the bind and the dialogs go.
void Uninstall();

// Any thread: the menu is open (the game then sees an untouched controller).
bool MenuOpen();

}  // namespace me2nx::options
