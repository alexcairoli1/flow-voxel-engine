#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

// Picture to 3D mesh in the cloud: TRELLIS.2 on fal.ai (the user's own
// account and API key). On a worker thread: upload the picture to fal's file
// store (or send it inline when that fails), queue the job, wait for it, and
// download the .glb it makes. HTTPS goes through the curl command line tool,
// which Windows 10 and 11 ship (curl.exe), so the engine needs no HTTP
// library; the key is passed in a header file, never on the command line.
class CloudImport {
public:
    enum class Stage { Idle, Uploading, Queued, Running, Downloading, Done, Failed, Cancelled };
    struct Status {
        Stage stage = Stage::Idle;
        std::string message;   // what is happening, or what went wrong
        int queuePosition = -1;
        float seconds = 0.0f;  // since start
        std::string meshPath;  // the .glb, when Done
    };

    ~CloudImport();

    // Starts a job (ignored while one runs). outDir: where the .glb goes.
    void start(const std::string& imagePath, const std::string& apiKey, const std::string& outDir);
    void cancel();
    Status status() const;
    bool busy() const;
    // Takes the finished mesh path once (empty if none is waiting).
    std::string takeResult();

private:
    void run(std::string imagePath, std::string apiKey, std::string outDir);
    void set(Stage stage, const std::string& message, int queue = -1);

    std::thread worker_;
    mutable std::mutex mutex_;
    Status status_;
    double startedAt_ = 0.0;
    std::atomic<bool> cancel_{false};
    bool resultTaken_ = true;
};

const char* stageName(CloudImport::Stage stage);
