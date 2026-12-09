#include "abuxr/scene/blender_sync_server.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstring>

namespace abuxr {

namespace {

constexpr char kMagic[4] = {'A', 'B', 'U', 'X'};
constexpr uint32_t kProtoVersion = 1;

#pragma pack(push, 1)
struct PacketHeader {
    char magic[4];
    uint32_t version;
    uint32_t msg_type;
    uint32_t payload_bytes;
};
#pragma pack(pop)
static_assert(sizeof(PacketHeader) == 16, "ABUXR_SCENE_V1 header must be 16 bytes");

bool recvExact(SOCKET s, void* dst, size_t bytes) {
    uint8_t* out = static_cast<uint8_t*>(dst);
    size_t got = 0;
    while (got < bytes) {
        const int n = recv(s, reinterpret_cast<char*>(out + got), static_cast<int>(bytes - got), 0);
        if (n <= 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

SceneLayerTag layerFromStr(const std::string& s) {
    if (s == "FG" || s == "Foreground") return SceneLayerTag::Foreground;
    if (s == "SHADOW_CATCHER" || s == "ShadowCatcher") return SceneLayerTag::ShadowCatcher;
    if (s == "REFLECTOR" || s == "Reflector") return SceneLayerTag::Reflector;
    if (s == "OCCLUDER" || s == "Occluder") return SceneLayerTag::Occluder;
    return SceneLayerTag::Background;
}

} // namespace

BlenderSyncServer::BlenderSyncServer(SceneManager& scene)
    : scene_(scene) {}

BlenderSyncServer::~BlenderSyncServer() {
    stop();
}

bool BlenderSyncServer::start(uint16_t tcp_port) {
    stop();

    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) {
        std::lock_guard<std::mutex> lock(err_mutex_);
        last_error_ = "TCP socket() failed";
        return false;
    }

    BOOL reuse = TRUE;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(tcp_port);

    if (bind(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR ||
        listen(sock, 8) == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        closesocket(sock);
        std::lock_guard<std::mutex> lock(err_mutex_);
        last_error_ = "TCP bind/listen failed on port " + std::to_string(tcp_port) + " (WSA " + std::to_string(err) + ")";
        return false;
    }

    port_ = tcp_port;
    listen_sock_ = static_cast<uintptr_t>(sock);
    running_.store(true);
    {
        std::lock_guard<std::mutex> lock(err_mutex_);
        last_error_.clear();
    }
    accept_thread_ = std::thread(&BlenderSyncServer::acceptLoop, this);
    return true;
}

void BlenderSyncServer::stop() {
    running_.store(false);
    if (listen_sock_ != ~uintptr_t(0)) {
        closesocket(static_cast<SOCKET>(listen_sock_));
        listen_sock_ = ~uintptr_t(0);
    }
    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
}

std::string BlenderSyncServer::lastError() const {
    std::lock_guard<std::mutex> lock(err_mutex_);
    return last_error_;
}

void BlenderSyncServer::acceptLoop() {
    SOCKET ls = static_cast<SOCKET>(listen_sock_);
    while (running_.load()) {
        sockaddr_in cli{};
        int cli_len = sizeof(cli);
        SOCKET cs = accept(ls, reinterpret_cast<sockaddr*>(&cli), &cli_len);
        if (cs == INVALID_SOCKET) {
            break;
        }
        std::thread(&BlenderSyncServer::handleClient, this, static_cast<uintptr_t>(cs)).detach();
    }
}

void BlenderSyncServer::handleClient(uintptr_t client_sock) {
    active_clients_.fetch_add(1);
    SOCKET cs = static_cast<SOCKET>(client_sock);

    DWORD timeout_ms = 5000;
    setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

    while (running_.load()) {
        PacketHeader hdr{};
        if (!recvExact(cs, &hdr, sizeof(hdr))) break;
        if (std::memcmp(hdr.magic, kMagic, 4) != 0 || hdr.version != kProtoVersion) {
            break;
        }
        if (hdr.payload_bytes > 128U * 1024U * 1024U) {
            break;
        }

        std::vector<uint8_t> payload(hdr.payload_bytes);
        if (hdr.payload_bytes > 0 && !recvExact(cs, payload.data(), hdr.payload_bytes)) {
            break;
        }

        if (hdr.msg_type == static_cast<uint32_t>(BlenderSyncMsgType::Ping)) {
            const char pong[4] = {'P', 'O', 'N', 'G'};
            send(cs, pong, 4, 0);
            packets_rx_.fetch_add(1);
            continue;
        }

        if (processPacket(hdr.msg_type, payload.data(), payload.size())) {
            packets_rx_.fetch_add(1);
        }
    }

    closesocket(cs);
    active_clients_.fetch_sub(1);
}

bool BlenderSyncServer::processPacket(uint32_t msg_type, const uint8_t* payload, size_t payload_bytes) {
    if (msg_type == static_cast<uint32_t>(BlenderSyncMsgType::ClearScene)) {
        scene_.clear();
        return true;
    }

    if (msg_type == static_cast<uint32_t>(BlenderSyncMsgType::TransformDelta)) {
        try {
            const auto j = nlohmann::json::parse(payload, payload + payload_bytes);
            if (!j.is_array()) return false;
            for (const auto& item : j) {
                const std::string name = item.value("name", "");
                if (name.empty() || !item.contains("transform") || item["transform"].size() != 16) continue;
                glm::mat4 m(1.0f);
                for (int c = 0; c < 4; ++c)
                    for (int r = 0; r < 4; ++r)
                        m[c][r] = item["transform"][c * 4 + r].get<float>();
                scene_.updateTransformByName(name, m);
            }
            return true;
        } catch (...) {
            return false;
        }
    }

    if (msg_type == static_cast<uint32_t>(BlenderSyncMsgType::FullSceneSync) ||
        msg_type == static_cast<uint32_t>(BlenderSyncMsgType::ObjectUpsert)) {
        if (!payload || payload_bytes < sizeof(uint32_t)) return false;

        uint32_t json_len = 0;
        std::memcpy(&json_len, payload, sizeof(uint32_t));
        if (sizeof(uint32_t) + json_len > payload_bytes) return false;

        try {
            const char* jptr = reinterpret_cast<const char*>(payload + sizeof(uint32_t));
            const auto j = nlohmann::json::parse(jptr, jptr + json_len);

            SceneObject obj;
            obj.name = j.value("name", "BlenderMesh");
            obj.semantic_id = static_cast<uint16_t>(j.value("semantic_id", 1));
            obj.semantic_label = j.value("semantic_label", "");
            obj.layer = layerFromStr(j.value("layer", std::string("BG")));
            obj.roughness = j.value("roughness", 0.5f);
            obj.metallic = j.value("metallic", 0.0f);
            obj.visible = j.value("visible", true);

            if (j.contains("base_color") && j["base_color"].size() >= 3) {
                obj.base_color.r = j["base_color"][0].get<float>();
                obj.base_color.g = j["base_color"][1].get<float>();
                obj.base_color.b = j["base_color"][2].get<float>();
                obj.base_color.a = (j["base_color"].size() >= 4) ? j["base_color"][3].get<float>() : 1.0f;
            }
            if (j.contains("transform") && j["transform"].size() == 16) {
                for (int c = 0; c < 4; ++c)
                    for (int r = 0; r < 4; ++r)
                        obj.transform[c][r] = j["transform"][c * 4 + r].get<float>();
            }

            const size_t vcount = j.value("vertex_count", 0ULL);
            const size_t icount = j.value("index_count", 0ULL);
            const size_t vbytes = vcount * sizeof(Vertex3D);
            const size_t ibytes = icount * sizeof(uint32_t);
            const size_t data_offset = sizeof(uint32_t) + json_len;

            if (data_offset + vbytes + ibytes > payload_bytes) {
                return false;
            }

            obj.vertices.resize(vcount);
            if (vbytes > 0) {
                std::memcpy(obj.vertices.data(), payload + data_offset, vbytes);
            }
            obj.indices.resize(icount);
            if (ibytes > 0) {
                std::memcpy(obj.indices.data(), payload + data_offset + vbytes, ibytes);
            }

            if (msg_type == static_cast<uint32_t>(BlenderSyncMsgType::FullSceneSync)) {
                scene_.clear();
            }
            scene_.upsertObject(std::move(obj));
            return true;
        } catch (...) {
            return false;
        }
    }

    return false;
}

std::vector<uint8_t> BlenderSyncServer::packClearPacket() {
    std::vector<uint8_t> pkt(sizeof(PacketHeader), 0);
    PacketHeader hdr{};
    std::memcpy(hdr.magic, kMagic, 4);
    hdr.version = kProtoVersion;
    hdr.msg_type = static_cast<uint32_t>(BlenderSyncMsgType::ClearScene);
    hdr.payload_bytes = 0;
    std::memcpy(pkt.data(), &hdr, sizeof(hdr));
    return pkt;
}

std::vector<uint8_t> BlenderSyncServer::packObjectPacket(BlenderSyncMsgType msg_type, const SceneObject& obj) {
    nlohmann::json j;
    j["name"] = obj.name;
    j["semantic_id"] = obj.semantic_id;
    j["semantic_label"] = obj.semantic_label;
    j["layer"] = layerTagName(obj.layer);
    j["roughness"] = obj.roughness;
    j["metallic"] = obj.metallic;
    j["visible"] = obj.visible;
    j["base_color"] = { obj.base_color.r, obj.base_color.g, obj.base_color.b, obj.base_color.a };

    std::vector<float> t16(16);
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            t16[c * 4 + r] = obj.transform[c][r];
    j["transform"] = t16;
    j["vertex_count"] = obj.vertices.size();
    j["index_count"] = obj.indices.size();

    const std::string jstr = j.dump();
    const uint32_t jlen = static_cast<uint32_t>(jstr.size());
    const size_t vbytes = obj.vertices.size() * sizeof(Vertex3D);
    const size_t ibytes = obj.indices.size() * sizeof(uint32_t);
    const uint32_t payload_bytes = static_cast<uint32_t>(sizeof(uint32_t) + jlen + vbytes + ibytes);

    std::vector<uint8_t> pkt(sizeof(PacketHeader) + payload_bytes);
    PacketHeader hdr{};
    std::memcpy(hdr.magic, kMagic, 4);
    hdr.version = kProtoVersion;
    hdr.msg_type = static_cast<uint32_t>(msg_type);
    hdr.payload_bytes = payload_bytes;

    size_t off = 0;
    std::memcpy(pkt.data() + off, &hdr, sizeof(hdr)); off += sizeof(hdr);
    std::memcpy(pkt.data() + off, &jlen, sizeof(jlen)); off += sizeof(jlen);
    std::memcpy(pkt.data() + off, jstr.data(), jlen); off += jlen;
    if (vbytes > 0) {
        std::memcpy(pkt.data() + off, obj.vertices.data(), vbytes);
        off += vbytes;
    }
    if (ibytes > 0) {
        std::memcpy(pkt.data() + off, obj.indices.data(), ibytes);
        off += ibytes;
    }
    return pkt;
}

} // namespace abuxr
