// Mass Effect 2 (Xbox 360, title 454108CE, version 0.0.0.1, no title update; both discs' programs are one):
// application entry point.
//
// From ME1-NX's me1_main.cpp (Mass Effect), from DAO2-NX's da2_main.cpp (Dragon Age II), from DAO-NX's dao_main.cpp, from Lazarus's me2_main.cpp. The project is
// still named "sa2" for the generated files (app/me2nx_manifest.toml).
//
// The renderer takes over ME2's own Direct3D (RENUT_GAME_HOOKS, app/CMakeLists.txt; tools/me2nx_d3d_map.py). Built with
// ME2NX_RENUT_GAME_HOOKS=OFF it starts but takes over no guest function, and the game stops at its first GPU fence.

#include "generated/default/sa2_init.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>
#include <rex/perf/counter.h>
#include <rex/rex_app.h>
#include <rex/runtime.h>
#include <rex/system/xthread.h>
#include <rex/ui/keybinds.h>

#include "cpu/sa2_enhancements.h"
#include "me2nx_logging.h"
#include "me2nx_options_menu.h"
#include "me2nx_switch_save.h"
#include "me/sa2_render_mode.h"
#include "renut_engine/gpu/banjo_renut_capture.h"
#include "renut_engine/gpu/banjo_renut_select.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"
#include "renut_engine/gpu/guest/guest_records.h"
#include "renut_engine/gpu/overlay/app_integration.h"
#include "sa2_capture.h"
#if __has_include("me2nx_build_stamp.h")
#include "me2nx_build_stamp.h"
#endif
#if REX_PLATFORM_SWITCH
#include <imgui.h>
#include <rex/ui/imgui_dialog.h>
#include "sa2_pgo.h"
#endif

REXCVAR_DEFINE_BOOL(me2nx_shared_input, true, "ME2 input", "Route all controllers to player 1 (the signed-in profile)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if REX_PLATFORM_SWITCH
// Lazarus (from masseffect-cinnamon): K = the hottest guest thread alone on core K once it uses over 60 % of a core.
// Off: switch_main_core_thread (below) does the first part by the thread's name.
REXCVAR_DEFINE_INT32(me2nx_exclusive_core, -1, "ME2",
                     "Switch: K = game thread alone on core K; +20 = second-hottest guest thread at priority 0x2B; "
                     "+10 = light guest threads allowed on K; -1 = off")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
extern "C" void RexSwitchPerfExclusiveCore(int core);

// Every game shader prepared before the game starts, as DAO and DA2 do with their few hundred. Mass Effect has 30,135 in
// 137,929 variants, all compiled on the computer (tools/mac/package_shaders.sh); what is left for the console is to have
// them in memory, which it forgets when the game closes: the whole pack is read (90 MB, compressed; run 8 read them one
// by one from the card, at every first shot, for want of this), and then every pipeline earlier sessions drew with is
// built (pipeline_list.bin).
REXCVAR_DEFINE_BOOL(me2nx_startup_prewarm, true, "ME2 cache",
                    "Show the shader preparation screen and prepare every game shader before the game starts")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(me2nx_startup_prewarm_background, false, "ME2 cache",
                    "Prepare the shaders on a background thread while the game runs, without the preparation screen")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {
struct ShaderPrewarmState {
  std::atomic<uint32_t> done{0}, total{0}, compiled{0}, failed{0};
  std::atomic<uint32_t> pipelines_done{0}, pipelines{0};
  std::atomic<bool> finished{false};
};
ShaderPrewarmState g_shader_prewarm;

class Me2nxShaderPrewarmDialog final : public rex::ui::ImGuiDialog {
 public:
  explicit Me2nxShaderPrewarmDialog(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}
  void OnDraw(ImGuiIO& io) override {
    const uint32_t done = g_shader_prewarm.done.load(), total = g_shader_prewarm.total.load();
    const uint32_t compiled = g_shader_prewarm.compiled.load(), failed = g_shader_prewarm.failed.load();
    const bool finished = g_shader_prewarm.finished.load();
    const double now = ImGui::GetTime();
    if (started_ < 0) started_ = now;
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.04f, 0.03f, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##me2nx-shader-prewarm", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoInputs);
    const float width = io.DisplaySize.x * 0.76f;
    ImGui::SetCursorPos(ImVec2(io.DisplaySize.x * 0.12f, io.DisplaySize.y * 0.34f));
    ImGui::BeginGroup();
    ImGui::TextColored(ImVec4(0.85f, 0.25f, 0.2f, 1), "ME2-NX");
    ImGui::Spacing();
    ImGui::TextUnformatted("PREPARING SHADERS");
    ImGui::Spacing();
    if (total) {
      const uint32_t built = g_shader_prewarm.pipelines_done.load(), listed = g_shader_prewarm.pipelines.load();
      if (compiled)
        ImGui::Text("Shaders: %u / %u   (compiled now: %u)", done, total, compiled);
      else
        ImGui::Text("Shaders: %u / %u", done, total);
      ImGui::ProgressBar(float(done) / float(total), ImVec2(width, 22));
      ImGui::Spacing();
      if (listed) {
        ImGui::Text("From earlier sessions: %u / %u", built, listed);
        ImGui::ProgressBar(float(built) / float(listed), ImVec2(width, 22));
      }
    } else {
      ImGui::TextUnformatted(finished ? "No shaders to prepare." : "Loading shader cache...");
    }
    ImGui::Spacing();
    ImGui::TextUnformatted("Every shader is loaded before the game starts, so that none is loaded while you play.");
    ImGui::Text("Elapsed: %.0f s", now - started_);
    if (finished)
      ImGui::TextUnformatted(failed ? "Some shaders could not be prepared. Starting game..." : "Ready. Starting game...");
    ImGui::EndGroup();
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
  }

 private:
  double started_ = -1;
};
}  // namespace
#endif  // REX_PLATFORM_SWITCH

class Me2nxApp : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<Me2nxApp>(new Me2nxApp(ctx, "me2", PPCImageConfig));
  }

  // Defaults under the user's me2.toml.
  std::string_view BuiltInConfig() const override {
    return "sa2_renderer = \"renut\"\n"
#if REX_PLATFORM_SWITCH
           "renut_gpu_backend = \"deko3d\"\n"
           "mgr_renut_color_depth_bias = 0\n"
#else
           "renut_gpu_backend = \"vulkan\"\n"
#endif
           "input_xbox_layout = true\nme2nx_shared_input = true\nlicense_mask = 0xFFFFFFFF\n"
           "sa2_renut_msaa = 0\n"
           // A release writes no logs and measures nothing. To look for a problem, me2.toml: log_to_file = true (the log),
           // and as needed switch_profile_report (threads, every 10 s), me2nx_diag_spike_threads (what every thread did in a
           // long frame), renut_gpu_profile = 10 with banjo_renut_diag_gpu_shaders (GPU time per pass and shader).
           // The options menu's "Logging" (me2nx_logging.cpp) turns on the log and most of these while the game runs;
           // LOG=1 bash tools/mac/build_switch.sh makes a test build, which has it on from the start.
#if defined(ME2NX_TEST_LOG)
           "me2nx_logging = true\n"
#endif
           // At most four files of 5 MB a session.
           "log_to_file = false\nlog_max_files = 3\n"
           "switch_profile_report = false\n"
           // A and B as the Switch names them (the Switch's A confirms, as the 360's A); X and Y stay by position.
           "input_p1_a = \"A\"\ninput_p1_b = \"B\"\ninput_p2_a = \"A\"\ninput_p2_b = \"B\"\n"
           // The targets of DAO and DA2, whose options this port has too: the scene at 540p handheld (render-scale code
           // 4 = 3/4 on deko3d) and 720p docked, the game's own size; the final pass (tonemap, HUD, menus) at 720p
           // handheld and 1080p docked (me2_renut_ui_height_*), the scene upscaled there with FXAA + FSR 1 EASU
           // (me2_renut_ui_upscale 0) and sharpened with FSR 1 RCAS (renut_fsr_sharpness, 0.2 stops = high).
           "sa2_render_height_handheld = 540\nsa2_render_height_docked = 720\n"
           "me2_renut_ui_height_handheld = 720\nme2_renut_ui_height_docked = 1080\n"
           "me2_renut_ui_upscale = 0\nrenut_fsr_sharpness = 0.2\n"
           // L+R+Minus opens the options menu (me2nx_options_menu.cpp: shadows, render resolution, frame counter; touch or
           // controller; Save writes them into me2.toml).
           "input_app_menu_shortcut = true\n"
           // The goal is a locked 30 fps: every second refresh of the screen a frame, with one in hand
           // (me2nx_frame_pacing.cpp).
           "me2_fps_limit = 30\n"
           // The hashes of the pixel shaders that begin the final pass (DA2: its gameplay tonemap): that pass stays at
           // the display's size when a menu draws after it. None yet: to be read off the frame log.
           "me2nx_renut_ui_sticky_starters = \"\"\n"
           // The alpha test's function is part of the pipeline. Without it every pixel shader has a discard, also
           // those of opaque walls, and the GPU shades pixels before it knows whether they are hidden. Off in the ports
           // before this one (sa2-nx: a fault seen in the Ryujinx emulator; Lazarus: one variant a shader, so that none
           // is compiled in play); SvR2007-NX has it on, and tools/mac/package_shaders.sh compiles these variants.
           "banjo_deko3d_alpha_spec = true\n"
           // The stack sampler (switch_profile_stacks and switch_profile_report, both off; me2.toml turns them on): Unreal's
           // game thread, which begins at 82857148, and its rendering thread (827BD330) every 1 ms; only the stutters are
           // written, into logs/rex/rex_hitches.log (tools/hitch_report.py). It makes stutters of its own: every 10 s,
           // 80 ms (run 12). Six more threads, so that a Full recording has the physics' (run 15's had not).
           "switch_profile_stacks_top = 6\n"
           "switch_profile_stacks_always = \"X82857148,X827BD330\"\nswitch_profile_hitches_only = true\n"
           // Unreal's game thread: the XEX's own main thread starts it (828573B0), names it "Main Thread" and then only
           // sleeps. It has core 0 alone, as Eclipse::Update in DAO and DA2 (switch_main_core_thread, the SDK's
           // xthread.cpp); the others, the rendering thread first, share the rest.
           "switch_main_core_thread = \"Main Thread\"\n"
           // The game's data is over FAT32's 4 GB file limit, so the console's single-file pack builder would always give
           // up, after listing the whole folder. A split pack built on the computer
           // (tools/build_asset_pack.py --split-mb) is still mounted when present: asset_pack stays on.
           "asset_pack_build = false\n"
           // The watch marks (me2_renut_watch_chunks) need the game's D3D writers instrumented (tools/watch_marks.py), which
           // they are not here: every draw's device delta compares the chunks the render thread reads.
           "me2_renut_watch_chunks = false\n"
           // ME2-NX (2027-01-01): but Direct3D's own marks, what it has to tell the GPU, say nearly as much.
           "me2nx_delta_tags = true\n"
           // Mass Effect draws its scene with 2x MSAA in two tiles; the renderer draws it once, single-sample (less GPU
           // time and memory; FXAA in the upscale).
           "me2_renut_no_game_msaa = true\n"
           // ME2-NX (2027-01-01): the render thread is faster than the thread that draws, so it caught up and slept some 170
           // times a frame, and each time the drawing thread had to wake it: 0.5 to 1 ms of the slow frames (run 6).
           "sa2_renut_ring_spin_us = 40\n"
           // ... and after those 40 us it looks for work itself every 0.1 ms instead of being woken: still 2 ms of a frame
           // with many draws (run 11).
           "me2_renut_ring_nap_us = 100\n"
           // The sound (Wwise, 82E12D80: a third of a core) and physics (830463B0) shared core 2 with the thread that
           // draws, which is the limit where much is in view (run 11: 3 to 7 ms of a slow frame it waited for its turn).
           // So sound is on core 3, and physics on the main thread's (me2nx_physics_first; the entry here is for when that is
           // off). Without the forwarder there is no core 3, and they go where the game's other threads do. The drawing thread
           // has core 2 to itself before the others: me2nx_draw_core, me2nx_draw_priority.
           //
           // And both of the sound's threads before the game's others, which have no order among them and change every 10 ms:
           // Wwise has 21 ms for each block, and beside two threads that load it got a third of core 3 where it needs as much at
           // least; XAudio2 (82FD7FD0, which makes the output from it, 0.1 ms at a time, and the SDK's sound thread waits for it)
           // stood on core 2 behind the thread that draws, which has not left that core since run 21. 20 requests it was late for in
           // run 20, 42 in run 21, 109 in run 22. Wwise stays on core 3: on core 2 it would stop the thread that draws, on core 1
           // it would wait for the renderer's. 0x39 and not 0x3A, because a thread that holds a lock Wwise waits for gets its
           // priority for as long (kernel_critsec_priority_inherit), and has to come before the thread that draws too.
           "switch_guest_thread_cores = \"82E12D80:8:3,82FD7FD0:1:0,830463B0:E:3\"\n"
           "switch_guest_thread_priority = \"82E12D80:39,82FD7FD0:2B\"\n"
           // The finished sound kept ready for when Wwise is late all the same (me2nx_sound_queue.cpp): 53 ms, where it was 24.
           "audio_switch_refill_frames = 10\n"
           // The SDK's own sound thread goes before all of them, so it may stop neither the one that draws (core 2) nor the
           // renderer's (core 1): both fill a frame in a wide fight. The main thread's core has time left.
           "switch_audio_core_mask = 1\n"
           // The velocity target of the motion blur (16_16) keeps 0 to 1 with 0.5 for "still" and is resolved without an
           // exponent bias. The bias of 5 that an older port adds to such resolves made every value 32 times larger: every
           // moving mesh was blurred at the greatest speed (ME1-NX, run 6). Mass Effect 2 gives a bias only to its
           // scene's 7e3 target (3, sub_827CFBB0; its resolves take it back, sub_827D0258), so the same here.
           "me2_renut_fixed16_resolve_range = false\n"
           // The movies' pixel shaders (Y, Cr, Cb, and with alpha; in GlobalShaders-Xbox360.bin): the final pass starts
           // at its own size with them, so that the 720p films do not go through the scene's 540p.
           "me2_renut_ui_native_starters = \"6056A9EA495B443E,A01A8C2A194093A8\"\n";
  }

  void OnPostInitLogging() override {
    sa2::enh::Resolve();
    REXLOG_INFO("[me2nx] Mass Effect 2 (454108CE, version 0.0.0.1) on Renut; game hooks {}; built {} {}",
                RENUT_GAME_HOOKS ? "on" : "OFF (no guest function taken over)", __DATE__, __TIME__);
    me2nx::logging::Header();
  }

  void OnConfigLoaded() override { me2nx::logging::AtStart(); }

  void OnPreSetup(rex::RuntimeConfig& config) override {
#if REX_PLATFORM_SWITCH
    // Handheld: the official GPU 460.8 MHz profile (sa2_gpu_boost.cpp).
    sa2::enh::ApplyGpuBoost();
    RexSwitchPerfExclusiveCore(REXCVAR_GET(me2nx_exclusive_core));
#endif
    // Single player: every controller drives guest user 0, the signed-in profile.
    config.input_factory = [](bool tool_mode) -> std::unique_ptr<rex::system::IInputSystem> {
      auto input = rex::input::CreateDefaultInputSystem(tool_mode);
      if (REXCVAR_GET(me2nx_shared_input)) {
        input->SetDeviceAssignment(std::make_unique<rex::input::SharedAssignment>());
        REXLOG_INFO("[me2nx-input] Shared player 1: all controllers use the signed-in profile");
      }
      return input;
    };
    if (banjo::renut_gpu::Active()) {
      renut::gpu::ConfigureRuntime(config);
      REXLOG_INFO("graphics: Renut graphics system (game hooks {})", RENUT_GAME_HOOKS ? "on" : "off");
    }
  }

  // The guest physical memory Renut's hooks use (the record heap 8 MB, the ring sink 4 MB and its inline data 1 MB, the
  // Begin*Vertices scratch 4 + 1 MB, the fence block), reserved before the game starts (guest_records.h, ReserveArena):
  // DAO took all the physical memory it found free at start-up. The runtime gives the title the whole 512 MB less what
  // is in use, ~30 MB more than a console's title had.
  static constexpr uint32_t kRendererGuestArena = 20u << 20;
  static void ReserveRendererGuestMemory() {
    if (RENUT_GAME_HOOKS && banjo::renut_gpu::Active())
      renut::gpu::records::ReserveArena(kRendererGuestArena);
  }

#if REX_PLATFORM_SWITCH
  void OnConfigureFonts(ImFontAtlas* atlas) override { me2nx::options::AddFonts(atlas); }

  void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {
    if (banjo::renut_gpu::Active() && REXCVAR_GET(me2nx_startup_prewarm) && !REXCVAR_GET(me2nx_startup_prewarm_background))
      prewarm_dialog_ = std::make_unique<Me2nxShaderPrewarmDialog>(drawer);
    // gpu-fsr-shadows: the options menu (L+R+Minus) and its frame counter.
    me2nx::options::Install(drawer, config_path());
  }

  // The options menu has the controller while it is open.
  bool GameInputBlocked() const override { return me2nx::options::MenuOpen(); }

  // The guest starts once every shader is prepared; the preparation runs on its own thread (the UI thread keeps
  // drawing the screen), and its end does not depend on drawing.
  void LaunchModule() override {
    ReserveRendererGuestMemory();
    if (!prewarm_dialog_) {
      if (banjo::renut_gpu::Active() && REXCVAR_GET(me2nx_startup_prewarm) &&
          REXCVAR_GET(me2nx_startup_prewarm_background)) {
        prewarm_worker_ = std::thread([] {
          banjo::renut_gpu::OnBackgroundThreadStart("shader preparation (background)");
          const auto t0 = std::chrono::steady_clock::now();
          uint32_t total = 0, compiled = 0, failed = 0, done = 0;
          renut::gpu::PrewarmShaders([&](uint32_t d, uint32_t n, uint32_t c, uint32_t f) {
            done = d, total = n, compiled = c, failed = f;
          });
          REXLOG_INFO("[me2nx-prewarm] background preparation: {} of {} shaders in {:.1f} s, {} compiled now, {} failed",
                      done, total, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(),
                      compiled, failed);
        });
      }
      ReXApp::LaunchModule();
      return;
    }
    REXLOG_INFO("[me2nx-prewarm] Preparing shaders before guest launch");
    window()->RequestPresenterUIPaintFromUIThread();
    prewarm_worker_ = std::thread([this] {
      renut::gpu::PrewarmShaders([](uint32_t done, uint32_t total, uint32_t compiled, uint32_t failed) {
        g_shader_prewarm.total.store(total);
        g_shader_prewarm.compiled.store(compiled);
        g_shader_prewarm.failed.store(failed);
        g_shader_prewarm.done.store(done);
      });
      renut::gpu::PreparePipelines([this](uint32_t done, uint32_t total) {
        g_shader_prewarm.pipelines.store(total);
        g_shader_prewarm.pipelines_done.store(done);
        return !prewarm_stop_.load(std::memory_order_acquire);
      });
      g_shader_prewarm.finished.store(true);
      for (int i = 0; i < 10; ++i) {
        if (prewarm_stop_.load(std::memory_order_acquire)) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      app_context().CallInUIThreadDeferred([this] {
        if (closing_) return;
        REXLOG_INFO("[me2nx-prewarm] Shaders ready: {} of {}, {} compiled now, {} failed; launching game",
                    g_shader_prewarm.done.load(), g_shader_prewarm.total.load(), g_shader_prewarm.compiled.load(),
                    g_shader_prewarm.failed.load());
        prewarm_dialog_.reset();
        ReXApp::LaunchModule();
      });
    });
  }

  bool OnWindowCloseRequested() override {
    closing_ = true;
    prewarm_stop_.store(true, std::memory_order_release);
    return true;
  }
#else
  void LaunchModule() override {
    ReserveRendererGuestMemory();
    ReXApp::LaunchModule();
  }
#endif

  std::unique_ptr<rex::ui::ImmediateDrawer> OnCreateImmediateDrawer() override {
    if (banjo::renut_gpu::Active()) return renut::gpu::CreateOverlayDrawer();
    return ReXApp::OnCreateImmediateDrawer();
  }

  void OnWindowPixelSizeChanged(uint32_t width, uint32_t height) override {
    ReXApp::OnWindowPixelSizeChanged(width, height);
    if (banjo::renut_gpu::Active()) renut::gpu::OnWindowResized();
  }

  std::optional<rex::PathConfig> OnFinalizePaths(const rex::PathConfig& defaults,
                                                 std::function<void(rex::PathConfig)> resume) override {
    if (banjo::renut_gpu::Active() && !renut::gpu::StartRenderer(app_context(), [this] { return imgui_drawer(); })) {
      throw std::runtime_error("ME2: failed to start the Renut graphics backend");
    }
    return ReXApp::OnFinalizePaths(defaults, std::move(resume));
  }

  void OnPostSetup() override {
    // Saves in the Switch's save data of the user picked at launch (HOME-menu forwarder only), before the game first
    // looks for them.
    me2nx::switch_save::Setup(runtime());
    sa2::enh::StartReport();
    sa2::render::RegisterKeys();
    if (banjo::renut_gpu::Active()) {
      sa2::capture::StartWithSource([](rex::ui::RawImage& image) { return renut::gpu::CaptureFrame(image); });
    }
#if REX_PLATFORM_SWITCH
    sa2::pgo::Start();  // PGO-instrumented builds only (ME2NX_PGO=generate); nothing otherwise
#endif
    const auto path = rex::cvar::Query<std::string>("perf_log_csv");
    if (path.empty()) return;
#if defined(REXGLUE_ENABLE_PERF_COUNTERS)
    rex::perf::SetCsvLogPath(path);
    REXLOG_INFO("perf: per-frame counters written to {}", path);
#else
    REXLOG_WARN("perf: perf_log_csv ignored, this build has no perf counters (Release)");
#endif
  }

#if REX_PLATFORM_SWITCH
  // The HOME menu: the game is often closed from there without exiting.
  void OnWindowFocusChanged(bool focused) override {
    if (focused) return;
    sa2::pgo::DumpNow();
    me2nx::switch_save::CommitPending();
  }
#endif

  void OnShutdown() override {
    me2nx::switch_save::Shutdown();
#if REX_PLATFORM_SWITCH
    sa2::pgo::Stop();
    // The background preparation uses the device: it stops (after its current shader) before the renderer goes.
    renut::gpu::CancelShaderPrewarm();
    closing_ = true;
    prewarm_stop_.store(true, std::memory_order_release);
    if (prewarm_worker_.joinable()) prewarm_worker_.join();
    prewarm_dialog_.reset();
    me2nx::options::Uninstall();
#endif
    sa2::capture::Stop();
    if (banjo::renut_gpu::Active()) renut::gpu::ShutdownRenderer();
  }

  // Without --game_data_root, look for game_root/ or assets/game_root/ next to the executable or in a parent folder.
  void OnConfigurePaths(rex::PathConfig& paths) override {
    if (!paths.game_data_root.empty()) return;
    std::error_code ec;
    const auto folder = rex::filesystem::GetExecutableFolder();
    if (folder.empty()) return;
    for (auto candidate = folder; !candidate.empty(); candidate = candidate.parent_path()) {
      for (const auto& sub : {std::filesystem::path("game_root"), std::filesystem::path("assets") / "game_root"}) {
        if (std::filesystem::is_regular_file(candidate / sub / "default.xex", ec)) {
          paths.game_data_root = candidate / sub;
          return;
        }
      }
      if (candidate == candidate.parent_path()) break;
    }
  }

#if REX_PLATFORM_SWITCH
 private:
  std::unique_ptr<Me2nxShaderPrewarmDialog> prewarm_dialog_;
  std::thread prewarm_worker_;
  std::atomic<bool> prewarm_stop_{false};
  bool closing_ = false;
#endif
};

REX_DEFINE_APP(me2, Me2nxApp::Create)
