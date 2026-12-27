#include "local_recording.h"

#if SPICE64

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <windows.h>

#include "avs/core.h"
#include "avs/game.h"
#include "util/detour.h"
#include "util/fileutils.h"
#include "util/libutils.h"
#include "util/logging.h"

namespace games::iidx::local_recording {

    constexpr char RECORDINGS_DIR[] = "recordings";
    constexpr uint32_t AVS_WRITE_MODE = 0x02;

    // AVS 2.17 uses a 32-bit open mode and returns a status from close
    static avs::core::avs_file_t (*open_orig)(const char *, uint32_t, int);
    static int32_t (*write_orig)(avs::core::avs_file_t, const void *, uint32_t);
    static int32_t (*close_orig)(avs::core::avs_file_t);

    // the video worker opens, writes and closes one MP4 on the same thread
    static thread_local avs::core::avs_file_t recording_fd = 0;
    static thread_local std::string destination;

    static void save_copy(const std::string &path, const void *data, uint32_t size) {
        // expect a single muxed MP4 buffer with an ftyp box after the size field
        if (!data || size < 12 || std::memcmp(static_cast<const char *>(data) + 4, "ftyp", 4)) {
            log_warning("iidx", "expected an MP4 buffer, got {} bytes", size);
            return;
        }

        // allow for both MP4s on the same volume plus 1 MiB for AVS queue metadata
        const uint64_t required = 2ULL * size + 1024 * 1024;
        std::error_code ec;
        const auto space = std::filesystem::space(RECORDINGS_DIR, ec);
        if (ec) {
            log_warning("iidx", "skipping local copy of {}: cannot check disk space: {}",
                    path, ec.message());
            return;
        }
        if (space.available < required) {
            log_warning("iidx", "skipping local copy of {}: {} bytes free, {} required",
                    path, space.available, required);
            return;
        }

        // never overwrite an earlier recording
        const auto handle = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr,
                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            log_warning("iidx", "cannot create {}: {}", path, GetLastError());
            return;
        }

        // write directly from the game's buffer without allocating another copy
        DWORD written = 0;
        const bool ok = WriteFile(handle, data, size, &written, nullptr);
        auto error = ok ? ERROR_SUCCESS : GetLastError();
        if (!CloseHandle(handle) && !error) {
            error = GetLastError();
        }

        // discard incomplete files so they cannot be mistaken for playable recordings
        if (error || written != size) {
            log_warning("iidx", "failed to save {}: {}/{} bytes, error {}",
                    path, written, size, error);
            if (!DeleteFileA(path.c_str())) {
                log_warning("iidx", "cannot remove incomplete recording: {}", GetLastError());
            }
            return;
        }

        log_info("iidx", "saved local copy {} ({} bytes)", path, written);
    }

    struct RecordingPath {
        std::string_view source;
        std::string_view filename;
    };

    static constexpr RecordingPath parse_recording_path(std::string_view path) {
        // match the virtual recording directories, not their backing storage
        constexpr std::string_view prefixes[] = {
            "/dev/raw/video_cafs/",
            "/dev/raw/video2_cafs/",
        };
        for (const auto prefix : prefixes) {
            if (path.starts_with(prefix)) {
                // exclude the AVS suffix from both the log and the local filename
                const auto source = path.substr(0, path.find(':'));
                return {source, source.substr(prefix.size())};
            }
        }
        return {};
    }

    static avs::core::avs_file_t open(const char *name, uint32_t mode, int flags) {
        // track only successful write opens in the Play Record filesystem
        const auto fd = open_orig(name, mode, flags);
        if (static_cast<int32_t>(fd) <= 0 || !name || !(mode & AVS_WRITE_MODE)) {
            return fd;
        }

        // only accept a single MP4 filename within the recording directory
        const auto [source, file] = parse_recording_path(name);
        if (file.empty()) {
            return fd;
        }
        if (!file.ends_with(".mp4") || file.find_first_of("/\\") != std::string_view::npos) {
            log_warning("iidx", "unexpected local recording filename: {}", file);
            return fd;
        }

        // never replace an active recording before its descriptor is closed
        if (recording_fd) {
            log_warning("iidx", "overlapping Play Record save, skipping local copy of {}", file);
            return fd;
        }
        destination = fmt::format("{}\\{}", RECORDINGS_DIR, file);
        recording_fd = fd;
        log_misc("iidx", "Play Record open: {} (fd={})", source, fd);
        return fd;
    }

    static int32_t write(avs::core::avs_file_t fd, const void *data, uint32_t size) {
        if (!recording_fd || fd != recording_fd) {
            return write_orig(fd, data, size);
        }

        // report the game's write separately from the local copy
        save_copy(destination, data, size);
        const auto result = write_orig(fd, data, size);
        log_misc("iidx", "Play Record AVS write: fd={}, bytes={}, result={}", fd, size, result);
        return result;
    }

    static int32_t close(avs::core::avs_file_t fd) {
        // forget the recording before AVS can reuse the descriptor
        if (recording_fd && fd == recording_fd) {
            log_misc("iidx", "Play Record close: fd={}", fd);
            recording_fd = 0;
            destination.clear();
        }
        return close_orig(fd);
    }

    void init() {
        // match resolved addresses so both named and ordinal imports work
        const auto &imports = avs::core::IMPORT_NAMES;
        const auto dll = avs::core::DLL_NAME.c_str();
        const auto module = avs::game::DLL_INSTANCE;
        const auto resolve = [dll, module](const char *name, auto replacement) {
            const auto proc = libutils::try_proc<decltype(replacement)>(
                    avs::core::DLL_INSTANCE, name);
            const auto slot = detour::iat_find_proc(dll, reinterpret_cast<void *>(proc), module);
            return slot ? proc : nullptr;
        };

        // check all three imports before changing any of them
        const auto open_proc = resolve(imports.avs_fs_open, open);
        const auto write_proc = resolve(imports.avs_fs_write, write);
        const auto close_proc = resolve(imports.avs_fs_close, close);
        if (!open_proc || !write_proc || !close_proc) {
            log_warning("iidx", "local Play Record unavailable with AVS {} "
                    "(open={}, write={}, close={})",
                    imports.version, open_proc != nullptr, write_proc != nullptr,
                    close_proc != nullptr);
            return;
        }

        // leave AVS untouched if the destination directory is unavailable
        if (!fileutils::dir_exists(RECORDINGS_DIR) &&
            !fileutils::dir_create_log("iidx", RECORDINGS_DIR)) {
            return;
        }

        // only start tracking files once both write and close hooks are installed
        write_orig = detour::iat_try_proc(dll, write_proc, write, module);
        close_orig = detour::iat_try_proc(dll, close_proc, close, module);
        if (write_orig && close_orig) {
            open_orig = detour::iat_try_proc(dll, open_proc, open, module);
        }
        if (!open_orig) {
            log_warning("iidx", "local Play Record hook installation failed");
            return;
        }

        log_info("iidx", "local Play Record copies enabled; uploads unchanged "
                "(AVS import map {}, directory: {})", imports.version, RECORDINGS_DIR);
    }
}

#endif
