#include "app_icons.h"

#include <dirent.h>
#include <esp_heap_caps.h>
#include <esp_vfs_fat.h>
#include <mooncake_log.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <string_view>

namespace app_icons {

namespace {

constexpr const char* _tag            = "AppIcons";
constexpr const char* _mount          = "/spiflash";
constexpr const char* _dir            = "/spiflash/icons";
constexpr std::string_view _extension = ".565";
constexpr std::string_view _temporary = ".tmp";

using File = std::unique_ptr<FILE, decltype(&fclose)>;

struct Icon {
    std::unique_ptr<uint8_t, decltype(&heap_caps_free)> pixels{nullptr, heap_caps_free};
    mcui::render::SurfaceView view;
};

// Icons asked for so far; without pixels: the app has none.
std::map<std::string, Icon> _icons;

std::string path_of(const std::string& key, std::string_view extension = _extension)
{
    return std::string(_dir) + "/" + key + std::string(extension);
}

/* Names become file names: lower case (FAT does not tell the cases apart), and no dots or slashes. */
std::string plain(std::string_view name)
{
    std::string out(name.substr(0, 32));
    for (char& c : out) {
        c = std::isalnum(static_cast<unsigned char>(c)) ? std::tolower(static_cast<unsigned char>(c))
                                                        : (c == '-' ? '-' : '_');
    }
    return out;
}

bool read_pixels(const std::string& key, uint8_t* out)
{
    const File file(fopen(path_of(key).c_str(), "rb"), fclose);
    return file && fread(out, 1, FileBytes, file.get()) == FileBytes;
}

bool ends_with(std::string_view text, std::string_view end)
{
    return text.size() >= end.size() && text.substr(text.size() - end.size()) == end;
}

}  // namespace

std::string slotKey(const app_slots::Slot& slot, const app_slots::Entry& entry)
{
    if (slot.hasMeta) {
        return "app-" + plain(slot.meta.id) + "-" + std::to_string(entry.mode);
    }
    return "usb-" + plain(entry.name);
}

std::string keyOf(const mooncake::AppAbility::AppInfo_t& info)
{
    if (info.userData != nullptr) {
        return *static_cast<const std::string*>(info.userData);
    }
    return "sys-" + plain(info.name);
}

const mcui::render::SurfaceView* find(const std::string& key)
{
    auto it = _icons.find(key);
    if (it == _icons.end()) {
        Icon icon;
        if (exists(key)) {
            icon.pixels.reset(static_cast<uint8_t*>(heap_caps_malloc(FileBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
            if (!icon.pixels || !read_pixels(key, icon.pixels.get())) {
                mclog::tagWarn(_tag, "cannot load {} ({})", key, icon.pixels ? "read error" : "no memory");
                icon.pixels.reset();
            }
        }
        icon.view = {icon.pixels.get(), Size, Size, Size * 2, mcui::render::PixelFormat::kRgb565Swapped};
        it        = _icons.emplace(key, std::move(icon)).first;
    }
    return it->second.pixels ? &it->second.view : nullptr;
}

void release()
{
    _icons.clear();
}

bool exists(const std::string& key)
{
    struct stat info;
    return stat(path_of(key).c_str(), &info) == 0 && info.st_size == static_cast<off_t>(FileBytes);
}

bool read(const std::string& key, std::vector<uint8_t>& pixels)
{
    if (!exists(key)) {
        return false;
    }
    pixels.resize(FileBytes);
    return read_pixels(key, pixels.data());
}

bool save(const std::string& key, const std::vector<uint8_t>& pixels, std::string& error)
{
    if (pixels.size() != FileBytes) {
        error = "not a 200 x 200 icon";
        return false;
    }
    if (mkdir(_dir, 0775) != 0 && errno != EEXIST) {
        mclog::tagError(_tag, "cannot create {}, errno={}", _dir, errno);
        error = "cannot write to storage";
        return false;
    }
    uint64_t total = 0, free = 0;
    if (esp_vfs_fat_info(_mount, &total, &free) == ESP_OK && free < FileBytes + 8192) {  // with room for the folder
        error = "storage is full: delete badge images or other icons";
        return false;
    }

    // The old icon stays until the new one is complete.
    const auto temporary = path_of(key, _temporary);
    const auto path      = path_of(key);
    FILE* file           = fopen(temporary.c_str(), "wb");
    bool ok              = file != nullptr && fwrite(pixels.data(), 1, pixels.size(), file) == pixels.size();
    if (file != nullptr) {
        ok = fclose(file) == 0 && ok;
    }
    // FAT does not rename over an existing file.
    ok = ok && (unlink(path.c_str()) == 0 || errno == ENOENT) && rename(temporary.c_str(), path.c_str()) == 0;
    if (!ok) {
        mclog::tagError(_tag, "cannot save {}, errno={}", path, errno);
        unlink(temporary.c_str());
        error = "cannot write to storage";
        return false;
    }
    mclog::tagInfo(_tag, "saved {}", path);
    return true;
}

bool remove(const std::string& key)
{
    return unlink(path_of(key).c_str()) == 0 || errno == ENOENT;
}

void removeUnused()
{
    std::set<std::string> used;
    for (const auto& slot : app_slots::list()) {
        for (const auto& entry : slot.launchEntries()) {
            used.insert(slotKey(slot, entry) + std::string(_extension));
        }
    }

    std::vector<std::string> unused;
    DIR* dir = opendir(_dir);
    if (dir == nullptr) {
        return;  // no icon has been set
    }
    while (const dirent* entry = readdir(dir)) {
        std::string name = entry->d_name;
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
        const bool of_slot = name.starts_with("app-") || name.starts_with("usb-");
        if ((of_slot && ends_with(name, _extension) && !used.contains(name)) || ends_with(name, _temporary)) {
            unused.push_back(entry->d_name);
        }
    }
    closedir(dir);
    for (const auto& name : unused) {
        mclog::tagInfo(_tag, "removing {}", name);
        unlink((std::string(_dir) + "/" + name).c_str());
    }
}

}  // namespace app_icons
