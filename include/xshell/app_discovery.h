#pragma once

#include <string>
#include <vector>
#include <expected>
#include <system_error>

namespace fbx::xshell {

struct AppMetadata {
    std::string name;
    std::string version;
    std::string identifier;
    std::string executable_path;
    std::string bundle_path;
    std::string icon_path;
    std::vector<std::string> mime_types; // MIME types this app can open, e.g. "text/plain"
    // Opened when its person signs in ("opens": "at-sign-in"), which only an app for a
    // marked system may ask ("only_with"): the installer on the live stick.
    bool opens_at_sign_in = false;
};

class AppDiscoveryService {
public:
    static std::vector<AppMetadata> discoverApps(const std::string& apps_dir) noexcept;
    // Where the app bundles are. Installed: <prefix>/share/freebsdx/apps (the
    // system's) and ~/.local/share/freebsdx/apps (the user's, which AppManager
    // installs into). From a build folder: the source tree's apps/.
    static std::vector<std::string> appsFolders() noexcept;
};

} // namespace fbx::xshell
