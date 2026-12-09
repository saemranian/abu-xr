#pragma once

#include "abuxr/scene/scene_types.h"
#include <filesystem>
#include <string>
#include <vector>

namespace abuxr {

class UsdSceneLoader {
public:
    // Analytic mesh builders for low-poly USD primitives and default VP stage
    static void makePlane(float width, float depth, std::vector<Vertex3D>& out_v, std::vector<uint32_t>& out_i);
    static void makeCube(float size, std::vector<Vertex3D>& out_v, std::vector<uint32_t>& out_i);
    static void makeCylinder(float radius, float height, int segments, std::vector<Vertex3D>& out_v, std::vector<uint32_t>& out_i);
    static void makeSphere(float radius, int rings, int sectors, std::vector<Vertex3D>& out_v, std::vector<uint32_t>& out_i);

    // Parses .usda directly in native C++; converts .usdc/.usdz via OpenUSD Python `pxr` if installed
    static bool loadFromFile(const std::string& path, SceneManager& out_scene, std::string& out_error);
    static bool parseUsdaString(const std::string& usda_text, SceneManager& out_scene, std::string& out_error);
};

class UsdFileWatcher {
public:
    void setPath(const std::string& path);
    const std::string& path() const { return path_; }
    bool checkModified();

private:
    std::string path_;
    std::filesystem::file_time_type last_write_{};
    bool has_time_ = false;
};

} // namespace abuxr
