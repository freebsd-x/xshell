#include "xshell/app_discovery.h"
#include "shared/app_data.h"
#include <cctype>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <unistd.h>
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <string>
#include <string_view>
#ifdef __FreeBSD__
#include <sys/types.h>
#include <sys/sysctl.h>
#endif

// The folder this shell was started from, when it is a FreeBSD-X build or
// install (it holds freebsdx too), or "". Apps are looked for there first: a
// shell from builddir/ starts builddir/'s apps, and an installed shell starts
// the installed ones, which the compositor recognises as its own (it trusts
// binaries next to itself). Without the freebsdx test, a folder such as
// /usr/local/bin could offer an unrelated program that shares an app's name.
static std::filesystem::path ownFolder() {
#ifdef __FreeBSD__
    char path[PATH_MAX] = {};
    size_t len = sizeof(path) - 1;
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
    if (::sysctl(mib, 4, path, &len, nullptr, 0) == 0) {
        const auto dir = std::filesystem::path(path).parent_path();
        std::error_code ec;
        if (std::filesystem::exists(dir / "freebsdx", ec)) return dir;
    }
#endif
    return {};
}

namespace fbx::xshell {

// Extremely simplified JSON parser for the prototype
static std::string getJsonValue(const std::string& json, const std::string& key) {
    std::string search_key = "\"" + key + "\":";
    size_t pos = json.find(search_key);
    if (pos == std::string::npos) return "";

    size_t start = json.find("\"", pos + search_key.length());
    if (start == std::string::npos) return "";

    size_t end = json.find("\"", start + 1);
    if (end == std::string::npos) return "";

    return json.substr(start + 1, end - start - 1);
}

// Extract a JSON string array: "key": ["a", "b", "c"]
static std::vector<std::string> getJsonArray(const std::string& json, const std::string& key) {
    std::vector<std::string> result;
    std::string search = "\"" + key + "\"";
    size_t pos = json.find(search);
    if (pos == std::string::npos) return result;
    size_t bracket = json.find('[', pos + search.size());
    if (bracket == std::string::npos) return result;
    size_t end_bracket = json.find(']', bracket);
    if (end_bracket == std::string::npos) return result;
    std::string arr = json.substr(bracket + 1, end_bracket - bracket - 1);
    size_t i = 0;
    while (i < arr.size()) {
        size_t q1 = arr.find('"', i);
        if (q1 == std::string::npos) break;
        size_t q2 = arr.find('"', q1 + 1);
        if (q2 == std::string::npos) break;
        result.push_back(arr.substr(q1 + 1, q2 - q1 - 1));
        i = q2 + 1;
    }
    return result;
}

std::vector<std::string> AppDiscoveryService::appsFolders() noexcept {
    std::error_code ec;
    const std::filesystem::path own = ownFolder();
    // The system's (installed, or the tree's apps/ from a build folder), then the person's
    // own, there once an app is installed (shared/app_data.h; the compositor's the same).
    const std::string user = fbx::shared::appdata::dataRoot() + "/apps";
    std::vector<std::string> folders;
    if (!own.empty() && std::filesystem::exists(own / ".." / "share" / "freebsdx" / "apps", ec))
        folders.push_back((own / ".." / "share" / "freebsdx" / "apps").lexically_normal().string());
    else
        folders.push_back(std::filesystem::exists("./apps", ec) ? "./apps" : "../apps");
    if (std::filesystem::exists(user, ec)) folders.push_back(user);
    return folders;
}

// The compositor's kReservedIdPrefix (xserver/desktop_services.h).
static constexpr std::string_view kSystemIdPrefix = "com.freebsdx.";

std::vector<AppMetadata> AppDiscoveryService::discoverApps(const std::string& apps_dir) noexcept {
    std::vector<AppMetadata> apps;
    
    try {
        if (!std::filesystem::exists(apps_dir)) {
            std::cerr << "[xshell] Apps directory does not exist: " << apps_dir << std::endl;
            return apps;
        }

        // The person's own folder, which anything they run can write: an app there is never
        // one of the system's, whatever its manifest says (the compositor's rule too,
        // desktop_services.cc). Or it would be started where Files or Terminal is meant.
        std::error_code same_ec;
        const std::string persons_dir = fbx::shared::appdata::dataRoot() + "/apps";
        const bool persons = std::filesystem::equivalent(apps_dir, persons_dir, same_ec);

        for (const auto& entry : std::filesystem::directory_iterator(apps_dir)) {
            if (entry.is_directory() && entry.path().extension() == ".xapp") {
                std::string stem = entry.path().stem().string();

                // A manifest is optional: most bundles ship only a binary + icon.
                // When present it supplies name/identifier/mime; when absent we
                // synthesize a name from the bundle stem so the app still launches.
                std::filesystem::path manifest_path = entry.path() / "manifest.json";
                std::string content;
                if (std::filesystem::exists(manifest_path)) {
                    std::ifstream file(manifest_path);
                    content.assign((std::istreambuf_iterator<char>(file)),
                                   std::istreambuf_iterator<char>());
                }

                // Not for every system: the installer names the live stick's mark
                // ("only_with": a file; without it there, the app isn't listed).
                const std::string mark = getJsonValue(content, "only_with");
                if (!mark.empty()) {
                    std::error_code ec;
                    if (!std::filesystem::exists(mark, ec)) continue;
                }

                AppMetadata app;
                app.opens_at_sign_in = !mark.empty() && getJsonValue(content, "opens") == "at-sign-in";
                app.name = getJsonValue(content, "name");
                if (app.name.empty()) app.name = stem;   // manifest-less bundle
                app.version = getJsonValue(content, "version");
                app.identifier = getJsonValue(content, "identifier");
                if (persons && app.identifier.starts_with(kSystemIdPrefix)) {
                    std::cerr << "[xshell] Not listed: " << entry.path().string() << " has an identifier only the system's apps may have\n";
                    continue;
                }

                // Resolve the app's runnable binary. The base name comes from the
                // manifest's "executable" basename (e.g. "bin/settings" →
                // "settings"); without a manifest, from the bundle stem
                // ("Settings.xapp" → "settings").
                std::string exec_field = getJsonValue(content, "executable");
                std::string base = exec_field.empty()
                    ? stem
                    : std::filesystem::path(exec_field).filename().string();
                std::transform(base.begin(), base.end(), base.begin(),
                               [](unsigned char c){ return std::tolower(c); });

                // Prefer the freshly-built binary next to this shell, then in out/, so a stale
                // binary committed inside the bundle never shadows the current build.
                // Meson names some targets <base> and some <base>_app; try both, then
                // fall back to a binary staged inside the bundle (a packaged install
                // has no out/ dir). An app with no runnable binary is skipped rather
                // than listed as a dead icon.
                std::filesystem::path exec_path;
                static const std::filesystem::path own = ownFolder();
                // (The person's own app has its program in its bundle and nowhere else: it
                // doesn't get a system program by naming it.)
                const bool beside = !persons && !own.empty();
                std::filesystem::path candidates[] = {
                    beside ? own / base : std::filesystem::path{},
                    beside ? own / (base + "_app") : std::filesystem::path{},
                    persons ? std::filesystem::path{} : std::filesystem::path("out") / base,
                    persons ? std::filesystem::path{} : std::filesystem::path("out") / (base + "_app"),
                    exec_field.empty() ? std::filesystem::path{} : entry.path() / exec_field,
                };
                for (const auto& cand : candidates) {
                    if (cand.empty()) continue;
                    std::error_code ec;
                    // A program that can be run: a file with its execute bit, not just a
                    // name (a copy left without it, or a folder, would be a dead icon).
                    if (std::filesystem::is_regular_file(cand, ec) &&
                        ::access(cand.c_str(), X_OK) == 0) {
                        exec_path = cand;
                        break;
                    }
                }
                app.executable_path = exec_path.string();
                app.bundle_path = entry.path().string();

                // Priority: SVG -> PNG
                std::filesystem::path svg_icon = entry.path() / "Resources/icon.svg";
                if (std::filesystem::exists(svg_icon)) {
                    app.icon_path = svg_icon.string();
                } else {
                    app.icon_path = (entry.path() / "Resources/icon.png").string();
                }

                app.mime_types = getJsonArray(content, "mime_types");

                if (!app.name.empty() && !app.executable_path.empty()) {
                    apps.push_back(app);
                    std::cout << "[xshell] Discovered app: " << app.name
                              << " (" << app.identifier << ")"
                              << (app.mime_types.empty() ? "" : " [MIME handler]") << "\n";
                }
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "[xshell] Error during app discovery: " << e.what() << std::endl;
    }

    return apps;
}

} // namespace fbx::xshell
