#pragma once

#include "common/version.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <windows.h>

namespace koma {

enum class UpdateState {
    Idle = 0,
    Checking,
    UpToDate,
    UpdateAvailable,
    Downloading,
    ReadyToInstall,
    Error
};

struct UpdateSnapshot {
    UpdateState state = UpdateState::Idle;
    bool is_installed_via_inno = false;
    bool manual_check = false;
    bool banner_dismissed = false;

    std::string current_version = KOMA_APP_VERSION;
    std::string latest_version;
    std::string tag_name;
    std::string html_url;
    std::string release_notes;

    std::string asset_name;
    std::string asset_url;
    uint64_t downloaded_bytes = 0;
    uint64_t total_bytes = 0;
    std::wstring downloaded_file_path;

    std::string status_message;
    std::string error_message;
};

class UpdateManager {
public:
    UpdateManager();
    ~UpdateManager();

    UpdateManager(const UpdateManager&) = delete;
    UpdateManager& operator=(const UpdateManager&) = delete;

    void Initialize();
    void Shutdown();

    // Checks GitHub Releases latest endpoint asynchronously.
    void CheckForUpdatesAsync(bool manual);

    // Downloads the selected release asset (Inno Setup installer preferred) asynchronously.
    void StartDownloadAsync();
    void CancelDownload();

    // Dismisses the floating banner for the current session.
    void DismissBanner();

    // Launches the downloaded Inno Setup installer (or portable fallback) and posts WM_CLOSE.
    bool LaunchUpdateAndRequestExit(HWND hwnd, std::string& out_error);

    UpdateSnapshot GetSnapshot() const;

    static bool DetectInnoSetupInstallation(std::wstring* out_exe_dir = nullptr);

private:
    void JoinWorker();
    void WorkerCheck(bool manual);
    void WorkerDownload(std::string url, std::string asset_name, uint64_t expected_size);

    mutable std::mutex mtx_;
    UpdateSnapshot snap_;
    std::thread worker_;
    std::atomic<bool> cancel_requested_{false};
    std::atomic<bool> shutting_down_{false};
};

} // namespace koma
