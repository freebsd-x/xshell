// What the launcher lists: only apps whose program can run. (2026-12-17: the Installer was
// listed from an old copy left in its bundle, and clicking it did nothing but say it had
// crashed. LIVE-CHECKLIST, "What went wrong in use".)
#include "xshell/app_discovery.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;
using fbx::xshell::AppDiscoveryService;

namespace {

// A bundle <Name>.xapp whose manifest names bin/<program>.
fs::path bundle(const fs::path& apps, const std::string& name, const std::string& program) {
    const fs::path b = apps / (name + ".xapp");
    fs::create_directories(b / "bin");
    std::ofstream(b / "manifest.json") << "{\"name\": \"" << name << "\", \"identifier\": \"com.test." << program
                                       << "\", \"executable\": \"bin/" << program << "\"}";
    return b;
}

void program(const fs::path& at, fs::perms mode) {
    std::ofstream(at) << "#!/bin/sh\nexit 0\n";
    fs::permissions(at, mode);
}

std::vector<std::string> names(const std::vector<fbx::xshell::AppMetadata>& apps) {
    std::vector<std::string> n;
    for (const auto& a : apps) n.push_back(a.name);
    std::sort(n.begin(), n.end());
    return n;
}

}  // namespace

TEST(AppDiscovery, OnlyAppsThatCanStartAreListed) {
    char dir[] = "/tmp/fbx-appdisc.XXXXXX";
    ASSERT_NE(::mkdtemp(dir), nullptr);
    const fs::path apps = dir;
    // (Program names no build folder has, so only the bundle's own copy can be found.)
    const fs::path ok = bundle(apps, "Ready", "zzfbx_ready");
    program(ok / "bin/zzfbx_ready", fs::perms::owner_all | fs::perms::group_read | fs::perms::others_read);
    bundle(apps, "NotBuilt", "zzfbx_notbuilt");                          // no program at all
    const fs::path plain = bundle(apps, "NoExec", "zzfbx_noexec");       // a copy that can't be run
    program(plain / "bin/zzfbx_noexec", fs::perms::owner_read | fs::perms::owner_write);
    const fs::path folder = bundle(apps, "Folder", "zzfbx_folder");     // a folder by its name
    fs::create_directories(folder / "bin/zzfbx_folder");
    fs::create_directories(apps / "NotABundle" / "bin");                // not an .xapp

    const auto found = AppDiscoveryService::discoverApps(apps.string());
    EXPECT_EQ(names(found), std::vector<std::string>{"Ready"});
    ASSERT_EQ(found.size(), 1u);
    EXPECT_EQ(fs::path(found[0].executable_path), ok / "bin/zzfbx_ready");
    EXPECT_EQ(found[0].identifier, "com.test.zzfbx_ready");

    // Its program taken away (an uninstall half done): no longer listed.
    fs::remove(ok / "bin/zzfbx_ready");
    EXPECT_TRUE(AppDiscoveryService::discoverApps(apps.string()).empty());
    fs::remove_all(apps);
}

// The installer is for the live stick only: its manifest names the stick's mark.
TEST(AppDiscovery, OnlyWithItsMark) {
    char dir[] = "/tmp/fbx-appdisc.XXXXXX";
    ASSERT_NE(::mkdtemp(dir), nullptr);
    const fs::path apps = dir, mark = apps / "live-mark", b = apps / "Stick.xapp";
    fs::create_directories(b / "bin");
    std::ofstream(b / "manifest.json") << "{\"name\": \"Stick\", \"executable\": \"bin/zzfbx_stick\", \"only_with\": \""
                                       << mark.string() << "\"}";
    program(b / "bin/zzfbx_stick", fs::perms::owner_all);
    EXPECT_TRUE(AppDiscoveryService::discoverApps(apps.string()).empty());
    std::ofstream(mark) << "";
    EXPECT_EQ(names(AppDiscoveryService::discoverApps(apps.string())), std::vector<std::string>{"Stick"});
    EXPECT_FALSE(AppDiscoveryService::discoverApps(apps.string())[0].opens_at_sign_in);
    // Opened at sign-in when it asks, which only an app with a mark may.
    std::ofstream(b / "manifest.json") << "{\"name\": \"Stick\", \"executable\": \"bin/zzfbx_stick\", \"only_with\": \""
                                       << mark.string() << "\", \"opens\": \"at-sign-in\"}";
    EXPECT_TRUE(AppDiscoveryService::discoverApps(apps.string())[0].opens_at_sign_in);
    std::ofstream(b / "manifest.json") << "{\"name\": \"Stick\", \"executable\": \"bin/zzfbx_stick\", \"opens\": \"at-sign-in\"}";
    EXPECT_FALSE(AppDiscoveryService::discoverApps(apps.string())[0].opens_at_sign_in);
    fs::remove_all(apps);
}

// An app in the person's own folder is never taken for one of the system's: anything they
// run can write there, and the shell starts Files and Terminal by their identifiers.
TEST(AppDiscovery, ThePersonsAppIsNotTheSystems) {
    const fs::path data = fs::temp_directory_path() / ("fbx-disc-own-" + std::to_string(::getpid()));
    fs::remove_all(data);
    const char* before = std::getenv("XDG_DATA_HOME");
    const std::string was = before ? before : "";
    ::setenv("XDG_DATA_HOME", data.c_str(), 1);
    const fs::path own = data / "freebsdx" / "apps";
    const auto with = [](const fs::path& apps, const std::string& name, const std::string& id) {
        const fs::path b = bundle(apps, name, "tool");
        std::ofstream(b / "manifest.json") << "{\"name\": \"" << name << "\", \"identifier\": \"" << id
                                           << "\", \"executable\": \"bin/tool\"}";
        program(b / "bin" / "tool", fs::perms::owner_all);
    };
    with(own, "Files", "com.freebsdx.files");
    with(own, "Mine", "org.example.mine");
    EXPECT_EQ(names(AppDiscoveryService::discoverApps(own.string())), std::vector<std::string>{"Mine"});
    // (By another spelling of the same folder too.)
    EXPECT_EQ(names(AppDiscoveryService::discoverApps((own / "." / "").string())), std::vector<std::string>{"Mine"});

    // The same two in a folder of the system's: both listed.
    const fs::path sys = data / "system";
    with(sys, "Files", "com.freebsdx.files");
    with(sys, "Mine", "org.example.mine");
    EXPECT_EQ(names(AppDiscoveryService::discoverApps(sys.string())), (std::vector<std::string>{"Files", "Mine"}));

    if (before) ::setenv("XDG_DATA_HOME", was.c_str(), 1); else ::unsetenv("XDG_DATA_HOME");
    fs::remove_all(data);
}

TEST(AppDiscovery, NoFolderNoApps) {
    EXPECT_TRUE(AppDiscoveryService::discoverApps("/nonexistent/fbx-apps").empty());
}
