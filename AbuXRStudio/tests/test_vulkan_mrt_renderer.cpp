#include "abuxr/render/scene_renderer.h"
#include "abuxr/scene/usd_scene_loader.h"
#include "abuxr/tracking_protocol.h"
#include "abuxr/vulkan_context.h"
#include "abuxr/vulkan_cuda_interop.h"

#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <iostream>

using namespace abuxr;

int main() {
    VulkanContext vk;
    if (!vk.initialize(nullptr, false)) {
        std::cerr << "[FAIL] VulkanContext headless init failed\n";
        return 1;
    }

    SharedGpuFrame cam_frame;
    if (!cam_frame.create(vk, 1920, 1080) ||
        !cam_frame.renderSyntheticPlateAndBlit(10, 0.0f, 0.0f)) {
        std::cerr << "[FAIL] SharedGpuFrame setup failed\n";
        return 2;
    }

    SceneManager scene;
    scene.clear();

    // Wide BG wall at Z = -3.0 (camera is at Z = +4.0 -> depth = 7.0 m)
    SceneObject bg_wall;
    bg_wall.object_id = 1;
    bg_wall.semantic_id = 3;
    bg_wall.name = "TestBgWall";
    bg_wall.layer = SceneLayerTag::Background;
    bg_wall.transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.5f, -3.0f)) *
                        glm::scale(glm::mat4(1.0f), glm::vec3(16.0f, 10.0f, 0.4f));
    bg_wall.base_color = { 0.4f, 0.5f, 0.7f, 1.0f };
    UsdSceneLoader::makeCube(1.0f, bg_wall.vertices, bg_wall.indices);
    scene.upsertObject(std::move(bg_wall));

    // FG cube on right side of frame (X = +1.35, Y = 1.5, Z = +1.0 -> depth ~ 2.5m)
    SceneObject fg_box;
    fg_box.object_id = 2;
    fg_box.semantic_id = 10;
    fg_box.name = "TestFgBox";
    fg_box.layer = SceneLayerTag::Foreground;
    fg_box.transform = glm::translate(glm::mat4(1.0f), glm::vec3(1.35f, 1.5f, 1.0f)) *
                       glm::scale(glm::mat4(1.0f), glm::vec3(1.2f, 2.2f, 1.0f));
    fg_box.base_color = { 0.8f, 0.4f, 0.2f, 1.0f };
    UsdSceneLoader::makeCube(1.0f, fg_box.vertices, fg_box.indices);
    scene.upsertObject(std::move(fg_box));

    SceneRenderer renderer;
    if (!renderer.initialize(vk, 1280, 720)) {
        std::cerr << "[FAIL] SceneRenderer::initialize failed\n";
        return 3;
    }

    CameraPose6DoF pose{};
    pose.valid = true;
    pose.position_m = { 0.0, 1.5, 4.0 };
    pose.orientation = TrackingProtocol::eulerDegToQuat(0.0, 0.0, 0.0);
    pose.focal_length_mm = 24.0;

    RenderParams rp{};
    rp.camera_mode = ViewportCameraMode::CameraComposition;
    rp.show_camera_card = true;
    rp.export_cuda_aovs = true;

    RenderStats stats{};
    if (!renderer.renderAllPasses(scene, pose, cam_frame, rp, stats)) {
        std::cerr << "[FAIL] renderAllPasses failed\n";
        return 4;
    }

    // 1. Center pixel in BG CUDA AOV should hit TestBgWall (semantic_id=3, depth ~ 6.8m)
    uint32_t bg_id = 0;
    float bg_depth = 0.0f;
    uint8_t bg_rgba[4]{};
    if (!renderer.readbackBgIdPixel(640, 360, bg_id) ||
        !renderer.readbackBgDepthPixel(640, 360, bg_depth) ||
        !renderer.readbackBgBeautyPixel(640, 360, bg_rgba)) {
        std::cerr << "[FAIL] CUDA BG readback failed\n";
        return 5;
    }
    const uint32_t bg_sem = (bg_id >> 16) & 0xFFFFU;
    if (bg_sem != 3 || bg_depth < 6.0f || bg_depth > 7.5f || bg_rgba[3] != 255) {
        std::cerr << "[FAIL] BG AOV mismatch: sem=" << bg_sem << " depth=" << bg_depth
                  << " alpha=" << static_cast<int>(bg_rgba[3]) << "\n";
        return 6;
    }

    // 2. Right side in FG CUDA AOV should hit TestFgBox (semantic_id=10, alpha=255, depth ~ 2.5m)
    uint32_t fg_id_hit = 0;
    float fg_depth_hit = 0.0f;
    uint8_t fg_rgba_hit[4]{};
    if (!renderer.readbackFgIdPixel(1000, 360, fg_id_hit) ||
        !renderer.readbackFgDepthPixel(1000, 360, fg_depth_hit) ||
        !renderer.readbackFgBeautyPixel(1000, 360, fg_rgba_hit)) {
        std::cerr << "[FAIL] CUDA FG hit readback failed\n";
        return 7;
    }
    const uint32_t fg_sem_hit = (fg_id_hit >> 16) & 0xFFFFU;
    if (fg_sem_hit != 10 || fg_depth_hit < 2.0f || fg_depth_hit > 3.5f || fg_rgba_hit[3] != 255) {
        std::cerr << "[FAIL] FG hit AOV mismatch: sem=" << fg_sem_hit << " depth=" << fg_depth_hit
                  << " alpha=" << static_cast<int>(fg_rgba_hit[3]) << "\n";
        return 8;
    }

    // 3. Top-left pixel in FG CUDA AOV should be empty holdout (id=0, alpha=0)
    uint32_t fg_id_empty = 999;
    uint8_t fg_rgba_empty[4]{ 255, 255, 255, 255 };
    if (!renderer.readbackFgIdPixel(50, 50, fg_id_empty) ||
        !renderer.readbackFgBeautyPixel(50, 50, fg_rgba_empty)) {
        std::cerr << "[FAIL] CUDA FG empty readback failed\n";
        return 9;
    }
    if (fg_id_empty != 0 || fg_rgba_empty[3] != 0) {
        std::cerr << "[FAIL] FG empty pixel not transparent: id=" << fg_id_empty
                  << " alpha=" << static_cast<int>(fg_rgba_empty[3]) << "\n";
        return 10;
    }

    if (stats.total_ms > 20.0) {
        std::cerr << "[FAIL] MRT + CUDA export exceeded 20ms budget: " << stats.total_ms << " ms\n";
        return 11;
    }

    std::cout << "[PASS] Vulkan 1.3 BG+FG MRT & Zero-Copy CUDA AOVs verified ("
              << stats.total_ms << " ms total | BG sem=" << bg_sem << " depth=" << bg_depth
              << "m | FG sem=" << fg_sem_hit << " depth=" << fg_depth_hit << "m)\n";
    return 0;
}
