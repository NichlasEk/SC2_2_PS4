// LAN receiver adapted from the EutherPort Dark Messiah installer.
#include "OrbisRecompProvisioner/Provisioner.h"
#include "cracktro_ui.h"
#include "fs_utils.h"
#include "http_server.h"
#include "pad_input.h"
#include "sha256.h"
#include "tracker_audio.h"
#ifdef SC2_PRIVATE_ISO
#include <zlib.h>
#endif

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#ifdef __ORBIS__
#include <orbis/SystemService.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <set>

#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <signal.h>
#include <sys/time.h>
using namespace orbis_provisioner;

namespace {

bool ieqPrefix(const std::string& s, const char* prefix) {
    for (size_t i = 0; prefix[i]; ++i) {
        if (i >= s.size()) return false;
        char a = s[i], b = prefix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

bool sendAll(int fd, const void* buf, size_t len) {
    const auto* p = static_cast<const uint8_t*>(buf);
    while (len > 0) {
        ssize_t n = send(fd, p, len, 0);
        if (n <= 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

void sendText(int fd, int code, const char* status, const char* ctype, const std::string& body) {
    char hdr[512];
    int n = std::snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
        code, status, ctype, body.size());
    if (n > 0) sendAll(fd, hdr, static_cast<size_t>(n));
    if (!body.empty()) sendAll(fd, body.data(), body.size());
}
bool sendFile(int fd, const std::string& path, const char* ctype) {
    uint64_t sz = 0;
    if (!GetFileSize(path, sz)) return false;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    const bool is_static_blob = (path.size() >= 3 && (path.compare(path.size() - 3, 3, ".gz") == 0 ||
                                 path.compare(path.size() - 4, 4, ".png") == 0 ||
                                 path.compare(path.size() - 4, 4, ".jpg") == 0 ||
                                 path.compare(path.size() - 4, 4, ".ogg") == 0));
    char hdr[512];
    int hn = std::snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %llu\r\nCache-Control: %s\r\nConnection: close\r\n\r\n",
        ctype, static_cast<unsigned long long>(sz),
        is_static_blob ? "public, max-age=3600" : "no-store");
    bool ok = (hn > 0) && sendAll(fd, hdr, static_cast<size_t>(hn));
    std::vector<uint8_t> buf(65536);
    while (ok) {
        size_t n = fread(buf.data(), 1, buf.size(), f);
        if (n == 0) break;
        ok = sendAll(fd, buf.data(), n);
    }
    fclose(f);
    return ok;
}

std::string urlDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int h = hex(s[i + 1]), l = hex(s[i + 2]);
            if (h >= 0 && l >= 0) {
                out.push_back(static_cast<char>((h << 4) | l));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i] == '+' ? ' ' : s[i]);
    }
    return out;
}

bool safeRelative(const std::string& s) {
    if (s.empty() || s[0] == '/' || s.find("..") != std::string::npos || s.find('\\') != std::string::npos)
        return false;
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7F) return false;
    }
    return true;
}


#ifdef SC2_PUBLIC_ISO
constexpr const char* package = "StarCraft2-PS4-Local.pkg (USB)";
constexpr const char* edition = "Game data";
#elif defined(SC2_TRIAL)
constexpr const char* package = "StarCraft2-PS4-Local-MenuFix.pkg";
constexpr const char* edition = "Local";
#elif defined(SC2_LOCAL)
constexpr const char* package = "StarCraft2-PS4-Local.pkg";
constexpr const char* edition = "Local";
#else
constexpr const char* package = "StarCraft2-PS4-Online-Alpha5l.pkg";
constexpr const char* edition = "Alpha 5l";
#endif
class Installer {
public:
    Installer(std::string assets, std::string root, SharedProvisionerState& state)
        : assets_(assets), data_root_(root), state_(state) {
        FILE* input = fopen((assets_ + "/allowed.tsv").c_str(), "rb");
        if (!input) return;
        char line[2048], digest[65];
        while (fgets(line, sizeof(line), input)) {
            unsigned long long bytes;
            int pos = 0;
            if (sscanf(line, "%llu %64s %n", &bytes, digest, &pos) != 2 || !pos) { files_.clear(); break; }
            std::string name(line + pos);
            if (!name.empty() && name.back() == '\n') name.pop_back();
            bool known = name.rfind("sc2/", 0) == 0 || name == std::string("pkg/") + package;
            if (!known || !safeRelative(name) || strlen(digest) != 64 || !files_.emplace(name, Entry{bytes, digest}).second) {
                files_.clear();
                break;
            }
        }
        if (ferror(input)) files_.clear();
        fclose(input);
        state_.verification.required_count = files_.size();
        for (const auto& entry : files_) total_ += entry.second.size;
        for (const char* label : {"Campaigns", "Maps", "Mods", "Versions", "Support",
                                  "sc2-spirv.pak", "sc2-gcn.pak", "Game PKG"}) {
#ifdef SC2_PUBLIC_ISO
            if (std::string(label) == "Game PKG") continue;
#endif
            if (std::string(label) == "Maps") {
                auto first = files_.lower_bound("sc2/Maps/");
                if (first == files_.end() || first->first.rfind("sc2/Maps/", 0) != 0) continue;
            }
            FileVerifyStatus row;
            row.relative_path = label;
            state_.verification.files.push_back(row);
        }
    }

    bool hasManifest() const {
#ifdef SC2_PUBLIC_ISO
        for (const auto& file : files_)
            if (file.first.rfind("sc2/", 0) != 0) return false;
        return files_.size() == 41 &&
#else
        return files_.count(std::string("pkg/") + package) &&
#endif
               files_.count("sc2/sc2-spirv.pak") && files_.count("sc2/sc2-gcn.pak") &&
               files_.count("sc2/Versions/Base15405/SC2.exe");
    }

    bool verify(const std::string& path) {
        const auto entry = files_.find(path);
        if (entry == files_.end()) return false;
        setStatus(ProvisionerPhase::kVerifying, "SHA-256 " + path, double(verified_bytes_) / total_);
        uint64_t size;
        std::string sha;
        if (!GetFileSize(data_root_ + "/" + path, size) || size != entry->second.size ||
            !Sha256::HashFileHex(data_root_ + "/" + path, sha) || sha != entry->second.sha) return false;
        markVerified(path);
        return true;
    }

    ~Installer() { Stop(); }

    bool Start(uint16_t port) {
        listen_fd_ = socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ < 0) return false;
        int yes = 1;
        setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
#ifdef __ORBIS__
        addr.sin_addr.s_addr = INADDR_ANY;
#else
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#endif
        addr.sin_port = htons(port);
        if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 ||
            listen(listen_fd_, 32) < 0) {
            close(listen_fd_);
            listen_fd_ = -1;
            return false;
        }
        running_ = true;
        thread_ = std::thread([this] { runLoop(); });
        return true;
    }

    void Stop() {
        running_ = false;
        if (listen_fd_ >= 0) {
            shutdown(listen_fd_, SHUT_RDWR);
            close(listen_fd_);
        }
        if (thread_.joinable()) thread_.join();
        listen_fd_ = -1;
    }


private:
    void markVerified(const std::string& path) {
        if (verified_.insert(path).second) verified_bytes_ += files_.at(path).size;
        std::lock_guard<std::mutex> lk(state_.mu);
        for (auto& row : state_.verification.files) {
            std::string prefix = row.relative_path == "Game PKG" ? "pkg/" : "sc2/" + row.relative_path;
            bool found = false, ok = true;
            for (const auto& file : files_) {
                if (file.first.rfind(prefix, 0) != 0) continue;
                found = true;
                if (!verified_.count(file.first)) { ok = false; break; }
            }
            row.present = row.hash_ok = row.size_ok = found && ok;
        }
        state_.current_file.clear();
        state_.verification.verified_count = verified_.size();
        state_.progress = double(verified_bytes_) / total_;
        state_.status_message = "Verified " + std::to_string(verified_.size()) + " / " + std::to_string(files_.size());
        state_.error_message.clear();
    }

    void setStatus(ProvisionerPhase phase, const std::string& msg, double progress, const std::string& err = {}) {
        std::lock_guard<std::mutex> lk(state_.mu);
        state_.current_file.clear();
        state_.speed_mbps = 0;
        state_.phase = phase;
        state_.status_message = msg;
        state_.progress = progress;
        state_.error_message = err;
    }

    void runLoop() {
        while (running_) {
            sockaddr_in cli{};
            socklen_t clen = sizeof(cli);
            int fd = accept(listen_fd_, reinterpret_cast<sockaddr*>(&cli), &clen);
            if (fd < 0) {
                if (!running_) break;
                continue;
            }
            timeval timeout{30, 0};
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
            handleClient(fd);
            close(fd);
        }
    }

#ifdef SC2_PRIVATE_ISO
    static ssize_t readPacked(FILE* file, uint8_t* out, size_t want) {
        uint32_t size;
        if (fread(&size, sizeof(size), 1, file) != 1 || !size || size > 270000) return -1;
        std::vector<uint8_t> input(size);
        if (fread(input.data(), 1, size, file) != size) return -1;
        z_stream z{};
        if (inflateInit(&z) != Z_OK) return -1;
        z.next_in = input.data();
        z.avail_in = size;
        z.next_out = out;
        z.avail_out = want;
        bool ok = inflate(&z, Z_FINISH) == Z_STREAM_END && !z.avail_in && !z.avail_out;
        inflateEnd(&z);
        return ok ? ssize_t(want) : -1;
    }
#endif

    bool streamToFile(int fd, const std::string& initial, uint64_t content_len,
                      const std::string& dest, const std::string& label, const std::string& expected,
                      FILE* source = nullptr, uint64_t at = 0, bool block = false) {
        if (!EnsureParentDirectory(dest)) return false;
        const std::string tmp = dest + ".part";
        constexpr uint64_t chunk = 4194304;
        FILE* f = fopen(tmp.c_str(), block && at != chunk ? "r+b" : "wb");
        if (!f) return false;
        Sha256 sha;
        uint64_t got = 0;
        auto writeChunk = [&](const uint8_t* data, size_t n) -> bool {
            if (fwrite(data, 1, n, f) != n) return false;
            if (!block) sha.Update(data, n);
            got += n;
            return true;
        };
        bool ok = !block || fseek(f, static_cast<long>(at), SEEK_SET) == 0;
        if (ok && !initial.empty()) {
            size_t take = std::min<uint64_t>(initial.size(), content_len);
            ok = writeChunk(reinterpret_cast<const uint8_t*>(initial.data()), take);
        }
        std::vector<uint8_t> buf(262144);
        auto t0 = std::chrono::steady_clock::now();
        while (ok && got < content_len) {
            size_t want = std::min<uint64_t>(buf.size(), content_len - got);
            ssize_t n;
#ifdef SC2_PRIVATE_ISO
            if (source) n = readPacked(source, buf.data(), want);
            else
#endif
            n = recv(fd, buf.data(), want, 0);
            if (n <= 0) { ok = false; break; }
            ok = writeChunk(buf.data(), static_cast<size_t>(n));
            auto now = std::chrono::steady_clock::now();
            double secs = std::chrono::duration<double>(now - t0).count();
            {
                std::lock_guard<std::mutex> lk(state_.mu);
                state_.phase = ProvisionerPhase::kReceivingFile;
                state_.current_file = label;
                state_.progress = double(verified_bytes_ + got + (at ? at - chunk : 0)) / total_;
                state_.speed_mbps = secs > 0.1 ? (double(got) / (1024.0 * 1024.0)) / secs : 0.0;
                state_.status_message = "Receiving " + label;
            }
        }
        const bool closed = (fclose(f) == 0);
        if (!ok || !closed || got != content_len) {
            remove(tmp.c_str());
            return false;
        }
        if (block && at) return true;
        std::string hash;
        if (block) {
            setStatus(ProvisionerPhase::kVerifying, "SHA-256 " + label, double(verified_bytes_) / total_);
            if (!Sha256::HashFileHex(tmp, hash)) hash.clear();
        } else hash = sha.FinalHex();
        if (hash != expected || rename(tmp.c_str(), dest.c_str()) != 0) {
            remove(tmp.c_str());
            return false;
        }
        return true;
    }

    void handleClient(int fd) {
        std::string req;
        req.reserve(4096);
        char tmp[2048];
        size_t hdr_end = std::string::npos;
        while (req.size() < 32768) {
            ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
            if (n <= 0) return;
            req.append(tmp, static_cast<size_t>(n));
            hdr_end = req.find("\r\n\r\n");
            if (hdr_end != std::string::npos) break;
        }
        if (hdr_end == std::string::npos) return;

        std::string header = req.substr(0, hdr_end);
        std::string initial = req.substr(hdr_end + 4);
        size_t line_end = header.find("\r\n");
        std::string first_line = (line_end == std::string::npos) ? header : header.substr(0, line_end);
        size_t sp1 = first_line.find(' ');
        size_t sp2 = (sp1 == std::string::npos) ? std::string::npos : first_line.find(' ', sp1 + 1);
        if (sp1 == std::string::npos || sp2 == std::string::npos) return;
        std::string method = first_line.substr(0, sp1);
        std::string full_path = first_line.substr(sp1 + 1, sp2 - sp1 - 1);
        std::string path = full_path;
        std::string query;
        auto qpos = full_path.find('?');
        if (qpos != std::string::npos) {
            path = full_path.substr(0, qpos);
            query = full_path.substr(qpos + 1);
        }

        uint64_t content_len = 0;
        size_t pos = (line_end == std::string::npos) ? header.size() : line_end + 2;
        while (pos < header.size()) {
            size_t next = header.find("\r\n", pos);
            std::string line = header.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
            if (ieqPrefix(line, "Content-Length:")) {
                content_len = std::strtoull(line.c_str() + 15, nullptr, 10);
            }
            if (next == std::string::npos) break;
            pos = next + 2;
        }

        if (method == "GET" && (path == "/" || path == "/index.html")) {
            if (!sendFile(fd, assets_ + "/site.html", "text/html; charset=utf-8"))
                sendText(fd, 404, "Not Found", "text/plain", "Missing site.html");
            return;
        }
        if (method == "GET" && path == "/status") {
            char js[128];
            std::snprintf(js, sizeof(js), "{\"phase\":%u,\"progress\":%.4f,\"done\":%s}",
                static_cast<unsigned>(state_.phase), state_.progress,
                state_.provisioning_done ? "true" : "false");
            sendText(fd, 200, "OK", "application/json", js);
            return;
        }

        if (method == "GET" && (path == "/build/install-disc.js" || path == "/build/read-disc.js" || path == "/build/disc.js" ||
                                path == "/build/disc.wasm")) {
            const char *type = path == "/build/disc.wasm" ? "application/wasm" : "application/javascript";
            if (!sendFile(fd, assets_ + path, type))
                sendText(fd, 404, "Not Found", "text/plain", "Missing DVD reader");
            return;
        }
        if (method == "GET" && (path == "/assets/bg.jpg" || path == "/assets/art.png" || path == "/media.json")) {
            auto type = path == "/media.json" ? "application/json" :
                        path == "/assets/bg.jpg" ? "image/jpeg" : "image/png";
            if (!sendFile(fd, assets_ + path, type))
                sendText(fd, 404, "Not Found", "text/plain", "Missing installer asset");
            return;
        }
        if (method == "POST" && path == "/finish") {
            if (verified_.size() != files_.size()) {
                sendText(fd, 409, "Conflict", "text/plain", "Incomplete installation");
                return;
            }
            if (!EnsureDirectoryExists(data_root_ + "/sc2/Users") ||
                !EnsureDirectoryExists(data_root_ + "/sc2/Temp")) {
                sendText(fd, 500, "Error", "text/plain", "Cannot create game directories");
                return;
            }
            setStatus(ProvisionerPhase::kComplete, "Verified", 1.0);
            sendText(fd, 200, "OK", "application/json", "{\"done\":true}");
            state_.provisioning_done = true;
            return;
        }
        if ((method == "GET" && path == "/has") || (method == "POST" &&
            (path == "/upload/file"
#if defined(SC2_PUBLIC_ISO) || defined(SC2_PRIVATE_ISO)
             || path == "/block"
#endif
#ifdef SC2_PRIVATE_ISO
             || path == "/copy"
#endif
            ))) {
            auto end = query.find('&');
            std::string rel = query.rfind("path=", 0) == 0 ? urlDecode(query.substr(5, end == std::string::npos ? end : end - 5)) : "";
            auto found = files_.find(rel);
            if (found == files_.end()) {
                sendText(fd, 400, "Bad Request", "text/plain", "Unknown disc file");
                return;
            }
            if (verified_.erase(rel)) verified_bytes_ -= found->second.size;
            if (method == "GET") {
                sendText(fd, 200, "OK", "application/json", verify(rel) ? "{\"has\":true}" : "{\"has\":false}");
                return;
            }
            const auto& entry = found->second;
            const auto dest = data_root_ + "/" + rel;
            bool ok = false;
#if defined(SC2_PUBLIC_ISO) || defined(SC2_PRIVATE_ISO)
            if (path == "/block") {
                // StormLib rewrites the header. Require consecutive body blocks,
                // then accept block zero exactly once and verify the whole file.
                constexpr uint64_t chunk = 4194304;
                auto offset = end == std::string::npos ? "" : query.substr(end);
                auto next = blockNext_.find(rel);
                uint64_t at = offset == "&at=4194304" ? chunk :
                    (next == blockNext_.end() ? entry.size : next->second);
                if (entry.size > chunk && at < entry.size && offset == "&at=" + std::to_string(at) &&
                    content_len == std::min(chunk, entry.size - at)) {
                    blockNext_.erase(rel);
                    ok = streamToFile(fd, initial, content_len, dest, rel, entry.sha, nullptr, at, true);
                    if (ok && at) {
                        blockNext_[rel] = at + content_len == entry.size ? 0 : at + content_len;
                        sendText(fd, 200, "OK", "application/json", "{\"ok\":true}");
                        return;
                    }
                }
            } else
#endif
#ifdef SC2_PRIVATE_ISO
            if (path == "/copy") {
                std::string asset;
                if (rel == std::string("pkg/") + package) asset = "game.dat";
                if (rel == "sc2/sc2-gcn.pak") asset = "gcn.dat";
                if (rel == "sc2/sc2-spirv.pak") asset = "spirv.dat";
                if (!asset.empty() && !content_len && initial.empty()) {
                    FILE* source = fopen((assets_ + "/private/" + asset).c_str(), "rb");
                    if (source) {
                        blockNext_.erase(rel);
                        ok = streamToFile(fd, {}, entry.size, dest, rel, entry.sha, source);
                        fclose(source);
                    }
                }
            } else
#endif
            if (content_len == entry.size) {
                blockNext_.erase(rel);
                ok = streamToFile(fd, initial, content_len, dest, rel, entry.sha);
            }
            if (!ok) {
                setStatus(ProvisionerPhase::kError, "Retry transfer", 0, "Check file and disk space");
                sendText(fd, 400, "Bad Request", "text/plain", "Invalid game file");
                return;
            }
            markVerified(rel);
            sendText(fd, 200, "OK", "application/json", "{\"ok\":true}");
            return;
        }
        sendText(fd, 404, "Not Found", "text/plain", "Not found");
    }

    struct Entry { uint64_t size; std::string sha; };
    std::map<std::string, Entry> files_;
    std::map<std::string, uint64_t> blockNext_;
    std::set<std::string> verified_;
    uint64_t total_ = 0, verified_bytes_ = 0;
    std::string assets_, data_root_;
    SharedProvisionerState& state_;
    int listen_fd_ = -1;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace


int main(int argc, char** argv) {
    std::string assets = "/app0", root = "/data";
    uint16_t port = 8080;
#ifndef __ORBIS__
    if (argc != 4) return 2;
    assets = argv[1];
    root = argv[2];
    port = static_cast<uint16_t>(std::stoi(argv[3]));
#endif
    signal(SIGPIPE, SIG_IGN);
    SharedProvisionerState state;
    Installer server(assets, root, state);
    if (!server.hasManifest()) return 1;
#ifdef __ORBIS__
    state.local_ip = DetectLocalIpv4Address();
#endif
    state.url = "http://" + state.local_ip + ":" + std::to_string(port);
    if (!server.Start(port)) return 1;
    printf("EutherPort SC2 %s\n", state.url.c_str());
    fflush(stdout);
#ifdef __ORBIS__
    GameManifest manifest{};
    manifest.title = std::string("StarCraft II - ") + edition;
    manifest.title_id = "EPRT00007";
    manifest.presenter = "EUTHERPORT";
    manifest.ready_title = edition;
    manifest.ready_package = package;
    manifest.single_file_upload = true;
#ifdef SC2_PUBLIC_ISO
    manifest.display_hint = "OPEN " + state.url + " IN FIREFOX   *   SELECT YOUR TWO GRAPHICS PACKS AND US DVD ISO   *   ";
#elif defined(SC2_PRIVATE_ISO)
    manifest.display_hint = "OPEN " + state.url + " IN FIREFOX   *   SELECT YOUR US WOL DVD ISO   *   PRIVATE TEST   *   ";
#elif defined(SC2_TRIAL)
    manifest.display_hint = "OPEN " + state.url + " IN FIREFOX   *   TEST US DVD ISO THEN SELECT LOCAL FOLDER   *   ";
#else
    manifest.display_hint = "OPEN " + state.url + " IN FIREFOX ON YOUR PC   *   SELECT THE "
                            + (std::string(edition) == "Local" ? "LOCAL" : "ALPHA5L") + " FOLDER   *   ";
#endif
    CracktroUi ui;
    TrackerAudio audio;
    PadInput pad;
    if (!ui.Init(state.url)) return 1;
    sceSystemServiceHideSplashScreen();
    pad.Init();
    audio.Start(nullptr, 0, assets + "/sc2-hyperion.mod");
    bool stopped = false;
    for (;;) {
        if (pad.Poll().toggle_mute) {
            state.audio_muted = !state.audio_muted.load();
            audio.SetMuted(state.audio_muted.load());
        }
        if (!stopped && state.provisioning_done) {
            server.Stop();
            stopped = true;
        }
        ui.RenderFrame(manifest, state);
        timespec delay{0, 16000000};
        nanosleep(&delay, nullptr);
    }
#else
    while (!state.provisioning_done) usleep(10000);
    server.Stop();
#endif
}
