// The shell's way out of its sandbox (shell_sandbox.h): the launcher starts
// installed apps and nothing else, state files live in their own folder (old
// ~/.freebsdx-* files move there), and the file system reads by path.
#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

#include "xshell/shell_sandbox.h"

namespace sb = fbx::xshell::sandbox;
namespace fs = std::filesystem;

namespace {

std::string slurp(const fs::path& p) {
    std::ifstream f(p);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// A scratch folder holding one app bundle, ./apps/Echo.xapp, whose program
// writes its XAPP_ID and arguments to $ECHO_OUT and exits 3.
struct Scratch {
    fs::path dir;
    Scratch() {
        char t[] = "/tmp/shell-sandbox-XXXXXX";
        dir = ::mkdtemp(t);
        fs::create_directories(dir / "apps/Echo.xapp/bin");
        std::ofstream(dir / "apps/Echo.xapp/manifest.json")
            << R"({"name": "Echo", "identifier": "com.test.echo", "executable": "bin/echoapp"})";
        const fs::path prog = dir / "apps/Echo.xapp/bin/echoapp";
        std::ofstream(prog) << "#!/bin/sh\necho \"$XAPP_ID $*\" > \"$ECHO_OUT\"\nexit 3\n";
        fs::permissions(prog, fs::perms::owner_all);
        ::setenv("ECHO_OUT", (dir / "out.txt").c_str(), 1);
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

}  // namespace

// One process, one launcher: startLauncher() is called once, here.
TEST(ShellSandbox, LauncherStartsOnlyInstalledApps) {
    Scratch s;
    const fs::path cwd = fs::current_path();
    fs::current_path(s.dir);                     // discovery reads ./apps
    ASSERT_TRUE(sb::startLauncher());
    fs::current_path(cwd);

    const std::string app = "./apps/Echo.xapp/bin/echoapp";
    const pid_t pid = sb::launch(app, "/some/file.txt");
    ASSERT_GT(pid, 0);

    // Its exit comes back from the launcher, with its status.
    int status = -1;
    for (int i = 0; i < 100 && status < 0; ++i) {
        for (auto [p, st] : sb::exited())
            if (p == pid) status = st;
        if (status < 0) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_GE(status, 0) << "no exit reported";
    EXPECT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 3);
    EXPECT_EQ(slurp(s.dir / "out.txt"), "com.test.echo --open /some/file.txt\n");

    // Anything that isn't an installed app is refused, and so is a file
    // argument that would read as an option.
    EXPECT_EQ(sb::launch("/bin/sh", ""), -1);
    EXPECT_EQ(sb::launch("./apps/Echo.xapp/bin/../bin/echoapp", ""), -1);
    EXPECT_EQ(sb::launch(app, "-rf"), -1);
}

// One process, one set of folders: openFolders() is called once, here.
TEST(ShellSandbox, StateFolderAndReadingByPath) {
    Scratch s;
    const fs::path home = s.dir / "home";
    fs::create_directories(home);
    std::ofstream(home / ".freebsdx-recent-files") << "a|/x/a\n";
    ::setenv("HOME", home.c_str(), 1);
    ::unsetenv("XDG_STATE_HOME");
    sb::openFolders();

    // An old ~/.freebsdx-<name> file moved into the state folder.
    EXPECT_EQ(sb::readState("recent-files"), "a|/x/a\n");
    EXPECT_FALSE(fs::exists(home / ".freebsdx-recent-files"));
    EXPECT_TRUE(fs::exists(home / ".local/state/freebsdx/shell/recent-files"));
    EXPECT_EQ(fs::status(home / ".local/state/freebsdx/shell").permissions() & fs::perms::all,
              fs::perms::owner_all);

    EXPECT_TRUE(sb::writeState("keymap", "us\n"));
    EXPECT_EQ(sb::readState("keymap"), "us\n");
    EXPECT_EQ(sb::readState("no-such-state"), "");

    // Reading by absolute path goes through the root handle.
    std::vector<sb::Entry> entries;
    ASSERT_TRUE(sb::list(s.dir.string() + "/apps/Echo.xapp", entries));
    bool saw_bin = false, saw_manifest = false;
    for (const auto& e : entries) {
        if (e.name == "bin") saw_bin = e.is_dir;
        if (e.name == "manifest.json") saw_manifest = e.is_file;
    }
    EXPECT_TRUE(saw_bin);
    EXPECT_TRUE(saw_manifest);
    EXPECT_TRUE(sb::exists(s.dir.string() + "/apps/Echo.xapp/manifest.json"));
    EXPECT_TRUE(sb::isDir(s.dir.string() + "/apps"));
    EXPECT_FALSE(sb::exists(s.dir.string() + "/nothing-here"));
    EXPECT_FALSE(sb::list(s.dir.string() + "/nothing-here", entries));
}
