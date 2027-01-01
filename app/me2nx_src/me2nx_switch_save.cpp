// Mass Effect - saves in the Switch's own save data, per user.
//
// From DAO-NX (Lazarus's me2_switch_save.cpp), with ME2-NX's names (me2nx_* cvars, the "me2save" device) and ME2-NX's
// forwarder title ID 014D45324E580000 ("ME2NX"). Its history as written for Mass Effect 2 follows.
//
// 2026-11-01 (user): the saves move from the SD card (<user_data_root>/<xuid>/<title id>/00000001/...) into the save
// data the console keeps for each user of the HOME-menu forwarder's title (tools/nx/build_me2_forwarder.sh: its NACP
// declares the save data and asks for a user at launch). They show up in System Settings -> Data Management and in
// JKSV / Checkpoint; a crash in the middle of saving leaves the previous save, because nothing reaches the console's
// storage before a commit.
//
// Only when the game runs under the forwarder's title ID (me2nx_switch_save_title_id): from hbmenu the process has no
// title of its own, and under title takeover it has another game's, whose save data must not be touched; the saves
// then stay on the SD card as before.
//
// What moves: saved games (content type 1, with their headers) and the per-game profile settings. DLC (type 2) and the
// rest of the user data (shader cache, achievements) stay on the SD card. The SDK's ContentManager routes the paths
// (SetSavedGameRoot) and calls back after each write (container closed, header, thumbnail, delete, profile setting):
// the save data is committed a second after that, by a thread of its own (see "Commits" below). A commit fails while a
// file is still open for writing; it is then tried again every second for a minute, at the next write, and when the
// game loses focus.
//
// First start: with me2nx_switch_save_copy_sd the saves already on the SD card are copied in (files that are not there
// yet; the SD copies stay as a backup), then a marker (.from_sd) keeps it from happening again.
#include "me2nx_switch_save.h"

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/platform.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xam/content_manager.h>

#include "renut_engine/gpu/banjo_renut_tuning.h"  // StartLongLivedThread

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

REXCVAR_DEFINE_BOOL(me2nx_switch_save, true, "ME2",
                    "Switch: saves in the console's save data of the user picked at launch (HOME-menu forwarder only); "
                    "false = on the SD card as before")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_STRING(me2nx_switch_save_title_id, "014D45324E580000", "ME2",
                      "Switch: the forwarder's title ID, owner of the save data (other titles keep the SD saves)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(me2nx_switch_save_copy_sd, true, "ME2",
                    "Switch: on the first start, copy the saves from the SD card into the console's save data (the SD "
                    "copies stay)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if REX_PLATFORM_SWITCH
#include <switch.h>
#endif

namespace me2nx::switch_save {

#if REX_PLATFORM_SWITCH
namespace {

constexpr char kDevice[] = "me2save";
constexpr char kRoot[] = "me2save:/";
constexpr char kMarker[] = "me2save:/.from_sd";
// The same sizes as the forwarder's NACP (tools/nx/build_me2_forwarder.sh), for a save data this code has to create.
// The journal bounds what can be written between two commits.
// ME1-NX (2026-12-30): 128 MB, DAO-NX had 64: Mass Effect's saves are Unreal packages with the whole world's state, not
// DAO's ~30 KB files, and save data cannot be made larger here once it exists.
constexpr s64 kSaveSize = 128ll << 20;
constexpr s64 kJournalSize = 32ll << 20;

// Commits (ME1-NX, 2026-12-30). A commit takes 40 to 370 ms, and Mass Effect saves on its main thread: an autosave is
// two containers (the save, then the gamer profile), and four commits held the game for 250 ms and more. They are made
// by a thread of their own now, once the game has finished: kAfterWrite after a container was closed, and not between
// its creation and its end (kAfterHeader), so a crash in the middle leaves the previous save whole.
using Clock = std::chrono::steady_clock;
constexpr auto kAfterWrite = std::chrono::milliseconds(1000);
constexpr auto kAfterHeader = std::chrono::milliseconds(5000);
constexpr auto kRetry = std::chrono::milliseconds(1000);
constexpr uint32_t kMostTries = 60;

std::mutex g_commit_mutex;  // held for the length of a commit: never taken by the game's thread
std::mutex g_mutex;         // the state below, held for moments
std::condition_variable g_cv;
bool g_mounted = false;
bool g_pending = false;   // something was written that is not committed
bool g_stop = false;
uint32_t g_tries = 0;     // commits that failed since the last write
Clock::time_point g_due;  // when the thread commits

bool CommitNow(const char* what) {
  std::lock_guard<std::mutex> commit(g_commit_mutex);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_mounted || !g_pending) return true;
    g_pending = false;  // a write from here on asks for another commit
  }
  const auto start = Clock::now();
  rex::filesystem::FlushTimestampStore();
  const Result rc = fsdevCommitDevice(kDevice);
  const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
  std::lock_guard<std::mutex> lock(g_mutex);
  if (R_SUCCEEDED(rc)) {
    REXLOG_INFO("[switch-save] committed in {:.0f} ms ({}{})", ms, what, g_tries ? ", after an earlier failure" : "");
    g_tries = 0;
    return true;
  }
  // A file still open for writing: again in a second, for a minute; the next write starts anew.
  if (g_tries++ == 0) REXLOG_WARN("[switch-save] commit ({}) failed (0x{:X}); tried again", what, rc);
  if (g_tries == kMostTries)
    REXLOG_ERROR("[switch-save] still not committed after a minute; tried again at the next save");
  if (!g_pending) g_due = Clock::now() + kRetry;
  g_pending = true;
  return false;
}

// The thread of the commits, started with the save data and never ended (libnx has no pthread_detach).
void CommitThread() {
  std::unique_lock<std::mutex> lock(g_mutex);
  for (;;) {
    g_cv.wait(lock, [] { return (g_pending && g_tries < kMostTries) || g_stop; });
    if (g_stop) return;
    const auto now = Clock::now();
    if (now < g_due) {
      g_cv.wait_for(lock, g_due - now);  // the time may have moved: looked at again
      continue;
    }
    lock.unlock();
    CommitNow("after a save");
    lock.lock();
  }
}

void Written(const char* what) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pending = true;
    g_tries = 0;
    g_due = Clock::now() + (std::strcmp(what, "header") == 0 ? Clock::duration(kAfterHeader) : Clock::duration(kAfterWrite));
  }
  g_cv.notify_one();
}

std::string Trimmed(std::string s) {
  std::erase(s, '"');  // string cvars can come back quoted
  while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
  return s;
}

std::string Nickname(AccountUid uid) {
  AccountProfile profile;
  if (R_FAILED(accountGetProfile(&profile, uid))) return "?";
  AccountProfileBase base{};
  AccountUserData data{};
  std::string name = "?";
  if (R_SUCCEEDED(accountProfileGet(&profile, &data, &base))) name.assign(base.nickname, strnlen(base.nickname, sizeof(base.nickname)));
  accountProfileClose(&profile);
  return name;
}

// The user picked on the HOME menu before the launch (the forwarder's NACP asks for one); without one (an older
// forwarder), the user selection screen.
bool PickUser(AccountUid* uid, std::string* nickname) {
  *uid = {};
  if (R_FAILED(accountInitialize(AccountServiceType_Application))) {
    REXLOG_WARN("[switch-save] account service not available");
    return false;
  }
  if (R_FAILED(accountGetPreselectedUser(uid)) || !accountUidIsValid(uid)) {
    *uid = {};
    PselUserSelectionSettings settings{};
    const Result rc = pselShowUserSelector(uid, &settings);
    if (R_FAILED(rc) || !accountUidIsValid(uid)) {
      REXLOG_WARN("[switch-save] no user picked (0x{:X})", rc);
      accountExit();
      return false;
    }
  }
  *nickname = Nickname(*uid);
  accountExit();
  return true;
}

bool Mount(u64 title, AccountUid uid) {
  Result rc = fsdevMountSaveData(kDevice, title, uid);
  if (R_SUCCEEDED(rc)) return true;
  // Not created yet (the HOME menu does not create it): as JKSV / Checkpoint do.
  FsSaveDataAttribute attr{};
  attr.application_id = title;
  attr.uid = uid;
  attr.save_data_type = FsSaveDataType_Account;
  FsSaveDataCreationInfo info{};
  info.save_data_size = kSaveSize;
  info.journal_size = kJournalSize;
  info.available_size = 0x4000;
  info.owner_id = title;
  info.save_data_space_id = FsSaveDataSpaceId_User;
  FsSaveDataMetaInfo meta{};
  meta.size = 0x40060;
  meta.type = FsSaveDataMetaType_Thumbnail;
  const Result created = fsCreateSaveDataFileSystem(&attr, &info, &meta);
  rc = fsdevMountSaveData(kDevice, title, uid);
  if (R_FAILED(rc)) {
    REXLOG_WARN("[switch-save] save data of {:016X} not mounted (0x{:X}; create 0x{:X})", title, rc, created);
    return false;
  }
  REXLOG_INFO("[switch-save] save data of {:016X} created ({} MB, journal {} MB)", title, kSaveSize >> 20,
              kJournalSize >> 20);
  return true;
}

// A write, read back, and commit: the save data works before the game is pointed at it.
bool Probe() {
  const char* path = "me2save:/.probe";
  bool ok = false;
  if (std::FILE* f = std::fopen(path, "wb")) {
    ok = std::fwrite("me2", 1, 3, f) == 3;
    ok = std::fclose(f) == 0 && ok;
  }
  char back[4] = {};
  if (std::FILE* f = ok ? std::fopen(path, "rb") : nullptr) {
    ok = std::fread(back, 1, 3, f) == 3 && std::string(back, 3) == "me2";
    std::fclose(f);
  } else {
    ok = false;
  }
  std::remove(path);
  return ok && R_SUCCEEDED(fsdevCommitDevice(kDevice));
}

struct CopyCount {
  uint32_t files = 0, skipped = 0, failed = 0;
  uint64_t bytes = 0, since_commit = 0;
};

bool CopyFile(const std::filesystem::path& from, const std::filesystem::path& to, CopyCount& n) {
  std::FILE* in = rex::filesystem::OpenFile(from, "rb");
  if (!in) return false;
  std::FILE* out = rex::filesystem::OpenFile(to, "wb");
  if (!out) {
    std::fclose(in);
    return false;
  }
  std::vector<uint8_t> buffer(64 * 1024);
  bool ok = true;
  for (;;) {
    const size_t got = std::fread(buffer.data(), 1, buffer.size(), in);
    if (got == 0) break;
    if (std::fwrite(buffer.data(), 1, got, out) != got) {
      ok = false;
      break;
    }
    n.bytes += got;
    n.since_commit += got;
  }
  ok = !std::ferror(in) && ok;
  std::fclose(in);
  ok = std::fclose(out) == 0 && ok;
  return ok;
}

void CopyTree(const std::filesystem::path& from, const std::filesystem::path& to, CopyCount& n) {
  std::error_code ec;
  if (!std::filesystem::is_directory(from, ec)) return;
  std::filesystem::create_directories(to, ec);
  for (const auto& f : rex::filesystem::ListFiles(from)) {
    if (f.type == rex::filesystem::FileInfo::Type::kDirectory) {
      CopyTree(from / f.name, to / f.name, n);
      continue;
    }
    if (std::filesystem::exists(to / f.name, ec)) {
      ++n.skipped;
      continue;
    }
    if (CopyFile(from / f.name, to / f.name, n)) {
      ++n.files;
    } else {
      ++n.failed;
      REXLOG_WARN("[switch-save] could not copy {}", rex::path_to_utf8(from / f.name));
    }
    // The journal holds what is written between two commits.
    if (n.since_commit > (8u << 20)) {
      fsdevCommitDevice(kDevice);
      n.since_commit = 0;
    }
  }
}

bool IsHex(const std::string& s, size_t length) {
  if (s.size() != length) return false;
  for (const char c : s)
    if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

// The SD saves: <root>/<xuid>/<title>/00000001 and .../Headers/00000001, and <root>/<title>/profile.
void CopyFromSd(const std::filesystem::path& sd) {
  CopyCount n;
  const std::filesystem::path save(kRoot);
  for (const auto& top : rex::filesystem::ListFiles(sd)) {
    if (top.type != rex::filesystem::FileInfo::Type::kDirectory) continue;
    const std::string name = rex::path_to_utf8(top.name);
    if (IsHex(name, 16)) {
      for (const auto& title : rex::filesystem::ListFiles(sd / top.name)) {
        if (title.type != rex::filesystem::FileInfo::Type::kDirectory || !IsHex(rex::path_to_utf8(title.name), 8))
          continue;
        const auto from = sd / top.name / title.name;
        const auto to = save / top.name / title.name;
        CopyTree(from / "00000001", to / "00000001", n);
        CopyTree(from / "Headers" / "00000001", to / "Headers" / "00000001", n);
      }
    } else if (IsHex(name, 8)) {
      CopyTree(sd / top.name / "profile", save / top.name / "profile", n);
    }
  }
  if (std::FILE* f = std::fopen(kMarker, "wb")) {
    const std::string text = "copied from " + rex::path_to_utf8(sd) + "\n";
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
  }
  const Result rc = fsdevCommitDevice(kDevice);
  REXLOG_INFO("[switch-save] first start: {} file(s), {} KB copied from {} ({} already there, {} failed; commit 0x{:X}). "
              "The SD copies are left as they are.",
              n.files, n.bytes >> 10, rex::path_to_utf8(sd), n.skipped, n.failed, rc);
}

}  // namespace

void Setup(rex::Runtime* runtime) {
  auto* kernel = runtime ? runtime->kernel_state() : nullptr;
  auto* content = kernel ? kernel->content_manager() : nullptr;
  if (!content || !REXCVAR_GET(me2nx_switch_save)) return;
  const std::string wanted_text = Trimmed(REXCVAR_GET(me2nx_switch_save_title_id));
  const u64 wanted = std::strtoull(wanted_text.c_str(), nullptr, 16);
  u64 program = 0;
  svcGetInfo(&program, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
  const AppletType type = appletGetAppletType();
  if (wanted == 0 || program != wanted ||
      (type != AppletType_Application && type != AppletType_SystemApplication)) {
    REXLOG_INFO("[switch-save] saves on the SD card in {} (running as {:016X}, applet type {}; the console's save data "
                "is used under the forwarder {:016X})",
                rex::path_to_utf8(content->root_path()), program, int(type), wanted);
    return;
  }
  AccountUid uid;
  std::string nickname;
  if (!PickUser(&uid, &nickname) || !Mount(program, uid)) {
    REXLOG_WARN("[switch-save] saves on the SD card in {}", rex::path_to_utf8(content->root_path()));
    return;
  }
  if (!Probe()) {
    REXLOG_ERROR("[switch-save] the save data does not take a write; saves on the SD card in {}",
                 rex::path_to_utf8(content->root_path()));
    fsdevUnmountDevice(kDevice);
    return;
  }
  std::error_code ec;
  if (REXCVAR_GET(me2nx_switch_save_copy_sd) && !std::filesystem::exists(kMarker, ec))
    CopyFromSd(content->root_path());
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_mounted = true;
  }
  // dunwall-nx (2026-11-10): the save data's file system keeps no file times (stat gives 0: the saves showed
  // 1970-01-01); they are kept in a file of the save data, committed with the saves.
  rex::filesystem::SetTimestampStore(kRoot, std::string(kRoot) + ".rex_times");
  banjo::renut_gpu::StartLongLivedThread(&CommitThread, 128u << 10);
  content->SetSavedGameRoot(kRoot, Written);
  REXLOG_INFO("[switch-save] saves of '{}' in the console's save data of {:016X}", nickname, program);
}

void CommitPending() { CommitNow("focus lost"); }

void Shutdown() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_stop = true;
  }
  g_cv.notify_all();
  CommitNow("shutdown");
}

#else

void Setup(rex::Runtime*) {}
void CommitPending() {}
void Shutdown() {}

#endif

}  // namespace me2nx::switch_save
