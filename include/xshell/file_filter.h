#pragma once
// Which files a chooser lists for the kinds it was asked for: a list as a page's `accept`
// has it, "image/*", ".pdf,.hwp", "image/png,.svg"; empty or "*/*" is every file.
#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <utility>

namespace fbx::xshell {

inline constexpr std::pair<std::string_view, std::string_view> kKindOfEnding[] = {
    {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"jpe", "image/jpeg"}, {"png", "image/png"}, {"gif", "image/gif"},
    {"webp", "image/webp"}, {"bmp", "image/bmp"}, {"svg", "image/svg+xml"}, {"ico", "image/x-icon"},
    {"tif", "image/tiff"}, {"tiff", "image/tiff"}, {"avif", "image/avif"}, {"heic", "image/heic"},
    {"mp4", "video/mp4"}, {"mkv", "video/x-matroska"}, {"avi", "video/x-msvideo"}, {"mov", "video/quicktime"}, {"webm", "video/webm"},
    {"m4v", "video/mp4"}, {"mpg", "video/mpeg"}, {"mpeg", "video/mpeg"}, {"ts", "video/mp2t"}, {"wmv", "video/x-ms-wmv"},
    {"ogv", "video/ogg"}, {"3gp", "video/3gpp"},
    {"mp3", "audio/mpeg"}, {"flac", "audio/flac"}, {"ogg", "audio/ogg"}, {"wav", "audio/wav"}, {"aac", "audio/aac"},
    {"m4a", "audio/mp4"}, {"opus", "audio/ogg"}, {"oga", "audio/ogg"}, {"wma", "audio/x-ms-wma"}, {"aif", "audio/aiff"}, {"aiff", "audio/aiff"},
    {"txt", "text/plain"}, {"md", "text/markdown"}, {"html", "text/html"}, {"htm", "text/html"}, {"css", "text/css"}, {"js", "text/javascript"},
    {"json", "text/json"}, {"xml", "text/xml"}, {"csv", "text/csv"}, {"sh", "text/x-sh"},
    {"pdf", "application/pdf"}, {"zip", "application/zip"}, {"tar", "application/x-tar"}, {"gz", "application/gzip"}, {"xpkg", "application/x-xpkg"},
    {"ttf", "font/ttf"}, {"otf", "font/otf"}, {"ttc", "font/collection"}, {"otc", "font/collection"}, {"pcf", "font/pcf"}, {"bdf", "font/bdf"},
};

inline bool fileWanted(std::string_view name, std::string_view kinds) {
    const auto lower = [](std::string_view s) {
        std::string out(s);
        for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    const std::string file = lower(name), all = lower(kinds);
    const size_t dot = file.rfind('.');
    const std::string_view ending = dot == std::string::npos ? std::string_view{} : std::string_view(file).substr(dot + 1);
    std::string_view kind;
    for (const auto& [e, k] : kKindOfEnding)
        if (e == ending) kind = k;
    bool any = false;
    for (size_t at = 0; at <= all.size();) {
        const size_t comma = std::min(all.find(',', at), all.size());
        std::string_view one = std::string_view(all).substr(at, comma - at);
        at = comma + 1;
        while (!one.empty() && one.front() == ' ') one.remove_prefix(1);
        while (!one.empty() && one.back() == ' ') one.remove_suffix(1);
        if (one.empty()) continue;
        any = true;
        if (one == "*/*" || one == "*") return true;
        if (one.front() == '.') {
            if (file.size() > one.size() && file.ends_with(one)) return true;
        } else if (one.ends_with("/*")) {
            if (kind.starts_with(one.substr(0, one.size() - 1))) return true;
        } else if (one != "inode/directory") {
            if (one == kind) return true;
            // (A kind not known here: every file, rather than none.)
            bool known = false;
            for (const auto& [e, k] : kKindOfEnding) known = known || k == one;
            if (!known) return true;
        }
    }
    return !any;
}

} // namespace fbx::xshell
