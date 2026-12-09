#include "abuxr/scene/blender_sync_server.h"
#include "abuxr/scene/scene_types.h"
#include "abuxr/scene/usd_scene_loader.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string>
#include <thread>

using namespace abuxr;

int main() {
    // 1. Test native C++ OpenUSD .usda parser
    const std::string usda = R"usda(#usda 1.0
(
    upAxis = "Y"
)
def Xform "StageRoot" {
    double3 xformOp:translate = (0, 0, 0)
    def Cube "BgArch" {
        double size = 2.0
        double3 xformOp:translate = (0, 1, -3)
        uniform string abu:layer = "BG"
        int abu:semanticId = 7
        string abu:semanticLabel = "basalt monolith"
        color3f[] primvars:displayColor = [(0.3, 0.4, 0.5)]
    }
    def Cylinder "FgPillar" {
        double radius = 0.3
        double height = 2.5
        double3 xformOp:translate = (-1.2, 1.25, 1.5)
        uniform string abu:layer = "FG"
        int abu:semanticId = 12
        string abu:semanticLabel = "foreground marble pillar"
    }
    def Mesh "TriRamp" {
        point3f[] points = [(0,0,0), (1,0,0), (0,1,0)]
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        uniform string abu:layer = "SHADOW_CATCHER"
        int abu:semanticId = 2
    }
    def DistantLight "Key" {
        float inputs:intensity = 1.8
    }
}
)usda";

    SceneManager scene;
    std::string err;
    if (!UsdSceneLoader::parseUsdaString(usda, scene, err)) {
        std::cerr << "[FAIL] parseUsdaString failed: " << err << "\n";
        return 1;
    }

    const auto objs = scene.snapshotObjects();
    if (objs.size() != 3) {
        std::cerr << "[FAIL] Expected 3 USD objects, got " << objs.size() << "\n";
        return 2;
    }
    if (objs[0].semantic_id != 7 || objs[0].layer != SceneLayerTag::Background ||
        std::abs(objs[0].transform[3][2] - (-3.0f)) > 1e-4f) {
        std::cerr << "[FAIL] BgArch attributes/transform mismatch\n";
        return 3;
    }
    if (objs[1].semantic_id != 12 || objs[1].layer != SceneLayerTag::Foreground) {
        std::cerr << "[FAIL] FgPillar semantic/layer mismatch\n";
        return 4;
    }
    if (objs[2].layer != SceneLayerTag::ShadowCatcher || objs[2].indices.size() != 3) {
        std::cerr << "[FAIL] TriRamp mesh/layer mismatch\n";
        return 5;
    }

    // 2. Test BlenderSyncServer TCP ABUXR_SCENE_V1 protocol
    BlenderSyncServer server(scene);
    constexpr uint16_t kTestPort = 18090;
    if (!server.start(kTestPort)) {
        std::cerr << "[FAIL] BlenderSyncServer failed to listen: " << server.lastError() << "\n";
        return 6;
    }

    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET cli = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(kTestPort);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (connect(cli, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::cerr << "[FAIL] TCP connect to BlenderSyncServer failed\n";
        closesocket(cli);
        server.stop();
        return 7;
    }

    SceneObject synced_cube;
    synced_cube.name = "BlenderLiveCube";
    synced_cube.semantic_id = 42;
    synced_cube.semantic_label = "neon crate";
    synced_cube.layer = SceneLayerTag::Foreground;
    UsdSceneLoader::makeCube(1.5f, synced_cube.vertices, synced_cube.indices);

    auto pkt_clear = BlenderSyncServer::packClearPacket();
    auto pkt_obj = BlenderSyncServer::packObjectPacket(BlenderSyncMsgType::ObjectUpsert, synced_cube);
    send(cli, reinterpret_cast<const char*>(pkt_clear.data()), static_cast<int>(pkt_clear.size()), 0);
    send(cli, reinterpret_cast<const char*>(pkt_obj.data()), static_cast<int>(pkt_obj.size()), 0);
    closesocket(cli);

    for (int i = 0; i < 40 && server.packetsReceived() < 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    server.stop();

    const auto post_objs = scene.snapshotObjects();
    if (post_objs.size() != 1 || post_objs[0].name != "BlenderLiveCube" ||
        post_objs[0].semantic_id != 42 || post_objs[0].layer != SceneLayerTag::Foreground) {
        std::cerr << "[FAIL] BlenderSyncServer did not update scene properly (count="
                  << post_objs.size() << ")\n";
        return 8;
    }

    std::cout << "[PASS] OpenUSD .usda parser & BlenderSyncServer ABUXR_SCENE_V1 TCP roundtrip verified.\n";
    return 0;
}
