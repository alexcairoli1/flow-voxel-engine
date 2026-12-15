#include "editor/cloud_import.h"

#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr const char* kModel = "fal-ai/trellis-2";
constexpr const char* kQueue = "https://queue.fal.run/";
constexpr const char* kUpload = "https://rest.alpha.fal.ai/storage/upload/initiate?storage_type=fal-cdn-v3";

double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string quote(const std::string& s) {
#ifdef _WIN32
    return "\"" + s + "\"";
#else
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out += c;
        }
    }
    return out + "'";
#endif
}

// Runs curl with these arguments; the body in `out`, the HTTP status as the result (0: curl failed).
int curl(const std::vector<std::string>& args, std::string& out) {
#ifdef _WIN32
    std::string cmd = "curl.exe -sS -w \"\\n%{http_code}\"";
#else
    std::string cmd = "curl -sS -w '\\n%{http_code}'";
#endif
    for (const std::string& a : args) cmd += " " + quote(a);
    cmd += " 2>&1";
#ifdef _WIN32
    // cmd.exe drops the outer quotes of a line that starts and ends with one.
    cmd = "\"" + cmd + "\"";
    FILE* pipe = _popen(cmd.c_str(), "rb");
#else
    FILE* pipe = popen(cmd.c_str(), "r");
#endif
    out.clear();
    if (pipe == nullptr) return 0;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), pipe)) > 0) out.append(buf, n);
#ifdef _WIN32
    _pclose(pipe);
#else
    pclose(pipe);
#endif
    const size_t nl = out.find_last_of('\n');
    if (nl == std::string::npos) return 0;
    const int code = std::atoi(out.c_str() + nl + 1);
    out.resize(nl);
    return code;
}

// The string value of the first "key": "..." in a JSON text (after `from`).
std::string jsonString(const std::string& json, const std::string& key, size_t from = 0) {
    const std::string k = "\"" + key + "\"";
    size_t at = json.find(k, from);
    if (at == std::string::npos) return {};
    at = json.find(':', at + k.size());
    if (at == std::string::npos) return {};
    at = json.find_first_not_of(" \t\r\n", at + 1);
    if (at == std::string::npos || json[at] != '"') return {};
    std::string out;
    for (size_t i = at + 1; i < json.size(); ++i) {
        const char c = json[i];
        if (c == '"') return out;
        if (c == '\\' && i + 1 < json.size()) {
            const char e = json[++i];
            if (e == 'n') out += '\n';
            else if (e == 't') out += '\t';
            else if (e == 'u' && i + 4 < json.size()) {
                const int code = std::stoi(json.substr(i + 1, 4), nullptr, 16);
                if (code < 0x80) out += char(code);
                i += 4;
            } else out += e;
        } else {
            out += c;
        }
    }
    return {};
}

int jsonInt(const std::string& json, const std::string& key) {
    const std::string k = "\"" + key + "\"";
    size_t at = json.find(k);
    if (at == std::string::npos) return -1;
    at = json.find(':', at + k.size());
    if (at == std::string::npos) return -1;
    return std::atoi(json.c_str() + at + 1);
}

std::string mimeOf(const fs::path& p) {
    std::string ext = p.extension().string();
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".webp") return "image/webp";
    return "image/png";
}

std::string base64(const std::string& bytes) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        uint32_t v = uint32_t(uint8_t(bytes[i])) << 16;
        if (i + 1 < bytes.size()) v |= uint32_t(uint8_t(bytes[i + 1])) << 8;
        if (i + 2 < bytes.size()) v |= uint32_t(uint8_t(bytes[i + 2]));
        out += t[(v >> 18) & 63];
        out += t[(v >> 12) & 63];
        out += i + 1 < bytes.size() ? t[(v >> 6) & 63] : '=';
        out += i + 2 < bytes.size() ? t[v & 63] : '=';
    }
    return out;
}

std::string firstLine(const std::string& s) {
    std::string l = s.substr(0, s.find('\n'));
    if (l.size() > 160) l = l.substr(0, 160) + "...";
    return l;
}

}  // namespace

const char* stageName(CloudImport::Stage stage) {
    switch (stage) {
    case CloudImport::Stage::Idle: return "Ready";
    case CloudImport::Stage::Uploading: return "Sending the picture";
    case CloudImport::Stage::Queued: return "Waiting in fal.ai's queue";
    case CloudImport::Stage::Running: return "Making the 3D model";
    case CloudImport::Stage::Downloading: return "Downloading the model";
    case CloudImport::Stage::Done: return "Done";
    case CloudImport::Stage::Failed: return "Failed";
    case CloudImport::Stage::Cancelled: return "Cancelled";
    }
    return "";
}

CloudImport::~CloudImport() {
    cancel_ = true;
    if (worker_.joinable()) worker_.join();
}

void CloudImport::start(const std::string& imagePath, const std::string& apiKey, const std::string& outDir) {
    if (busy()) return;
    if (worker_.joinable()) worker_.join();
    cancel_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = {};
        resultTaken_ = true;
        startedAt_ = now();
    }
    set(Stage::Uploading, "");
    worker_ = std::thread(&CloudImport::run, this, imagePath, apiKey, outDir);
}

void CloudImport::cancel() { cancel_ = true; }

CloudImport::Status CloudImport::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Status s = status_;
    const bool live = s.stage != Stage::Idle && s.stage != Stage::Done && s.stage != Stage::Failed &&
                      s.stage != Stage::Cancelled;
    if (live) s.seconds = float(now() - startedAt_);
    return s;
}

bool CloudImport::busy() const {
    const Stage s = status().stage;
    return s == Stage::Uploading || s == Stage::Queued || s == Stage::Running || s == Stage::Downloading;
}

std::string CloudImport::takeResult() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (status_.stage != Stage::Done || resultTaken_) return {};
    resultTaken_ = true;
    return status_.meshPath;
}

void CloudImport::set(Stage stage, const std::string& message, int queue) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stage == Stage::Done || stage == Stage::Failed || stage == Stage::Cancelled) {
        status_.seconds = float(now() - startedAt_);
    }
    status_.stage = stage;
    status_.message = message;
    status_.queuePosition = queue;
    if (stage == Stage::Done) resultTaken_ = false;
}

void CloudImport::run(std::string imagePath, std::string apiKey, std::string outDir) {
    std::error_code ec;
    fs::create_directories(outDir, ec);
    // The key goes in a header file next to the downloads, deleted at the end.
    const fs::path keyFile = fs::path(outDir) / ".fal-auth-header";
    {
        std::ofstream k(keyFile, std::ios::binary);
        k << "Authorization: Key " << apiKey << "\n";
    }
    const std::string auth = "@" + keyFile.string();
    struct Cleanup {
        fs::path p;
        ~Cleanup() {
            std::error_code e;
            fs::remove(p, e);
        }
    } cleanup{keyFile};
    auto writeBody = [&](const std::string& name, const std::string& body) {
        const fs::path p = fs::path(outDir) / name;
        std::ofstream f(p, std::ios::binary);
        f << body;
        return p;
    };
    struct Remove {
        std::vector<fs::path> paths;
        ~Remove() {
            std::error_code e;
            for (const auto& p : paths) fs::remove(p, e);
        }
    } bodies;

    // 1. The picture: into fal's file store, or inline as a data URI.
    const fs::path image(imagePath);
    if (!fs::exists(image, ec)) {
        set(Stage::Failed, "There is no picture at " + imagePath);
        return;
    }
    const std::string mime = mimeOf(image);
    std::string imageUrl;
    std::string out;
    {
        const fs::path req = writeBody(".fal-upload.json", "{\"content_type\":\"" + mime + "\",\"file_name\":\"" +
                                                               image.filename().string() + "\"}");
        bodies.paths.push_back(req);
        const int code = curl({"-X", "POST", kUpload, "-H", auth, "-H", "Content-Type: application/json",
                               "--data-binary", "@" + req.string()},
                              out);
        const std::string uploadUrl = jsonString(out, "upload_url"), fileUrl = jsonString(out, "file_url");
        if (code == 401 || code == 403) {
            set(Stage::Failed, "fal.ai did not accept the API key (" + std::to_string(code) + ")");
            return;
        }
        if (code == 200 && !uploadUrl.empty() && !fileUrl.empty()) {
            const int put = curl({"-X", "PUT", uploadUrl, "-H", "Content-Type: " + mime, "--upload-file", image.string()}, out);
            if (put >= 200 && put < 300) imageUrl = fileUrl;
        }
    }
    if (imageUrl.empty()) {
        std::ifstream f(image, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        const std::string bytes = ss.str();
        if (bytes.empty() || bytes.size() > 8u * 1024 * 1024) {
            set(Stage::Failed, "Could not send the picture (upload failed and it is too big to send inline)");
            return;
        }
        imageUrl = "data:" + mime + ";base64," + base64(bytes);
    }
    if (cancel_) {
        set(Stage::Cancelled, "");
        return;
    }

    // 2. Queue the job. A small mesh and texture are plenty for voxels.
    const std::string body = "{\"image_url\":\"" + imageUrl +
                             "\",\"resolution\":1024,\"decimation_target\":30000,\"texture_size\":1024,\"seed\":1}";
    const fs::path req = writeBody(".fal-request.json", body);
    bodies.paths.push_back(req);
    int code = curl({"-X", "POST", std::string(kQueue) + kModel, "-H", auth, "-H", "Content-Type: application/json",
                     "--data-binary", "@" + req.string()},
                    out);
    if (code < 200 || code >= 300) {
        set(Stage::Failed, code == 401 || code == 403 ? "fal.ai did not accept the API key"
                           : code == 0              ? "Could not reach fal.ai: " + firstLine(out)
                                                    : "fal.ai refused the job (" + std::to_string(code) + "): " + firstLine(out));
        return;
    }
    const std::string statusUrl = jsonString(out, "status_url"), responseUrl = jsonString(out, "response_url"),
                      cancelUrl = jsonString(out, "cancel_url");
    if (statusUrl.empty() || responseUrl.empty()) {
        set(Stage::Failed, "Unexpected answer from fal.ai: " + firstLine(out));
        return;
    }
    set(Stage::Queued, "", jsonInt(out, "queue_position"));

    // 3. Wait for it (TRELLIS.2 takes about half a minute to a few minutes).
    for (;;) {
        for (int i = 0; i < 20 && !cancel_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (cancel_) {
            if (!cancelUrl.empty()) curl({"-X", "PUT", cancelUrl, "-H", auth}, out);
            set(Stage::Cancelled, "");
            return;
        }
        code = curl({statusUrl, "-H", auth}, out);
        if (code == 0) continue;  // a dropped connection: try again
        const std::string s = jsonString(out, "status");
        const std::string err = jsonString(out, "error");
        if (!err.empty()) {
            set(Stage::Failed, "fal.ai: " + err);
            return;
        }
        if (s == "COMPLETED") break;
        if (s == "IN_QUEUE") set(Stage::Queued, "", jsonInt(out, "queue_position"));
        if (s == "IN_PROGRESS") set(Stage::Running, "");
        if (code >= 400) {
            set(Stage::Failed, "fal.ai (" + std::to_string(code) + "): " + firstLine(out));
            return;
        }
    }

    // 4. The result and its mesh.
    set(Stage::Downloading, "");
    code = curl({responseUrl, "-H", auth}, out);
    const size_t glbAt = out.find("\"model_glb\"");
    const std::string glbUrl = glbAt == std::string::npos ? std::string() : jsonString(out, "url", glbAt);
    if (code < 200 || code >= 300 || glbUrl.empty()) {
        const std::string detail = jsonString(out, "detail");
        set(Stage::Failed, "No model came back: " + (detail.empty() ? firstLine(out) : detail));
        return;
    }
    const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch()).count();
    const fs::path mesh = fs::path(outDir) / (image.stem().string() + "-" + std::to_string(stamp) + ".glb");
    code = curl({"-L", "-o", mesh.string(), glbUrl}, out);
    if (code < 200 || code >= 300 || !fs::exists(mesh, ec)) {
        set(Stage::Failed, "Could not download the model (" + std::to_string(code) + ")");
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.meshPath = mesh.string();
    }
    set(Stage::Done, "Saved " + mesh.filename().string());
}
