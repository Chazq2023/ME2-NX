// DAO-NX (2026-12-28, gpu-fsr-shadows): DAO's options menu. The user: "when the user presses L + R + minus, can we add
// an overlay with the options available so they can select via touch screen? They select an option and click save";
// the options they chose: shadow quality, sharpening strength, render resolution, an FPS / frame-time display.
// 2026-12-29 (the user, after run 26: "revert back to the FSR upscaling + sharpening"): the sharpening row is gone;
// FSR 1 RCAS stays at high (renut_fsr_sharpness 0.2, BuiltInConfig), and Save takes out the renut_fsr_sharpness line
// the first menu wrote.
//
// - L+R+Minus: the SDK's input driver presses F8 (input_app_menu_shortcut), bound here; pressed again, it closes the
//   menu without saving.
// - While the menu is open the game sees an untouched controller (Me2nxApp::GameInputBlocked). The game keeps running:
//   nothing pauses it.
// - A choice is only marked until Save, which applies every choice at once (the renderer reads them at its next frame),
//   writes them into me2.toml (its other lines kept) and closes the menu. Close leaves everything as it was.
// - The frame counter (me2nx_show_fps) is its own small window in the top-right corner, over the game.
//
// 2026-12-29 (gpu-scene-diag, the user: "we will start with your recommendation"): the frame counter also gives the
// GPU's time a frame, and a "Performance test" row switches banjo_renut_ab_target between 0 and 19 (gpu-occlusion: real
// occlusion culling off and on every 4 s; run 27's build hid every queried object instead, and had a "Filtering" test,
// 20, that showed no cost). Save applies it for this session only: it is never written to me2.toml. Round 31: a third
// test, "CPU waits" (21: the game thread's polling with and without the SDK's yield back-off, switch_main_core_spin).
// ME1-NX (2026-12-30): that row is out for the release; banjo_renut_ab_target in me2.toml still runs the tests.
//
// 2026-12-29 (the user: "We also wanted to add dynamic resolution", "this should be an on/off toggle in our settings"):
// a "Dynamic resolution" row (me2nx_dynamic_resolution, me2nx_dynamic_resolution.cpp: down to 480p handheld / 540p docked
// while the GPU cannot keep 30 fps), off unless turned on, saved like the others; the frame counter shows the scene's
// height while it is on. The user, the same day: "Might also be a good idea to add a toggle for FXAA on/off": an
// "Anti-aliasing" row (me2_renut_fxaa, FXAA on the scene before FSR's upscale; on unless turned off; off saves ~1.4 ms
// of GPU at 540p handheld, run 29).
// The user, 2026-12-29, for DAO-NX: "audio boost, is this possible to boost the audio? It can be a little quiet in
// handheld", then for this port: "implement the exact same feature for DAO2-NX": an "Audio boost" row (audio_boost_db,
// the SDK's Switch output: Off 0, Medium +6, High +10 dB, with a limiter so the loudest moments are turned down instead
// of clipped; audio/switch/switch_audio_system.cpp BoostLimiter). It applies at once on Save, in both modes, and is
// saved like the others.
//
// 2026-12-31 (the user: "we should also add a yes/no toggle for logging in the L + R + minus menu"): a "Logging" row
// (me2nx_logging.cpp): the log and its measurements begin or end at Save, and hold for the next starts. The frame counter
// says LOG meanwhile. Eight rows: each is 40 high instead of 44, the window 700 of the screen's 720.
//
// The SDK's menus are recorded on the UI thread by Renut's overlay pump (app_integration.cpp, every 16 ms while one
// exists) and drawn over the finished frame at Present; everything here runs on the UI thread.
#include "me2nx_options_menu.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/platform.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/imgui_drawer.h>
#include <rex/ui/keybinds.h>

#if REX_PLATFORM_SWITCH
#include <switch.h>  // pl: the console's own font
#endif

#include <imgui.h>

#include "me2nx_frame_diag.h"
#include "me2nx_logging.h"
#include "me/sa2_render_mode.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"

REXCVAR_DEFINE_BOOL(me2nx_show_fps, false, "ME2",
                    "Show the frame rate and frame time in the top-right corner (the options menu, L+R+Minus)");

REXCVAR_DECLARE(int32_t, me2nx_renut_shadow_quality);    // renut_engine/gpu/render/graphics_options.cpp
REXCVAR_DECLARE(int32_t, sa2_render_height_handheld);  // me/sa2_render_mode.cpp
REXCVAR_DECLARE(int32_t, sa2_render_height_docked);
REXCVAR_DECLARE(bool, me2nx_dynamic_resolution);     // me2nx_dynamic_resolution.cpp
REXCVAR_DECLARE(bool, me2_renut_fxaa);             // renut_engine/gpu/render/textures.cpp
REXCVAR_DECLARE(double, audio_boost_db);           // the SDK's audio/downmix.cpp

namespace me2nx::options {

namespace {

rex::ui::ImGuiDrawer* g_drawer = nullptr;

// The menu's text: the console's font, 30 px for the handheld's 720p and 45 px for the TV's 1080p; the small text is
// the SDK's toast font (the same font at 20 px) and the 30 px one. The SDK's ImGui renderer has a fixed atlas: each
// font is drawn at the size it was loaded at (LegacySize), as the achievement toast does.
ImFont* g_font_30 = nullptr;
ImFont* g_font_45 = nullptr;

ImFont* LargeFont(const ImGuiIO& io) {
  return io.DisplaySize.y > 900.0f && g_font_45 ? g_font_45 : g_font_30;
}
ImFont* SmallFont(const ImGuiIO& io) {
  if (io.DisplaySize.y > 900.0f && g_font_30)
    return g_font_30;
  return g_drawer ? g_drawer->toast_font() : nullptr;
}
// Null: the font stays ImGui's.
void PushFont(ImFont* font) {
  if (font)
    ImGui::PushFont(font, font->LegacySize);
}
void PopFont(ImFont* font) {
  if (font)
    ImGui::PopFont();
}

// Keys the first menu (run 26's build) wrote and this one no longer sets: Save takes their lines out.
constexpr const char* kRetiredKeys[] = {"renut_fsr_sharpness"};

// The render resolutions offered (sa2_render_height_*; the final pass stays at the screen's, 720p / 1080p).
constexpr int32_t kHandheldHeights[3] = {480, 540, 720};
constexpr int32_t kDockedHeights[3] = {540, 720, 1080};

// The audio boosts offered (audio_boost_db, dB).
struct Boost {
  const char* label;
  int32_t db;
  const char* name;
};
constexpr Boost kBoosts[] = {{"Off##boost", 0, "off"}, {"Medium##boost", 6, "+6 dB"}, {"High##boost", 10, "+10 dB"}};

struct Choices {
  int shadow = 0;          // me2nx_renut_shadow_quality: 0 normal, 1 low
  int32_t handheld = 540;  // sa2_render_height_handheld
  int32_t docked = 720;    // sa2_render_height_docked
  bool fps = false;        // me2nx_show_fps
  bool dynamic = false;    // me2nx_dynamic_resolution
  bool fxaa = true;        // me2_renut_fxaa
  int32_t boost_db = 0;    // audio_boost_db
  bool logging = false;    // me2nx_logging
  bool detailed = false;   // with the stacks: this session only

  static Choices Current() {
    Choices c;
    c.shadow = REXCVAR_GET(me2nx_renut_shadow_quality) == 1 ? 1 : 0;
    c.handheld = REXCVAR_GET(sa2_render_height_handheld);
    c.docked = REXCVAR_GET(sa2_render_height_docked);
    c.fps = REXCVAR_GET(me2nx_show_fps);
    c.dynamic = REXCVAR_GET(me2nx_dynamic_resolution);
    c.fxaa = REXCVAR_GET(me2_renut_fxaa);
    c.boost_db = int32_t(std::lround(REXCVAR_GET(audio_boost_db)));
    c.logging = me2nx::logging::On();
    c.detailed = me2nx::logging::Detailed();
    return c;
  }

  // The configuration file's keys and values.
  std::vector<std::pair<std::string, std::string>> Entries() const {
    return {
        {"me2nx_renut_shadow_quality", fmt::format("{}", shadow)},
        {"sa2_render_height_handheld", fmt::format("{}", handheld)},
        {"sa2_render_height_docked", fmt::format("{}", docked)},
        {"me2nx_show_fps", fps ? "true" : "false"},
        {"me2nx_dynamic_resolution", dynamic ? "true" : "false"},
        {"me2_renut_fxaa", fxaa ? "true" : "false"},
        {"audio_boost_db", fmt::format("{:.1f}", double(boost_db))},
        {"me2nx_logging", logging ? "true" : "false"},
    };
  }
};

// The key a line of the configuration file sets ("key = value", spaces allowed); empty for anything else.
std::string_view LineKey(std::string_view line) {
  const size_t start = line.find_first_not_of(" \t");
  if (start == std::string_view::npos || line[start] == '#' || line[start] == '[')
    return {};
  const size_t equals = line.find('=', start);
  if (equals == std::string_view::npos)
    return {};
  std::string_view key = line.substr(start, equals - start);
  while (!key.empty() && (key.back() == ' ' || key.back() == '\t'))
    key.remove_suffix(1);
  return key;
}

// Writes 'entries' into the configuration file: a line that sets one of the keys is replaced, the others are added
// before the first [section] (a key under a section header would belong to it), a line that sets a kRetiredKeys key is
// taken out, every other line stays as it was.
bool WriteConfig(const std::filesystem::path& path, const std::vector<std::pair<std::string, std::string>>& entries,
                 std::string& error) {
  std::vector<std::string> lines;
  {
    std::ifstream in(path);
    for (std::string line; std::getline(in, line);) {
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      const std::string_view key = LineKey(line);
      if (std::any_of(std::begin(kRetiredKeys), std::end(kRetiredKeys),
                      [key](const char* retired) { return key == std::string_view(retired); }))
        continue;
      lines.push_back(std::move(line));
    }
  }
  std::vector<bool> written(entries.size(), false);
  for (std::string& line : lines) {
    const std::string_view key = LineKey(line);
    for (size_t i = 0; i < entries.size(); ++i) {
      if (key == entries[i].first) {
        line = entries[i].first + " = " + entries[i].second;
        written[i] = true;
      }
    }
  }
  auto insert_at = std::find_if(lines.begin(), lines.end(), [](const std::string& line) {
    const size_t start = line.find_first_not_of(" \t");
    return start != std::string::npos && line[start] == '[';
  });
  std::vector<std::string> added;
  for (size_t i = 0; i < entries.size(); ++i)
    if (!written[i])
      added.push_back(entries[i].first + " = " + entries[i].second);
  lines.insert(insert_at, added.begin(), added.end());

  // A new file next to it, then over it: a failed write leaves the old one.
  std::filesystem::path temporary = path;
  temporary += ".new";
  {
    std::ofstream out(temporary, std::ios::trunc);
    if (!out) {
      error = "could not create " + temporary.string();
      return false;
    }
    for (const std::string& line : lines)
      out << line << '\n';
    out.flush();
    if (!out) {
      error = "could not write " + temporary.string();
      return false;
    }
  }
  std::error_code ec;
  std::filesystem::rename(temporary, path, ec);
  if (ec) {
    // FAT32 through the console's file system may refuse to rename over an existing file.
    std::filesystem::remove(path, ec);
    std::filesystem::rename(temporary, path, ec);
  }
  if (ec) {
    error = "could not replace " + path.string() + ": " + ec.message();
    return false;
  }
  return true;
}

// The frame counter: the game's frames of the last half second (me2nx_frame_diag.cpp), top-right, ignoring input.
class FrameCounterDialog final : public rex::ui::ImGuiDialog {
 public:
  explicit FrameCounterDialog(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    const frames::Summary f = frames::Latest();
    ImFont* const font = SmallFont(io);
    const float unit = io.DisplaySize.y / 720.0f;
    // Top-right: DAO's party portraits are on the left.
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12.0f * unit, 10.0f * unit), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * unit, 5.0f * unit));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f * unit);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##me2nx-frame-counter", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    PushFont(font);
    if (f.fps > 0.0f) {
      // Green at the 30 fps goal, amber a little under, red well under.
      const ImVec4 colour = f.fps >= 29.0f   ? ImVec4(0.55f, 0.95f, 0.55f, 1.0f)
                            : f.fps >= 25.0f ? ImVec4(1.0f, 0.8f, 0.35f, 1.0f)
                                             : ImVec4(1.0f, 0.45f, 0.4f, 1.0f);
      ImGui::TextColored(colour, "%.0f fps", f.fps);
      ImGui::SameLine();
      ImGui::Text("%.1f ms  (longest %.0f ms)", f.average_ms, f.worst_ms);
      // The GPU's time a frame (its command lists' spans, about the last half second): over 33 ms, 30 fps is out of
      // the GPU's reach whatever the CPU does.
      const float gpu_ms = banjo::renut_gpu::RecentGpuFrameMs();
      if (gpu_ms > 0.0f) {
        ImGui::SameLine();
        ImGui::TextColored(gpu_ms <= 33.0f ? ImVec4(0.75f, 0.85f, 1.0f, 1.0f) : ImVec4(1.0f, 0.45f, 0.4f, 1.0f),
                           " GPU %.1f ms", gpu_ms);
      }
      // Dynamic resolution on: the scene's height now.
      if (const int32_t height = banjo::renut_gpu::Me2nxDynamicHeightNow(); height > 0) {
        ImGui::SameLine();
        ImGui::Text(" %dp", int(height));
      }
      // A log is being written to the SD card.
      if (me2nx::logging::On()) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.35f, 1.0f), me2nx::logging::Detailed() ? " LOG+" : " LOG");
      }
    } else {
      ImGui::TextUnformatted("-- fps");
    }
    PopFont(font);
    ImGui::End();
    ImGui::PopStyleVar(3);
  }
};

std::unique_ptr<FrameCounterDialog> g_counter;
std::filesystem::path g_config_path;
std::atomic<bool> g_menu_open{false};

void ShowFrameCounter(bool show) {
  if (show && !g_counter && g_drawer)
    g_counter = std::make_unique<FrameCounterDialog>(g_drawer);
  else if (!show)
    g_counter.reset();
}

class OptionsDialog;
OptionsDialog* g_menu = nullptr;  // deleted by ImGuiDialog::Draw after Close(), or by the bind (OnClose clears it)

class OptionsDialog final : public rex::ui::ImGuiDialog {
 public:
  explicit OptionsDialog(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer), choices_(Choices::Current()) {
    g_menu_open.store(true, std::memory_order_release);
  }
  ~OptionsDialog() override {
    if (g_menu == this)
      g_menu = nullptr;
    g_menu_open.store(false, std::memory_order_release);
  }

 protected:
  void OnDraw(ImGuiIO& io) override {
    ImFont* const font = LargeFont(io);
    ImFont* const small_font = SmallFont(io);
    const float unit = io.DisplaySize.y / 720.0f;
    const ImVec2 window_size(920.0f * unit, 700.0f * unit);  // eight rows and the help text above Save
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(window_size);
    if (first_frame_)
      ImGui::SetNextWindowFocus();
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.07f, 0.05f, 0.04f, 0.94f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.55f, 0.18f, 0.14f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28.0f * unit, 18.0f * unit));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f * unit);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f * unit);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f * unit);
    // 6 high: eight rows of 40 + 2 x 6 from y 67 end at 483; four lines of help text and an error end near 611, Save
    // starts at 626.
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(12.0f * unit, 6.0f * unit));
    ImGui::Begin("##me2nx-options", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoScrollWithMouse);
    PushFont(font);
    first_frame_ = false;

    ImGui::TextColored(ImVec4(0.85f, 0.25f, 0.2f, 1.0f), "ME2-NX");
    ImGui::SameLine();
    ImGui::TextUnformatted("Options");
    ImGui::Separator();
    ImGui::Spacing();

    const float label_width = 330.0f * unit;  // "Resolution handheld" is ~276 px at 30 px
    const ImVec2 button(118.0f * unit, 40.0f * unit);  // 40 high: eight rows, the help text and Save fit in 700

    Row("Shadows", label_width);
    Choice("Normal##shadow", choices_.shadow == 0, ImVec2(170.0f * unit, button.y), [&] { choices_.shadow = 0; });
    ImGui::SameLine();
    Choice("Low & soft##shadow", choices_.shadow == 1, ImVec2(220.0f * unit, button.y), [&] { choices_.shadow = 1; });

    const bool docked = sa2::render::Docked();
    Row("Resolution TV", label_width, docked);
    for (int i = 0; i < 3; ++i) {
      if (i)
        ImGui::SameLine();
      Choice(fmt::format("{}p##docked", kDockedHeights[i]).c_str(), choices_.docked == kDockedHeights[i], button,
             [&, i] { choices_.docked = kDockedHeights[i]; });
    }
    Row("Resolution handheld", label_width, !docked);
    for (int i = 0; i < 3; ++i) {
      if (i)
        ImGui::SameLine();
      Choice(fmt::format("{}p##handheld", kHandheldHeights[i]).c_str(), choices_.handheld == kHandheldHeights[i],
             button, [&, i] { choices_.handheld = kHandheldHeights[i]; });
    }

    Row("Anti-aliasing (FXAA)", label_width);
    Choice("Off##fxaa", !choices_.fxaa, button, [&] { choices_.fxaa = false; });
    ImGui::SameLine();
    Choice("On##fxaa", choices_.fxaa, button, [&] { choices_.fxaa = true; });

    Row("Dynamic resolution", label_width);
    Choice("Off##dynamic", !choices_.dynamic, button, [&] { choices_.dynamic = false; });
    ImGui::SameLine();
    Choice("On##dynamic", choices_.dynamic, button, [&] { choices_.dynamic = true; });

    Row("Audio boost", label_width);
    for (size_t i = 0; i < std::size(kBoosts); ++i) {
      if (i)
        ImGui::SameLine();
      Choice(kBoosts[i].label, choices_.boost_db == kBoosts[i].db, button, [&, i] { choices_.boost_db = kBoosts[i].db; });
    }

    Row("Frame rate", label_width);
    Choice("Hidden##fps", !choices_.fps, button, [&] { choices_.fps = false; });
    ImGui::SameLine();
    Choice("Shown##fps", choices_.fps, button, [&] { choices_.fps = true; });

    Row("Logging", label_width);
    Choice("Off##logging", !choices_.logging, button, [&] { choices_.logging = choices_.detailed = false; });
    ImGui::SameLine();
    Choice("On##logging", choices_.logging && !choices_.detailed, button, [&] {
      choices_.logging = true;
      choices_.detailed = false;
    });
    ImGui::SameLine();
    Choice("Full##logging", choices_.detailed, button, [&] { choices_.logging = choices_.detailed = true; });

    ImGui::Spacing();
    PushFont(small_font);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.7f, 0.66f, 0.6f, 1.0f));
    ImGui::PushTextWrapPos(window_size.x - 28.0f * unit);
    ImGui::TextUnformatted(
        "FXAA off: a little faster and sharper, with more jagged edges. Dynamic resolution drops to 480p handheld / "
        "540p TV only while the GPU cannot keep 30 fps. Audio boost: Medium +6 dB, High +10 dB; the loudest moments "
        "are turned down a little instead of crackling. Logging: notes on the SD card (logs) for "
        "looking into a problem; Full adds up to 11 MB, until the game ends.");
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    if (!error_.empty())
      ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "Not saved: %s", error_.c_str());
    PopFont(small_font);

    // Save and Close at the bottom right.
    const ImVec2 action(170.0f * unit, 56.0f * unit);
    ImGui::SetCursorPos(ImVec2(window_size.x - 28.0f * unit - action.x * 2.0f - 12.0f * unit,
                               window_size.y - 18.0f * unit - action.y));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.16f, 0.12f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.7f, 0.22f, 0.16f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.8f, 0.28f, 0.2f, 1.0f));
    const bool save = ImGui::Button("Save", action);
    ImGui::PopStyleColor(3);
    ImGui::SameLine();
    const bool close = ImGui::Button("Close", action);

    PopFont(font);
    ImGui::End();
    ImGui::PopStyleVar(5);
    ImGui::PopStyleColor(2);

    if (save && Save())
      Close();
    else if (close)
      Close();
  }

  void OnClose() override {
    if (g_menu == this)
      g_menu = nullptr;
    g_menu_open.store(false, std::memory_order_release);
  }

 private:
  // A row's label, on the left; 'now' marks the console's current mode.
  static void Row(const char* label, float width, bool now = false) {
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    if (now)
      ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.6f, 1.0f), "%s", label);
    else
      ImGui::TextUnformatted(label);
    ImGui::SameLine(width);
  }

  // A button of a row: the chosen one is lit.
  template <typename OnPick>
  static void Choice(const char* label, bool chosen, ImVec2 size, OnPick pick) {
    if (chosen) {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.78f, 0.55f, 0.2f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.62f, 0.25f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.08f, 0.05f, 0.02f, 1.0f));
    } else {
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.17f, 0.15f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.3f, 0.26f, 0.22f, 1.0f));
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.92f, 0.9f, 0.86f, 1.0f));
    }
    if (ImGui::Button(label, size))
      pick();
    ImGui::PopStyleColor(3);
  }

  // Applies the choices and writes them into the configuration file; false (and the reason shown) when the file could
  // not be written: the choices still apply for this session.
  bool Save() {
    std::string log_error;
    if (!me2nx::logging::Set(choices_.logging, choices_.detailed, log_error)) {
      choices_.logging = choices_.detailed = false;
      error_ = "no log: " + log_error;
      return false;
    }
    const auto entries = choices_.Entries();
    for (const auto& [key, value] : entries) {
      if (!rex::cvar::SetFlagByName(key, value))
        REXLOG_WARN("[me2nx-options] {} = {} not applied", key, value);
    }
    ShowFrameCounter(choices_.fps);
    std::string error;
    const bool written = !g_config_path.empty() && WriteConfig(g_config_path, entries, error);
    if (g_config_path.empty())
      error = "no configuration file";
    const char* boost_name = "custom";
    for (const Boost& boost : kBoosts)
      if (boost.db == choices_.boost_db)
        boost_name = boost.name;
    REXLOG_INFO("[me2nx-options] saved: shadows {}, handheld {}p, TV {}p, FXAA {}, dynamic resolution {}, audio boost {}, "
                "frame rate {}, logging {}; {}",
                choices_.shadow ? "low" : "normal", choices_.handheld, choices_.docked, choices_.fxaa ? "on" : "off",
                choices_.dynamic ? "on" : "off", boost_name, choices_.fps ? "shown" : "hidden",
                choices_.detailed ? "full" : choices_.logging ? "on" : "off", written ? "written to " + g_config_path.string() : "NOT written: " + error);
    error_ = written ? std::string() : error;
    return written;
  }

  Choices choices_;
  bool first_frame_ = true;
  std::string error_;
};

void ToggleMenu() {
  if (!g_drawer)
    return;
  if (g_menu) {
    // From the bind, on the UI thread between two ImGui frames: not inside the dialog's own Draw.
    delete g_menu;
    REXLOG_INFO("[me2nx-options] closed (L+R+Minus)");
    return;
  }
  g_menu = new OptionsDialog(g_drawer);
  REXLOG_INFO("[me2nx-options] opened");
}

}  // namespace

void AddFonts(ImFontAtlas* atlas) {
#if REX_PLATFORM_SWITCH
  static const ImWchar kRanges[] = {0x0020, 0x00FF, 0x2010, 0x205E, 0};
  // pl's shared font stays mapped while pl is initialised (the SDK's toast font does the same; pl is never closed).
  if (R_FAILED(plInitialize(PlServiceType_User)))
    return;
  PlFontData font{};
  if (R_FAILED(plGetSharedFontByType(&font, PlSharedFontType_Standard)) || !font.address || !font.size)
    return;
  ImFontConfig config;
  config.FontDataOwnedByAtlas = false;
  config.OversampleH = 2;
  config.OversampleV = 1;
  g_font_30 = atlas->AddFontFromMemoryTTF(font.address, int(font.size), 30.0f, &config, kRanges);
  g_font_45 = atlas->AddFontFromMemoryTTF(font.address, int(font.size), 45.0f, &config, kRanges);
#else
  (void)atlas;
#endif
}

void Install(rex::ui::ImGuiDrawer* drawer, std::filesystem::path config_path) {
  g_drawer = drawer;
  g_config_path = std::move(config_path);
  rex::ui::RegisterBind("bind_me2nx_options", "F8", "ME2 options menu (L+R+Minus on the Switch)", [] { ToggleMenu(); });
  ShowFrameCounter(REXCVAR_GET(me2nx_show_fps));
  REXLOG_INFO("[me2nx-options] L+R+Minus opens the options menu; frame counter {}; saves to {}",
              REXCVAR_GET(me2nx_show_fps) ? "shown" : "hidden", g_config_path.string());
}

void Uninstall() {
  rex::ui::UnregisterBind("bind_me2nx_options");
  delete g_menu;
  g_counter.reset();
  g_drawer = nullptr;
}

bool MenuOpen() {
  return g_menu_open.load(std::memory_order_acquire);
}

}  // namespace me2nx::options
