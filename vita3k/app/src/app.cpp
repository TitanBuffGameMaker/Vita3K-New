// Vita3K emulator project
// Copyright (C) 2026 Vita3K team
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along
// with this program; if not, write to the Free Software Foundation, Inc.,
// 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.

#include <app/functions.h>

#include <config/state.h>
#include <config/version.h>
#include <display/state.h>
#include <emuenv/state.h>
#include <io/state.h>
#include <util/log.h>

#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_timer.h>

#ifdef __ANDROID__
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_system.h>
#include <host/dialog/filesystem.h>
#include <miniz.h>
#endif

namespace app {

void error_dialog(const std::string &message, SDL_Window *window) {
    if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Error", message.c_str(), window)) {
        LOG_ERROR("SDL Error: {}", message);
    }
}

static constexpr uint32_t frames_size = 20;
void calculate_fps(EmuEnvState &emuenv) {
    const uint32_t sdl_ticks_now = SDL_GetTicks();
    const uint32_t ms = sdl_ticks_now - emuenv.sdl_ticks;

    if (ms >= 1000 && emuenv.frame_count > 0) {
        // Set Current FPS
        // round division to nearest integer instead of truncating
        const uint32_t frame_count = static_cast<std::uint32_t>(emuenv.frame_count);
        emuenv.fps = (frame_count * 1000 + ms / 2) / ms;
        emuenv.ms_per_frame = (ms + frame_count / 2) / frame_count;
        emuenv.sdl_ticks = sdl_ticks_now;
        emuenv.frame_count = 0;
        set_window_title(emuenv);

        // Set FPS Statistics
        emuenv.fps_values[emuenv.current_fps_offset] = static_cast<float>(emuenv.fps);
        emuenv.current_fps_offset = (emuenv.current_fps_offset + 1) % frames_size;
        float avg_fps = 0;
        for (uint32_t i = 0; i < frames_size; i++)
            avg_fps += emuenv.fps_values[i];
        emuenv.avg_fps = static_cast<uint32_t>(avg_fps) / frames_size;
        emuenv.min_fps = static_cast<uint32_t>(*std::min_element(emuenv.fps_values, std::next(emuenv.fps_values, frames_size)));
        emuenv.max_fps = static_cast<uint32_t>(*std::max_element(emuenv.fps_values, std::next(emuenv.fps_values, frames_size)));
    }
}

void set_window_title(EmuEnvState &emuenv) {
    const auto af = emuenv.cfg.current_config.anisotropic_filtering > 1 ? fmt ::format(" | AF {}x", emuenv.cfg.current_config.anisotropic_filtering) : "";
    const auto x = emuenv.display.next_rendered_frame.image_size.x * emuenv.cfg.current_config.resolution_multiplier;
    const auto y = emuenv.display.next_rendered_frame.image_size.y * emuenv.cfg.current_config.resolution_multiplier;
    const std::string title_to_set = fmt::format("{} | {} ({}) | {} | {} FPS ({} ms) | {}x{}{} | {}",
        window_title,
        emuenv.current_app_title, emuenv.io.title_id,
        emuenv.cfg.current_config.backend_renderer,
        emuenv.fps, emuenv.ms_per_frame,
        x, y, af, emuenv.cfg.current_config.screen_filter);

    SDL_SetWindowTitle(emuenv.window.get(), title_to_set.c_str());
}

#ifdef __ANDROID__
// Parse a string value from a JSON object by key name (minimal, no library needed)
static std::string parse_json_string_value(const std::string &json, const std::string &key) {
    const std::string search_key = "\"" + key + "\"";
    size_t key_pos = json.find(search_key);
    if (key_pos == std::string::npos)
        return {};
    size_t colon = json.find(':', key_pos + search_key.size());
    if (colon == std::string::npos)
        return {};
    size_t val_start = json.find('"', colon + 1);
    if (val_start == std::string::npos)
        return {};
    val_start++;
    size_t val_end = json.find('"', val_start);
    if (val_end == std::string::npos)
        return {};
    return json.substr(val_start, val_end - val_start);
}

// Extract and install a driver from a ZIP archive already opened via miniz.
// Returns true on success. The ZIP must already be initialized.
static bool install_driver_from_zip(mz_zip_archive &zip, const fs::path &driver_path) {
    const int num_files = mz_zip_reader_get_num_files(&zip);
    std::string driver_so;
    std::string meta_json_content;

    // First pass: look for meta.json to get the authoritative library name
    for (int i = 0; i < num_files; i++) {
        mz_zip_archive_file_stat file_stat;
        if (!mz_zip_reader_file_stat(&zip, i, &file_stat))
            continue;
        if (std::string_view(file_stat.m_filename) == "meta.json") {
            size_t size = 0;
            void *data = mz_zip_reader_extract_to_heap(&zip, i, &size, 0);
            if (data) {
                meta_json_content.assign(static_cast<char *>(data), size);
                mz_free(data);
            }
            break;
        }
    }

    // If meta.json has libraryName, use it; otherwise fall back to heuristic
    if (!meta_json_content.empty())
        driver_so = parse_json_string_value(meta_json_content, "libraryName");

    // Second pass: extract all files
    for (int i = 0; i < num_files; i++) {
        mz_zip_archive_file_stat file_stat;
        if (!mz_zip_reader_file_stat(&zip, i, &file_stat))
            continue;
        const std::string_view m_filename = file_stat.m_filename;
        if (m_filename.ends_with("/"))
            continue;

        // Heuristic fallback: file whose name contains "vulkan"
        if (driver_so.empty() && m_filename.find("vulkan") != std::string_view::npos) {
            if (!driver_so.empty())
                LOG_WARN("Multiple candidate Vulkan driver files: {} {}", driver_so, m_filename);
            driver_so = std::string(m_filename);
        }

        LOG_INFO("Extracting {}", m_filename);
        const fs::path file_output = driver_path / m_filename;
        if (!fs::exists(file_output.parent_path()))
            fs::create_directories(file_output.parent_path());
        mz_zip_reader_extract_to_file(&zip, i, file_output.c_str(), 0);
    }

    if (driver_so.empty()) {
        LOG_ERROR("Could not locate main driver .so in archive");
        fs::remove_all(driver_path);
        return false;
    }

    // Write driver_name.txt for the loader
    fs::ofstream name_file(driver_path / "driver_name.txt", std::ios_base::out);
    name_file << driver_so << '\n';
    name_file.close();

    // Also preserve meta.json if present (used for display name / version info)
    if (!meta_json_content.empty()) {
        fs::ofstream meta_file(driver_path / "meta.json", std::ios_base::out);
        meta_file << meta_json_content;
        meta_file.close();
    }

    return true;
}

void add_custom_driver(EmuEnvState &emuenv) {
    fs::path file_path{};
    host::dialog::filesystem::Result result = host::dialog::filesystem::open_file(file_path);

    if (result != host::dialog::filesystem::SUCCESS)
        return;

    // Use stem as driver folder name (.zip or .adpkg)
    std::string driver = file_path.filename().stem().string();
    fs::path driver_path = fs::path(SDL_GetAndroidInternalStoragePath()) / "driver" / driver;

    if (fs::exists(driver_path) && !fs::is_empty(driver_path)) {
        LOG_ERROR("Driver {} already exists", driver);
        return;
    }

    fs::create_directories(driver_path);

    std::unique_ptr<FILE, int (*)(FILE *)> zip_file(FOPEN(file_path.c_str(), "rb"), fclose);

    mz_zip_archive zip;
    memset(&zip, 0, sizeof(mz_zip_archive));
    if (!mz_zip_reader_init_cfile(&zip, zip_file.get(), 0, 0)) {
        LOG_CRITICAL("miniz error reading archive: {}", mz_zip_get_error_string(mz_zip_get_last_error(&zip)));
        fs::remove_all(driver_path);
        return;
    }

    const bool ok = install_driver_from_zip(zip, driver_path);
    mz_zip_reader_end(&zip);

    if (ok)
        LOG_INFO("Successfully installed driver {}!", driver);
}

void remove_custom_driver(EmuEnvState &emuenv, const std::string &driver) {
    fs::path driver_path = fs::path(SDL_GetAndroidInternalStoragePath()) / "driver" / driver;

    if (!fs::exists(driver_path)) {
        LOG_ERROR("Path {} does not exist", driver_path.c_str());
        return;
    }

    fs::remove_all(driver_path);
    LOG_INFO("Driver {} was successfully removed!", driver);
}

// Install any .adpkg files bundled in the APK's assets/drivers/ folder that
// have not been installed yet.  Called once at startup so users get the
// bundled Adreno driver automatically without needing to side-load it.
void install_bundled_drivers() {
    // Bundled assets are listed at compile time; enumerate via a known naming
    // convention.  The APK asset path "drivers/<name>.adpkg" maps to the
    // SDL virtual file system on Android.
    static const char *bundled_drivers[] = {
        "drivers/Qualcomm_840.adpkg",
    };

    const fs::path driver_root = fs::path(SDL_GetAndroidInternalStoragePath()) / "driver";
    fs::create_directories(driver_root);

    for (const char *asset_path : bundled_drivers) {
        // Derive the driver name from the asset filename stem
        const std::string asset_filename = fs::path(asset_path).stem().string();
        const fs::path dest = driver_root / asset_filename;

        if (fs::exists(dest) && !fs::is_empty(dest))
            continue; // already installed

        SDL_IOStream *io = SDL_IOFromFile(asset_path, "rb");
        if (!io) {
            LOG_WARN("Bundled driver asset '{}' not found in APK", asset_path);
            continue;
        }

        // Read the entire asset into memory
        const Sint64 size = SDL_GetIOSize(io);
        if (size <= 0) {
            SDL_CloseIO(io);
            continue;
        }
        std::vector<uint8_t> buf(static_cast<size_t>(size));
        SDL_ReadIO(io, buf.data(), buf.size());
        SDL_CloseIO(io);

        fs::create_directories(dest);

        mz_zip_archive zip;
        memset(&zip, 0, sizeof(mz_zip_archive));
        if (!mz_zip_reader_init_mem(&zip, buf.data(), buf.size(), 0)) {
            LOG_ERROR("Failed to open bundled driver '{}': {}", asset_path,
                mz_zip_get_error_string(mz_zip_get_last_error(&zip)));
            fs::remove_all(dest);
            continue;
        }

        const bool ok = install_driver_from_zip(zip, dest);
        mz_zip_reader_end(&zip);

        if (ok)
            LOG_INFO("Bundled driver '{}' installed to {}", asset_filename, dest.string());
        else
            LOG_ERROR("Failed to install bundled driver '{}'", asset_filename);
    }
}
#endif

} // namespace app
