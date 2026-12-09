#pragma once

#include <glm/glm.hpp>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace abuxr {

enum class SceneLayerTag : uint32_t {
    Background = 0,
    Foreground = 1,
    ShadowCatcher = 2,
    Reflector = 3,
    Occluder = 4,
};

inline const char* layerTagName(SceneLayerTag tag) {
    switch (tag) {
        case SceneLayerTag::Background:    return "BG";
        case SceneLayerTag::Foreground:    return "FG";
        case SceneLayerTag::ShadowCatcher: return "ShadowCatcher";
        case SceneLayerTag::Reflector:     return "Reflector";
        case SceneLayerTag::Occluder:      return "Occluder";
        default:                           return "BG";
    }
}

struct Vertex3D {
    glm::vec3 pos{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
};
static_assert(sizeof(Vertex3D) == 32, "Vertex3D must remain tightly packed 32 bytes for GPU & Blender IPC");

struct SceneObject {
    uint32_t object_id = 1;
    uint16_t semantic_id = 1;
    std::string name;
    std::string semantic_label;
    SceneLayerTag layer = SceneLayerTag::Background;
    bool visible = true;

    glm::mat4 transform{1.0f};
    glm::vec4 base_color{0.6f, 0.6f, 0.65f, 1.0f};
    float roughness = 0.5f;
    float metallic = 0.0f;

    std::vector<Vertex3D> vertices;
    std::vector<uint32_t> indices;

    uint32_t packedId() const {
        return (static_cast<uint32_t>(semantic_id) << 16) | (object_id & 0xFFFFU);
    }
};

struct SceneLight {
    std::string name = "KeyLight";
    glm::vec3 direction_or_pos{0.45f, 0.85f, 0.35f};
    glm::vec3 color{1.0f, 0.96f, 0.90f};
    float intensity = 1.25f;
    bool is_directional = true;
};

struct ActorCardConfig {
    bool enabled = true;
    glm::vec3 position_m{0.0f, 0.0f, 0.0f};
    float height_m = 1.85f;
    float aspect = 16.0f / 9.0f;
    bool face_camera = true;
    uint32_t key_mode = 2; // 0 = Opaque, 1 = Green CYC Preview, 2 = Dark-BG Preview Matte
    float chroma_thresh = 0.14f;
    bool auto_depth_split = false;
};

class SceneManager {
public:
    SceneManager() { loadDefaultVpStage(); }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        objects_.clear();
        lights_.clear();
        next_object_id_ = 1;
        revision_.fetch_add(1);
    }

    void loadDefaultVpStage();

    uint32_t upsertObject(SceneObject obj) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& existing : objects_) {
            if (existing.name == obj.name && !obj.name.empty()) {
                obj.object_id = existing.object_id;
                existing = std::move(obj);
                revision_.fetch_add(1);
                return existing.object_id;
            }
        }
        if (obj.object_id == 0) {
            obj.object_id = next_object_id_++;
        } else {
            next_object_id_ = std::max(next_object_id_, obj.object_id + 1);
        }
        const uint32_t assigned = obj.object_id;
        objects_.push_back(std::move(obj));
        revision_.fetch_add(1);
        return assigned;
    }

    bool updateTransformByName(const std::string& name, const glm::mat4& transform) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& obj : objects_) {
            if (obj.name == name) {
                obj.transform = transform;
                revision_.fetch_add(1);
                return true;
            }
        }
        return false;
    }

    void replaceScene(std::vector<SceneObject> objs, std::vector<SceneLight> lights) {
        std::lock_guard<std::mutex> lock(mutex_);
        objects_ = std::move(objs);
        lights_ = std::move(lights);
        uint32_t max_id = 0;
        for (uint32_t i = 0; i < objects_.size(); ++i) {
            if (objects_[i].object_id == 0) objects_[i].object_id = i + 1;
            max_id = std::max(max_id, objects_[i].object_id);
        }
        next_object_id_ = max_id + 1;
        revision_.fetch_add(1);
    }

    std::vector<SceneObject> snapshotObjects() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return objects_;
    }

    std::vector<SceneLight> snapshotLights() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return lights_;
    }

    template <typename Fn>
    void mutateObjects(Fn&& fn) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (fn(objects_)) {
            revision_.fetch_add(1);
        }
    }

    uint64_t revision() const { return revision_.load(); }
    void bumpRevision() { revision_.fetch_add(1); }

    ActorCardConfig& actorCard() { return actor_card_; }
    const ActorCardConfig& actorCard() const { return actor_card_; }

private:
    mutable std::mutex mutex_;
    std::vector<SceneObject> objects_;
    std::vector<SceneLight> lights_;
    uint32_t next_object_id_ = 1;
    std::atomic<uint64_t> revision_{1};
    ActorCardConfig actor_card_{};
};

} // namespace abuxr
