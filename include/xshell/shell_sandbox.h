#pragma once

// The shell runs in a Capsicum sandbox like the apps (review #5): it decodes
// what apps and the network hand it (icons, notifications, window titles,
// names of Wi-Fi networks and Bluetooth devices), so a bug there must not
// reach the user's files or start programs. What it still needs is here:
//
//  - a launcher: a process forked before anything else, outside the sandbox,
//    that starts installed apps (and only those) for the shell and tells it
//    when they exit;
//  - its own state folder, ~/.local/state/freebsdx/shell, read and written
//    through a folder handle that reaches nothing else;
//  - read-only access to the file system by path, for the file chooser, file
//    search and wallpaper rotation: they list and read, never write or run.
//
// Without the sandbox (FBX_NO_SANDBOX=1, or before it starts) the same calls
// work the same way.

#include "xshell/app_discovery.h"

#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <utility>
#include <vector>

namespace fbx::xshell::sandbox {

// Fork the launcher. Call first thing in main(), while the shell has one
// thread (the child runs ordinary code until it execs an app). False if it
// couldn't; launch() then fails.
bool startLauncher() noexcept;

// Start the installed app whose executable is `exec_path` (as app discovery
// gives it), with `--open file_path` when that isn't empty. The launcher
// refuses anything else. Returns the app's pid, or -1.
pid_t launch(const std::string& exec_path, const std::string& file_path) noexcept;
// The same, as it was in the last session: `--again`, and `--open` for each file it had.
pid_t launchAgain(const std::string& exec_path, const std::vector<std::string>& files) noexcept;
// The second screen's taskbar: this program again, with --second-bar.
pid_t launchSecondBar() noexcept;
// (What both send: the request, then its "P<pid>" waited for.)
pid_t ask(const std::string& request) noexcept;
// The apps there are now, looked for again by the launcher, which starts these from now on
// (one was installed or removed). Without their file types. Nothing: it didn't answer.
std::optional<std::vector<AppMetadata>> appsNow() noexcept;

// Apps the launcher started that have exited since the last call. Never blocks.
struct Exit {
    pid_t pid = 0;
    int status = 0;            // (its wait status)
    bool no_memory = false;    // the system ended it, as memory had run out
};
std::vector<Exit> exited() noexcept;

// Whether the kernel's messages say that it ended process `pid` for want of memory.
bool endedForMemory(std::string_view messages, pid_t pid) noexcept;

// Open the state folder (moving ~/.freebsdx-<name> files into it, once) and
// the read-only root. Call before the sandbox starts (the shell's on_init).
void openFolders() noexcept;

// The state file `name` ("recent-files"), whole; "" if there is none.
std::string readState(std::string_view name) noexcept;
// Replace the state file `name` with `data` (written beside it, then renamed).
bool writeState(std::string_view name, std::string_view data) noexcept;
// The state file `name`'s path, for a program the shell starts (the shell itself
// reaches it only through readState/writeState); "" without a state folder.
std::string statePath(std::string_view name) noexcept;

// Read-only file system access by absolute path.
struct Entry {
    std::string name;
    bool is_dir = false;
    bool is_file = false;
    bool is_link = false;      // (is_dir, is_file: what it leads to)
};
// The entries of folder `dir` (no "." or ".."); false if it can't be read.
bool list(const std::string& dir, std::vector<Entry>& out) noexcept;
bool exists(const std::string& path) noexcept;
bool isDir(const std::string& path) noexcept;
// The folders in `dir` that are drives of their own: what's mounted there.
std::vector<std::string> drivesIn(const std::string& dir) noexcept;
// The file, for reading, or -1: the caller closes it.
[[nodiscard]] int openFile(const std::string& path) noexcept;
// The disk `path` is on: where it's mounted and how full it is, in percent; -1 if that can't be told.
struct Room { std::string mounted; int used = -1; };
[[nodiscard]] Room roomAt(const std::string& path) noexcept;

// The environment an app is started with: ours, the user's overrides
// (Settings → Environment), the session's two variables and `extra`
// ("KEY=value"), which win. XAPP_ID is never inherited.
std::vector<std::string> childEnv(const std::vector<std::string>& extra = {});

}  // namespace fbx::xshell::sandbox
