#include "abuxr/scene/usd_scene_loader.h"

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace abuxr {

namespace {

constexpr float kPi = 3.14159265358979323846f;

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string toLower(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

SceneLayerTag parseLayerString(const std::string& s) {
    const std::string l = toLower(s);
    if (l == "fg" || l == "foreground") return SceneLayerTag::Foreground;
    if (l == "shadow_catcher" || l == "shadowcatcher") return SceneLayerTag::ShadowCatcher;
    if (l == "reflector" || l == "mirror") return SceneLayerTag::Reflector;
    if (l == "occluder") return SceneLayerTag::Occluder;
    return SceneLayerTag::Background;
}

std::vector<float> extractFloats(const std::string& text) {
    std::vector<float> vals;
    std::string cleaned;
    cleaned.reserve(text.size());
    for (char c : text) {
        if (std::isdigit(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E') {
            cleaned.push_back(c);
        } else {
            cleaned.push_back(' ');
        }
    }
    std::istringstream iss(cleaned);
    float v = 0.0f;
    while (iss >> v) vals.push_back(v);
    return vals;
}

std::vector<int> extractInts(const std::string& text) {
    std::vector<int> vals;
    std::string cleaned;
    cleaned.reserve(text.size());
    for (char c : text) {
        if (std::isdigit(static_cast<unsigned char>(c)) || c == '-') {
            cleaned.push_back(c);
        } else {
            cleaned.push_back(' ');
        }
    }
    std::istringstream iss(cleaned);
    int v = 0;
    while (iss >> v) vals.push_back(v);
    return vals;
}

std::string extractQuoted(const std::string& line) {
    const size_t q1 = line.find('"');
    if (q1 == std::string::npos) return "";
    const size_t q2 = line.find('"', q1 + 1);
    if (q2 == std::string::npos) return "";
    return line.substr(q1 + 1, q2 - q1 - 1);
}

struct UsdPrimRecord {
    std::string type; // Xform, Mesh, Cube, Plane, Cylinder, Sphere, DistantLight, SphereLight
    std::string name;
    glm::mat4 local_transform{1.0f};
    glm::mat4 world_transform{1.0f};
    bool has_explicit_matrix = false;
    glm::vec3 translate{0.0f};
    glm::vec3 rotate_xyz{0.0f};
    glm::vec3 scale{1.0f};

    std::string layer_str = "BG";
    uint16_t semantic_id = 1;
    std::string semantic_label;
    glm::vec4 base_color{0.58f, 0.60f, 0.65f, 1.0f};
    float roughness = 0.5f;
    float metallic = 0.0f;
    float prim_size = 2.0f;
    float prim_radius = 0.5f;
    float prim_height = 2.0f;
    float light_intensity = 1.25f;

    std::vector<glm::vec3> points;
    std::vector<int> face_counts;
    std::vector<int> face_indices;
    std::vector<glm::vec3> normals;
    std::vector<glm::vec2> uvs;
};

glm::mat4 composeTRS(const glm::vec3& t, const glm::vec3& r_deg, const glm::vec3& s) {
    glm::mat4 m(1.0f);
    m = glm::translate(m, t);
    m = glm::rotate(m, glm::radians(r_deg.z), glm::vec3(0, 0, 1));
    m = glm::rotate(m, glm::radians(r_deg.y), glm::vec3(0, 1, 0));
    m = glm::rotate(m, glm::radians(r_deg.x), glm::vec3(1, 0, 0));
    m = glm::scale(m, s);
    return m;
}

void computeFlatNormalsIfMissing(std::vector<Vertex3D>& verts, const std::vector<uint32_t>& indices) {
    for (auto& v : verts) v.normal = glm::vec3(0.0f);
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        auto& a = verts[indices[i + 0]];
        auto& b = verts[indices[i + 1]];
        auto& c = verts[indices[i + 2]];
        glm::vec3 n = glm::cross(b.pos - a.pos, c.pos - a.pos);
        const float len = glm::length(n);
        if (len > 1e-6f) n /= len;
        a.normal += n;
        b.normal += n;
        c.normal += n;
    }
    for (auto& v : verts) {
        const float len = glm::length(v.normal);
        v.normal = (len > 1e-6f) ? (v.normal / len) : glm::vec3(0.0f, 1.0f, 0.0f);
    }
}

} // namespace

void SceneManager::loadDefaultVpStage() {
    std::vector<SceneObject> objs;
    std::vector<SceneLight> lights;

    // 1. Studio ShadowCatcher Floor (12m x 12m, Semantic ID 1)
    {
        SceneObject floor;
        floor.object_id = 1;
        floor.semantic_id = 1;
        floor.name = "Studio_Floor";
        floor.semantic_label = "wet dark basalt studio floor";
        floor.layer = SceneLayerTag::ShadowCatcher;
        floor.base_color = {0.16f, 0.17f, 0.20f, 1.0f};
        floor.roughness = 0.72f;
        UsdSceneLoader::makePlane(12.0f, 12.0f, floor.vertices, floor.indices);
        objs.push_back(std::move(floor));
    }

    // 2. Reflective Strip (Semantic ID 2)
    {
        SceneObject refl;
        refl.object_id = 2;
        refl.semantic_id = 2;
        refl.name = "Reflective_Runway";
        refl.semantic_label = "glossy polished obsidian floor strip";
        refl.layer = SceneLayerTag::Reflector;
        refl.transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.005f, 0.4f));
        refl.base_color = {0.10f, 0.12f, 0.15f, 1.0f};
        refl.roughness = 0.08f;
        refl.metallic = 0.30f;
        UsdSceneLoader::makePlane(2.4f, 6.5f, refl.vertices, refl.indices);
        objs.push_back(std::move(refl));
    }

    // 3. BG Back Wall Archway Left & Right + Header (Semantic ID 3 & 4)
    {
        SceneObject bg_wall;
        bg_wall.object_id = 3;
        bg_wall.semantic_id = 3;
        bg_wall.name = "BG_Monolith_Wall";
        bg_wall.semantic_label = "brutalist concrete backdrop wall";
        bg_wall.layer = SceneLayerTag::Background;
        bg_wall.transform = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 2.0f, -2.8f)) *
                            glm::scale(glm::mat4(1.0f), glm::vec3(7.5f, 4.0f, 0.45f));
        bg_wall.base_color = {0.26f, 0.28f, 0.34f, 1.0f};
        bg_wall.roughness = 0.65f;
        UsdSceneLoader::makeCube(1.0f, bg_wall.vertices, bg_wall.indices);
        objs.push_back(std::move(bg_wall));
    }

    {
        SceneObject bg_pedestal;
        bg_pedestal.object_id = 4;
        bg_pedestal.semantic_id = 4;
        bg_pedestal.name = "BG_Tech_Column";
        bg_pedestal.semantic_label = "sci-fi glowing server monolith";
        bg_pedestal.layer = SceneLayerTag::Background;
        bg_pedestal.transform = glm::translate(glm::mat4(1.0f), glm::vec3(-1.8f, 1.4f, -1.7f));
        bg_pedestal.base_color = {0.18f, 0.42f, 0.36f, 1.0f};
        bg_pedestal.roughness = 0.35f;
        bg_pedestal.metallic = 0.4f;
        UsdSceneLoader::makeCylinder(0.35f, 2.8f, 24, bg_pedestal.vertices, bg_pedestal.indices);
        objs.push_back(std::move(bg_pedestal));
    }

    // 4. FG Framing Pillar (In front of Actor at Z=+1.35m, Semantic ID 10)
    {
        SceneObject fg_pillar;
        fg_pillar.object_id = 5;
        fg_pillar.semantic_id = 10;
        fg_pillar.name = "FG_Framing_Pillar_L";
        fg_pillar.semantic_label = "weathered foreground stone column";
        fg_pillar.layer = SceneLayerTag::Foreground;
        fg_pillar.transform = glm::translate(glm::mat4(1.0f), glm::vec3(-1.25f, 1.5f, 1.35f));
        fg_pillar.base_color = {0.48f, 0.34f, 0.24f, 1.0f};
        fg_pillar.roughness = 0.55f;
        UsdSceneLoader::makeCylinder(0.24f, 3.0f, 20, fg_pillar.vertices, fg_pillar.indices);
        objs.push_back(std::move(fg_pillar));
    }

    {
        SceneObject fg_crate;
        fg_crate.object_id = 6;
        fg_crate.semantic_id = 10;
        fg_crate.name = "FG_Framing_Block_R";
        fg_crate.semantic_label = "foreground industrial barrier";
        fg_crate.layer = SceneLayerTag::Foreground;
        fg_crate.transform = glm::translate(glm::mat4(1.0f), glm::vec3(1.35f, 0.55f, 1.25f)) *
                             glm::rotate(glm::mat4(1.0f), glm::radians(22.0f), glm::vec3(0, 1, 0)) *
                             glm::scale(glm::mat4(1.0f), glm::vec3(0.75f, 1.1f, 0.75f));
        fg_crate.base_color = {0.38f, 0.44f, 0.52f, 1.0f};
        fg_crate.roughness = 0.45f;
        UsdSceneLoader::makeCube(1.0f, fg_crate.vertices, fg_crate.indices);
        objs.push_back(std::move(fg_crate));
    }

    SceneLight key;
    key.name = "StudioKey";
    key.direction_or_pos = glm::normalize(glm::vec3(0.45f, 0.85f, 0.50f));
    key.color = {1.0f, 0.96f, 0.90f};
    key.intensity = 1.35f;
    lights.push_back(key);

    SceneLight fill;
    fill.name = "StudioFill";
    fill.direction_or_pos = glm::normalize(glm::vec3(-0.6f, 0.4f, 0.55f));
    fill.color = {0.35f, 0.55f, 0.75f};
    fill.intensity = 0.60f;
    lights.push_back(fill);

    replaceScene(std::move(objs), std::move(lights));
}

void UsdSceneLoader::makePlane(float width, float depth, std::vector<Vertex3D>& out_v, std::vector<uint32_t>& out_i) {
    const float hx = width * 0.5f;
    const float hz = depth * 0.5f;
    out_v = {
        { {-hx, 0.0f, -hz}, {0, 1, 0}, {0, 0} },
        { { hx, 0.0f, -hz}, {0, 1, 0}, {1, 0} },
        { { hx, 0.0f,  hz}, {0, 1, 0}, {1, 1} },
        { {-hx, 0.0f,  hz}, {0, 1, 0}, {0, 1} },
    };
    out_i = { 0, 2, 1, 0, 3, 2 };
}

void UsdSceneLoader::makeCube(float size, std::vector<Vertex3D>& out_v, std::vector<uint32_t>& out_i) {
    const float h = size * 0.5f;
    out_v.clear();
    out_i.clear();
    struct Face { glm::vec3 n, a, b, c, d; };
    const Face faces[6] = {
        { { 0, 0, 1}, {-h,-h, h}, { h,-h, h}, { h, h, h}, {-h, h, h} },
        { { 0, 0,-1}, { h,-h,-h}, {-h,-h,-h}, {-h, h,-h}, { h, h,-h} },
        { { 1, 0, 0}, { h,-h, h}, { h,-h,-h}, { h, h,-h}, { h, h, h} },
        { {-1, 0, 0}, {-h,-h,-h}, {-h,-h, h}, {-h, h, h}, {-h, h,-h} },
        { { 0, 1, 0}, {-h, h, h}, { h, h, h}, { h, h,-h}, {-h, h,-h} },
        { { 0,-1, 0}, {-h,-h,-h}, { h,-h,-h}, { h,-h, h}, {-h,-h, h} },
    };
    for (const auto& f : faces) {
        const uint32_t base = static_cast<uint32_t>(out_v.size());
        out_v.push_back({ f.a, f.n, {0, 0} });
        out_v.push_back({ f.b, f.n, {1, 0} });
        out_v.push_back({ f.c, f.n, {1, 1} });
        out_v.push_back({ f.d, f.n, {0, 1} });
        out_i.insert(out_i.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
    }
}

void UsdSceneLoader::makeCylinder(float radius, float height, int segments, std::vector<Vertex3D>& out_v, std::vector<uint32_t>& out_i) {
    segments = std::max(6, segments);
    const float hy = height * 0.5f;
    out_v.clear();
    out_i.clear();

    for (int i = 0; i <= segments; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(segments);
        const float ang = u * 2.0f * kPi;
        const float ca = std::cos(ang);
        const float sa = std::sin(ang);
        const glm::vec3 n(ca, 0.0f, sa);
        out_v.push_back({ {radius * ca, -hy, radius * sa}, n, {u, 0.0f} });
        out_v.push_back({ {radius * ca,  hy, radius * sa}, n, {u, 1.0f} });
    }
    for (int i = 0; i < segments; ++i) {
        const uint32_t b = static_cast<uint32_t>(i * 2);
        out_i.insert(out_i.end(), { b, b + 2, b + 3, b, b + 3, b + 1 });
    }

    // Top & bottom caps
    const uint32_t top_center = static_cast<uint32_t>(out_v.size());
    out_v.push_back({ {0, hy, 0}, {0, 1, 0}, {0.5f, 0.5f} });
    for (int i = 0; i <= segments; ++i) {
        const float ang = (static_cast<float>(i) / segments) * 2.0f * kPi;
        out_v.push_back({ {radius * std::cos(ang), hy, radius * std::sin(ang)}, {0, 1, 0}, {0.5f, 0.5f} });
    }
    for (int i = 0; i < segments; ++i) {
        out_i.insert(out_i.end(), { top_center, top_center + 1 + static_cast<uint32_t>(i + 1), top_center + 1 + static_cast<uint32_t>(i) });
    }

    const uint32_t bot_center = static_cast<uint32_t>(out_v.size());
    out_v.push_back({ {0, -hy, 0}, {0, -1, 0}, {0.5f, 0.5f} });
    for (int i = 0; i <= segments; ++i) {
        const float ang = (static_cast<float>(i) / segments) * 2.0f * kPi;
        out_v.push_back({ {radius * std::cos(ang), -hy, radius * std::sin(ang)}, {0, -1, 0}, {0.5f, 0.5f} });
    }
    for (int i = 0; i < segments; ++i) {
        out_i.insert(out_i.end(), { bot_center, bot_center + 1 + static_cast<uint32_t>(i), bot_center + 1 + static_cast<uint32_t>(i + 1) });
    }
}

void UsdSceneLoader::makeSphere(float radius, int rings, int sectors, std::vector<Vertex3D>& out_v, std::vector<uint32_t>& out_i) {
    rings = std::max(6, rings);
    sectors = std::max(8, sectors);
    out_v.clear();
    out_i.clear();

    for (int r = 0; r <= rings; ++r) {
        const float v = static_cast<float>(r) / rings;
        const float phi = v * kPi;
        for (int s = 0; s <= sectors; ++s) {
            const float u = static_cast<float>(s) / sectors;
            const float theta = u * 2.0f * kPi;
            const glm::vec3 n(
                std::sin(phi) * std::cos(theta),
                std::cos(phi),
                std::sin(phi) * std::sin(theta)
            );
            out_v.push_back({ n * radius, n, {u, v} });
        }
    }
    const int stride = sectors + 1;
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < sectors; ++s) {
            const uint32_t i0 = static_cast<uint32_t>(r * stride + s);
            const uint32_t i1 = i0 + 1;
            const uint32_t i2 = i0 + stride;
            const uint32_t i3 = i2 + 1;
            out_i.insert(out_i.end(), { i0, i2, i1, i1, i2, i3 });
        }
    }
}

bool UsdSceneLoader::loadFromFile(const std::string& path, SceneManager& out_scene, std::string& out_error) {
    std::filesystem::path p(path);
    if (!std::filesystem::exists(p)) {
        out_error = "USD file not found: " + path;
        return false;
    }

    const std::string ext = toLower(p.extension().string());
    std::filesystem::path usda_path = p;
    bool temp_created = false;

    if (ext == ".usdc" || ext == ".usdz" || ext == ".usd") {
        // Check if text .usda header (#usda) even when named .usd
        std::ifstream test_in(p, std::ios::binary);
        char magic[6]{};
        test_in.read(magic, 5);
        if (std::string(magic, 5) != "#usda") {
            const auto tmp_dir = std::filesystem::temp_directory_path();
            usda_path = tmp_dir / ("abuxr_import_" + p.stem().string() + ".usda");
            const std::string cmd = "python -c \"from pxr import Usd; s=Usd.Stage.Open(r'" +
                                    p.string() + "'); s.Export(r'" + usda_path.string() + "')\"";
            if (std::system(cmd.c_str()) != 0 || !std::filesystem::exists(usda_path)) {
                out_error = "Failed to convert binary USD via Python OpenUSD (`pxr`): " + path;
                return false;
            }
            temp_created = true;
        }
    }

    std::ifstream ifs(usda_path);
    if (!ifs) {
        out_error = "Failed to open USD file: " + usda_path.string();
        return false;
    }
    std::stringstream ss;
    ss << ifs.rdbuf();
    const bool ok = parseUsdaString(ss.str(), out_scene, out_error);
    if (temp_created) {
        std::error_code ec;
        std::filesystem::remove(usda_path, ec);
    }
    return ok;
}

bool UsdSceneLoader::parseUsdaString(const std::string& usda_text, SceneManager& out_scene, std::string& out_error) {
    std::istringstream stream(usda_text);
    std::string raw_line;

    bool z_up = false;
    std::vector<UsdPrimRecord> stack;
    std::vector<UsdPrimRecord> completed;

    // Accumulate multi-line array attributes such as `point3f[] points = [ ... ]`
    std::string accum_stmt;
    bool in_brackets = false;

    auto flushPrimAttribute = [&](UsdPrimRecord& prim, const std::string& stmt) {
        if (stmt.find("xformOp:transform") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            if (f.size() >= 16) {
                // USD matrices are row-major vector*matrix; transpose to glm column-major
                glm::mat4 m(1.0f);
                for (int r = 0; r < 4; ++r)
                    for (int c = 0; c < 4; ++c)
                        m[r][c] = f[r * 4 + c];
                prim.local_transform = m;
                prim.has_explicit_matrix = true;
            }
        } else if (stmt.find("xformOp:translate") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            if (f.size() >= 3) prim.translate = { f[0], f[1], f[2] };
        } else if (stmt.find("xformOp:rotateXYZ") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            if (f.size() >= 3) prim.rotate_xyz = { f[0], f[1], f[2] };
        } else if (stmt.find("xformOp:scale") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            if (f.size() >= 3) prim.scale = { f[0], f[1], f[2] };
        } else if (stmt.find("abu:layer") != std::string::npos) {
            const auto q = extractQuoted(stmt.substr(stmt.find('=') + 1));
            if (!q.empty()) prim.layer_str = q;
        } else if (stmt.find("abu:semanticId") != std::string::npos) {
            auto iv = extractInts(stmt.substr(stmt.find('=') + 1));
            if (!iv.empty()) prim.semantic_id = static_cast<uint16_t>(std::max(0, iv[0]));
        } else if (stmt.find("abu:semanticLabel") != std::string::npos) {
            const auto q = extractQuoted(stmt.substr(stmt.find('=') + 1));
            if (!q.empty()) prim.semantic_label = q;
        } else if (stmt.find("abu:roughness") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            if (!f.empty()) prim.roughness = std::clamp(f[0], 0.0f, 1.0f);
        } else if (stmt.find("abu:metallic") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            if (!f.empty()) prim.metallic = std::clamp(f[0], 0.0f, 1.0f);
        } else if (stmt.find("primvars:displayColor") != std::string::npos ||
                   stmt.find("inputs:color") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            if (f.size() >= 3) prim.base_color = { f[0], f[1], f[2], 1.0f };
        } else if (stmt.find("double size") != std::string::npos || stmt.find("float size") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            if (!f.empty()) prim.prim_size = f[0];
        } else if (stmt.find("double radius") != std::string::npos || stmt.find("float radius") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            if (!f.empty()) prim.prim_radius = f[0];
        } else if (stmt.find("double height") != std::string::npos || stmt.find("float height") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            if (!f.empty()) prim.prim_height = f[0];
        } else if (stmt.find("inputs:intensity") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            if (!f.empty()) prim.light_intensity = f[0];
        } else if (stmt.find("points") != std::string::npos && stmt.find("faceVertex") == std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            for (size_t i = 0; i + 2 < f.size(); i += 3) {
                prim.points.emplace_back(f[i], f[i + 1], f[i + 2]);
            }
        } else if (stmt.find("faceVertexCounts") != std::string::npos) {
            prim.face_counts = extractInts(stmt.substr(stmt.find('=') + 1));
        } else if (stmt.find("faceVertexIndices") != std::string::npos) {
            prim.face_indices = extractInts(stmt.substr(stmt.find('=') + 1));
        } else if (stmt.find("normals") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            for (size_t i = 0; i + 2 < f.size(); i += 3) {
                prim.normals.emplace_back(f[i], f[i + 1], f[i + 2]);
            }
        } else if (stmt.find("primvars:st") != std::string::npos) {
            auto f = extractFloats(stmt.substr(stmt.find('=') + 1));
            for (size_t i = 0; i + 1 < f.size(); i += 2) {
                prim.uvs.emplace_back(f[i], f[i + 1]);
            }
        }
    };

    while (std::getline(stream, raw_line)) {
        const size_t hash_pos = raw_line.find('#');
        std::string line = (hash_pos != std::string::npos && raw_line.find("#usda") == std::string::npos)
            ? raw_line.substr(0, hash_pos)
            : raw_line;
        line = trim(line);
        if (line.empty()) continue;

        if (line.find("upAxis") != std::string::npos && line.find("\"Z\"") != std::string::npos) {
            z_up = true;
            continue;
        }

        if (in_brackets) {
            accum_stmt += " " + line;
            if (line.find(']') != std::string::npos) {
                in_brackets = false;
                if (!stack.empty()) flushPrimAttribute(stack.back(), accum_stmt);
                accum_stmt.clear();
            }
            continue;
        }

        if (line.rfind("def ", 0) == 0) {
            std::istringstream hdr(line.substr(4));
            std::string prim_type;
            hdr >> prim_type;
            UsdPrimRecord rec;
            rec.type = prim_type;
            rec.name = extractQuoted(line);
            if (rec.name.empty()) rec.name = prim_type + "_" + std::to_string(completed.size() + 1);
            if (!stack.empty()) {
                // Inherit parent semantic/layer hints unless overridden
                rec.layer_str = stack.back().layer_str;
                rec.semantic_id = stack.back().semantic_id;
            }
            // Wait for '{' if it's on same or next line
            if (line.find('{') != std::string::npos || true) {
                stack.push_back(std::move(rec));
            }
            continue;
        }

        if (line == "{") continue;

        if (line == "}" || line.rfind("}", 0) == 0) {
            if (!stack.empty()) {
                UsdPrimRecord finished = std::move(stack.back());
                stack.pop_back();
                const glm::mat4 local = finished.has_explicit_matrix
                    ? finished.local_transform
                    : composeTRS(finished.translate, finished.rotate_xyz, finished.scale);
                glm::mat4 parent_world(1.0f);
                for (const auto& anc : stack) {
                    const glm::mat4 am = anc.has_explicit_matrix
                        ? anc.local_transform
                        : composeTRS(anc.translate, anc.rotate_xyz, anc.scale);
                    parent_world = parent_world * am;
                }
                finished.world_transform = parent_world * local;
                completed.push_back(std::move(finished));
            }
            continue;
        }

        if (!stack.empty() && line.find('=') != std::string::npos) {
            if (line.find('[') != std::string::npos && line.find(']') == std::string::npos) {
                accum_stmt = line;
                in_brackets = true;
            } else {
                flushPrimAttribute(stack.back(), line);
            }
        }
    }

    const glm::mat4 z_to_y = z_up
        ? glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(1, 0, 0))
        : glm::mat4(1.0f);

    std::vector<SceneObject> objs;
    std::vector<SceneLight> lights;
    uint32_t next_id = 1;

    for (const auto& p : completed) {
        if (p.type == "DistantLight" || p.type == "SphereLight") {
            SceneLight l;
            l.name = p.name;
            l.color = glm::vec3(p.base_color);
            l.intensity = p.light_intensity;
            l.is_directional = (p.type == "DistantLight");
            const glm::mat4 wm = z_to_y * p.world_transform;
            l.direction_or_pos = glm::normalize(glm::vec3(wm * glm::vec4(0, 0, 1, 0)));
            lights.push_back(l);
            continue;
        }

        SceneObject obj;
        obj.object_id = next_id++;
        obj.semantic_id = p.semantic_id;
        obj.name = p.name;
        obj.semantic_label = p.semantic_label;
        obj.layer = parseLayerString(p.layer_str);
        obj.transform = z_to_y * p.world_transform;
        obj.base_color = p.base_color;
        obj.roughness = p.roughness;
        obj.metallic = p.metallic;

        if (p.type == "Mesh" && !p.points.empty() && !p.face_indices.empty()) {
            obj.vertices.resize(p.points.size());
            for (size_t i = 0; i < p.points.size(); ++i) {
                obj.vertices[i].pos = p.points[i];
                if (i < p.normals.size()) obj.vertices[i].normal = p.normals[i];
                if (i < p.uvs.size()) obj.vertices[i].uv = p.uvs[i];
            }
            size_t cursor = 0;
            for (int fc : p.face_counts) {
                if (fc >= 3 && cursor + static_cast<size_t>(fc) <= p.face_indices.size()) {
                    const uint32_t i0 = static_cast<uint32_t>(p.face_indices[cursor]);
                    for (int k = 1; k + 1 < fc; ++k) {
                        obj.indices.push_back(i0);
                        obj.indices.push_back(static_cast<uint32_t>(p.face_indices[cursor + k]));
                        obj.indices.push_back(static_cast<uint32_t>(p.face_indices[cursor + k + 1]));
                    }
                }
                cursor += static_cast<size_t>(std::max(0, fc));
            }
            if (p.normals.size() != p.points.size()) {
                computeFlatNormalsIfMissing(obj.vertices, obj.indices);
            }
        } else if (p.type == "Cube") {
            makeCube(p.prim_size, obj.vertices, obj.indices);
        } else if (p.type == "Plane") {
            makePlane(p.prim_size, p.prim_size, obj.vertices, obj.indices);
        } else if (p.type == "Cylinder") {
            makeCylinder(p.prim_radius, p.prim_height, 24, obj.vertices, obj.indices);
        } else if (p.type == "Sphere") {
            makeSphere(p.prim_radius, 16, 24, obj.vertices, obj.indices);
        } else {
            continue;
        }

        if (!obj.vertices.empty() && !obj.indices.empty()) {
            objs.push_back(std::move(obj));
        }
    }

    if (objs.empty()) {
        out_error = "No renderable meshes or primitives found in USD stage.";
        return false;
    }

    if (lights.empty()) {
        SceneLight def_light;
        def_light.direction_or_pos = glm::normalize(glm::vec3(0.45f, 0.85f, 0.50f));
        lights.push_back(def_light);
    }

    out_scene.replaceScene(std::move(objs), std::move(lights));
    return true;
}

void UsdFileWatcher::setPath(const std::string& path) {
    path_ = path;
    has_time_ = false;
    if (!path_.empty() && std::filesystem::exists(path_)) {
        std::error_code ec;
        last_write_ = std::filesystem::last_write_time(path_, ec);
        has_time_ = !ec;
    }
}

bool UsdFileWatcher::checkModified() {
    if (path_.empty()) return false;
    std::error_code ec;
    if (!std::filesystem::exists(path_, ec)) return false;
    const auto t = std::filesystem::last_write_time(path_, ec);
    if (ec) return false;
    if (!has_time_ || t != last_write_) {
        last_write_ = t;
        has_time_ = true;
        return true;
    }
    return false;
}

} // namespace abuxr
