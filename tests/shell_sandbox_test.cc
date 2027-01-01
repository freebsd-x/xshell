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
        for (const auto& e : sb::exited())
            if (e.pid == pid) { status = e.status; EXPECT_FALSE(e.no_memory); }
        if (status < 0) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    ASSERT_GE(status, 0) << "no exit reported";
    EXPECT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 3);
    EXPECT_EQ(slurp(s.dir / "out.txt"), "com.test.echo --open /some/file.txt\n");

    // As it was in the last session: each file it had.
    fs::remove(s.dir / "out.txt");
    ASSERT_GT(sb::launchAgain(app, {"/a b.txt", "/c.txt"}), 0);
    for (int i = 0; i < 100 && sb::exited().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(slurp(s.dir / "out.txt"), "com.test.echo --again --open /a b.txt --open /c.txt\n");
    EXPECT_EQ(sb::launchAgain(app, {"/a", "--install"}), -1);
    EXPECT_EQ(sb::launchAgain("/bin/sh", {}), -1);

    // Anything that isn't an installed app is refused, and so is a file
    // argument that would read as an option.
    EXPECT_EQ(sb::launch("/bin/sh", ""), -1);
    EXPECT_EQ(sb::launch("./apps/Echo.xapp/bin/../bin/echoapp", ""), -1);
    EXPECT_EQ(sb::launch(app, "-rf"), -1);

    // One installed now: refused until they're looked for again; then it's listed, and starts.
    // (The launcher's own folder is still the scratch one.)
    fs::copy(s.dir / "apps/Echo.xapp", s.dir / "apps/Later.xapp", fs::copy_options::recursive);
    std::ofstream(s.dir / "apps/Later.xapp/manifest.json")
        << R"({"name": "Later", "identifier": "com.test.later", "executable": "bin/echoapp"})";
    const std::string later = "./apps/Later.xapp/bin/echoapp";
    EXPECT_EQ(sb::launch(later, ""), -1);
    const auto now = sb::appsNow();
    ASSERT_TRUE(now);
    ASSERT_EQ(now->size(), 2u);
    const auto& found = (*now)[(*now)[0].name == "Later" ? 0 : 1];
    EXPECT_EQ(found.identifier, "com.test.later");
    EXPECT_EQ(found.executable_path, later);
    EXPECT_EQ(found.bundle_path, "./apps/Later.xapp");
    EXPECT_GT(sb::launch(later, ""), 0);
    // Removed: not started any more.
    fs::remove_all(s.dir / "apps/Echo.xapp");
    ASSERT_TRUE(sb::appsNow());
    EXPECT_EQ(sb::launch(app, ""), -1);
}

// Told apart from a crash by the kernel's own words.
TEST(ShellSandbox, EndedForWantOfMemory) {
    const std::string said =
        "<3>swap_pager: out of swap space\n"
        "<3>pid 10073 (terminal), jid 0, uid 1001, was killed: failed to reclaim memory\n"
        "<3>pid 511 (files), jid 0, uid 1001, was killed: exceeded maximum CPU limit\n"
        "<6>pid 612 (notes), jid 0, uid 1001: exited on signal 11 (core dumped)\n"
        "<3>pid 700 (maps), jid 0, uid 1001, was killed: a thread waited too long to allocate a page";
    EXPECT_TRUE(sb::endedForMemory(said, 10073));
    EXPECT_TRUE(sb::endedForMemory(said, 700));      // (the last line, without its end)
    EXPECT_FALSE(sb::endedForMemory(said, 511));
    EXPECT_FALSE(sb::endedForMemory(said, 612));
    EXPECT_FALSE(sb::endedForMemory(said, 73));      // (not the end of another's number)
    EXPECT_FALSE(sb::endedForMemory(said, 1007));    // (nor its beginning)
    EXPECT_FALSE(sb::endedForMemory("", 10073));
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
