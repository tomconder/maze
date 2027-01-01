// ReSharper disable CppRedundantCastExpression,CppRedundantParentheses
#include "layer/imgui/imguilayer.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include "core/settings.hpp"
#include "gpu/assetmanager.hpp"
#include "layer/layer.hpp"
#include "layer/layerstack.hpp"
#include "logging/log.hpp"
#include "logging/messagebuffer.hpp"
#include "maze.hpp"
#include "scene/light.hpp"
#include "version.hpp"

namespace {
constexpr ImColor    darkDebugColor{ .3F, .8F, .8F, 1.F };
constexpr ImColor    darkErrorColor{ .7F, .3F, 0.3F, 1.F };
constexpr ImColor    darkWarnColor{ .8F, .8F, 0.3F, 1.F };
constexpr std::array categoryNames = {
    "categories",
    "app",
    "sponge",
    "gpu",
};
constexpr std::array levelNames = {
    SPDLOG_LEVEL_NAME_TRACE.data(), SPDLOG_LEVEL_NAME_DEBUG.data(),
    SPDLOG_LEVEL_NAME_INFO.data(),  SPDLOG_LEVEL_NAME_WARNING.data(),
    SPDLOG_LEVEL_NAME_ERROR.data(), SPDLOG_LEVEL_NAME_CRITICAL.data(),
    SPDLOG_LEVEL_NAME_OFF.data(),
};

constexpr ImGuiWindowFlags windowFlags =
    ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
    ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;

constexpr ImGuiTableFlags tableFlags =
    ImGuiTableFlags_NoPadInnerX | ImGuiTableFlags_NoPadOuterX;

constexpr ImVec2 compactSpacing{ 4, 1 };
constexpr float  appInfoWidth  = 376.F;
constexpr float  minLightRange = 1.F;
constexpr float  maxLightRange = 300.F;
constexpr float  appInfoHeight = 656.F;
constexpr float  logHeight     = 220.F;
}  // namespace

namespace game::layer::imgui {
bool ImGuiLayer::hasAppInfoMenu = true;
bool ImGuiLayer::hasLogMenu     = true;

std::array<float, ImGuiLayer::historyLength> ImGuiLayer::meshVisibleHistory{};
int                                          ImGuiLayer::historyOffset = 0;

using sponge::gpu::AssetManager;
using sponge::layer::Layer;
using sponge::layer::LayerStack;

ImGuiLayer::ImGuiLayer() : Layer("imgui") {}

void ImGuiLayer::onImGuiRender() {
    const auto window = Maze::get().getWindow();
    const auto width  = static_cast<float>(window->getWidth());
    const auto height = static_cast<float>(window->getHeight());

    showMenu();

    if (hasAppInfoMenu) {
        showAppInfoWindow(width);
    }

    if (hasLogMenu) {
        showLogWindow(width, height);
    }
}

void ImGuiLayer::showAppInfoWindow(const float width) {
    ImGui::SetNextWindowPos(
        { width - appInfoWidth,
          std::max(0.F, ImGui::GetFontSize() +
                            ImGui::GetStyle().FramePadding.y * 2) });
    ImGui::SetNextWindowSize({ appInfoWidth, appInfoHeight });

    if (ImGui::Begin("App Info", &hasAppInfoMenu, windowFlags)) {
        showInfoSection();
        showLightsSection();
        showGraphicsSection();
        showResourcesSection();
    }
    ImGui::End();
}

void ImGuiLayer::showInfoSection() {
    if (!ImGui::CollapsingHeader("Info##Header",
                                 ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }

    const auto&       io     = ImGui::GetIO();
    const auto        window = Maze::get().getWindow();
    const std::string appInfo =
        fmt::format("{} {} ({})", project_name.c_str(), project_version.c_str(),
                    git_sha.c_str());

    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s", appInfo.c_str());
    ImGui::Text("Average %.3f ms/frame (%.1f FPS)", 1000.F / io.Framerate,
                io.Framerate);

    const std::string resolution =
        fmt::format("{}x{}", window->getWidth(), window->getHeight());

    if (ImGui::BeginTable("##ResolutionTable", 2, tableFlags)) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("Resolution");
        ImGui::TableNextColumn();
        ImGui::Text("%s", resolution.c_str());

        const auto mazeLayer = Maze::get().getMazeLayer();

        const auto meshVisible = mazeLayer->getVisibleMeshCount();
        const auto meshTotal   = mazeLayer->getTotalMeshCount();

        // Ring buffer: write the current value, then advance so
        // historyOffset points at the oldest sample — PlotLines' own
        // values_offset scrolls the plot from there.
        meshVisibleHistory[static_cast<size_t>(historyOffset)] =
            static_cast<float>(meshVisible);
        historyOffset = (historyOffset + 1) % historyLength;

        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("Meshes");
        ImGui::TableNextColumn();
        const auto meshOverlay = fmt::format("{} / {}", meshVisible, meshTotal);
        ImGui::PlotLines("##MeshesGraph", meshVisibleHistory.data(),
                         historyLength, historyOffset, meshOverlay.c_str(), 0.F,
                         static_cast<float>(std::max(meshTotal, 1U)),
                         ImVec2(0, 30));

        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("Triangles");
        ImGui::TableNextColumn();
        ImGui::Text("%u", mazeLayer->getDrawnTriangleCount());
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("Cut ranges");
        ImGui::TableNextColumn();
        ImGui::Text("%u", mazeLayer->getDrawnRangeCount());
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("Cull + cut");
        ImGui::TableNextColumn();
        ImGui::Text("%u us", mazeLayer->getCullMicros());

        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("Objects");
        ImGui::TableNextColumn();
        ImGui::Text("%u / %u occlusion-visible",
                    mazeLayer->getOcclusionVisibleCount(),
                    mazeLayer->getOcclusionTotalCount());

        ImGui::EndTable();
    }

    if (ImGui::BeginTable("##CameraTable", 2, tableFlags)) {
        const auto camera = Maze::get().getMazeLayer()->getCamera();

        const auto position = camera->getPosition();
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("Position");
        ImGui::TableNextColumn();
        ImGui::Text("%.2f, %.2f, %.2f", position.x, position.y, position.z);

        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("FOV");
        ImGui::TableNextColumn();

        auto fov = camera->getFov();
        if (ImGui::SliderFloat("##FOV", &fov, 30.F, 120.F, "%3.0f",
                               ImGuiSliderFlags_AlwaysClamp)) {
            camera->setFov(fov);
        }
        ImGui::EndTable();
    }
}

void ImGuiLayer::showLightsSection() {
    if (!ImGui::CollapsingHeader("Lights##Header",
                                 ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }

    if (ImGui::BeginTabBar("LightsTabBar")) {
        if (ImGui::BeginTabItem("Point##Tab", nullptr,
                                ImGui::IsWindowAppearing() ?
                                    ImGuiTabItemFlags_SetSelected :
                                    ImGuiTabItemFlags_None)) {
            showPointLightControls();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Directional##Tab")) {
            showDirectionalLightControls();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

void ImGuiLayer::showGraphicsSection() {
    if (!ImGui::CollapsingHeader("Graphics##Header",
                                 ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }

    if (ImGui::BeginTabBar("GraphicsTabBar")) {
        if (ImGui::BeginTabItem("Shadows##Tab")) {
            showShadowControls();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Scale##Tab")) {
            showRenderScaleControls();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Bloom##Tab")) {
            showBloomControls();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Tone Map##Tab")) {
            showToneMapControls();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("SSAO##Tab")) {
            showSsaoControls();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("SSR##Tab")) {
            showSsrControls();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

bool ImGuiLayer::checkboxRow(const char* label, const char* id, bool& value) {
    auto changed = false;
    showTableRow([&] {
        ImGui::Text("%s", label);
        ImGui::TableNextColumn();
        changed = ImGui::Checkbox(id, &value);
    });
    return changed;
}

bool ImGuiLayer::sliderRow(const char* label, const char* id, float& value,
                           const float min, const float max,
                           const char* format) {
    auto changed = false;
    showTableRow([&] {
        ImGui::Text("%s", label);
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        changed = ImGui::SliderFloat(id, &value, min, max, format,
                                     ImGuiSliderFlags_AlwaysClamp);
    });
    return changed;
}

void ImGuiLayer::showBloomControls() {
    if (ImGui::BeginTable("Bloom##Table", 2, tableFlags)) {
        const auto mazeLayer = Maze::get().getMazeLayer();

        auto bloomEnabled = mazeLayer->settings().bloomEnabled;
        if (checkboxRow("Enabled", "##bloomenabled", bloomEnabled)) {
            mazeLayer->edit([&](auto& s) { s.bloomEnabled = bloomEnabled; });
            sponge::core::Settings::set("video.bloomEnabled", bloomEnabled);
            sponge::core::Settings::save();
        }

        // Radiance now, not a point on a tone curve, so useful values run
        // past 1.0.
        auto threshold = mazeLayer->settings().bloomThreshold;
        if (sliderRow("Threshold", "##bloomthreshold", threshold, 0.F, 4.F,
                      "%.2f")) {
            mazeLayer->edit([&](auto& s) { s.bloomThreshold = threshold; });
        }

        // Weights a linear-space radiance texture, so the whole useful range
        // sits below 1.0.
        auto intensity = mazeLayer->settings().bloomIntensity;
        if (sliderRow("Intensity", "##bloomintensity", intensity, 0.F, 0.5F,
                      "%.3f")) {
            mazeLayer->edit([&](auto& s) { s.bloomIntensity = intensity; });
        }

        ImGui::EndTable();
    }
}

void ImGuiLayer::showToneMapControls() {
    // Order must match ToneMapper.
    static constexpr std::array<const char*, 4> names = { "Reinhard", "Filmic",
                                                          "ACES", "AgX" };
    if (ImGui::BeginTable("ToneMap##Table", 2, tableFlags)) {
        const auto mazeLayer = Maze::get().getMazeLayer();

        auto current = static_cast<int>(mazeLayer->settings().toneMapper);
        showTableRow([&] {
            ImGui::Text("Operator");
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
            if (ImGui::Combo("##tonemapper", &current, names.data(),
                             static_cast<int>(names.size()))) {
                mazeLayer->edit([current](auto& s) {
                    s.toneMapper =
                        static_cast<sponge::gpu::ToneMapper>(current);
                });
                sponge::core::Settings::set("video.toneMapper",
                                            static_cast<uint32_t>(current));
                sponge::core::Settings::save();
            }
        });

        ImGui::EndTable();
    }
}

void ImGuiLayer::showSsaoControls() {
    if (ImGui::BeginTable("Ssao##Table", 2, tableFlags)) {
        const auto mazeLayer = Maze::get().getMazeLayer();

        auto ssaoEnabled = mazeLayer->settings().ssaoEnabled;
        if (checkboxRow("Enabled", "##ssaoenabled", ssaoEnabled)) {
            mazeLayer->setSsaoEnabled(ssaoEnabled);
            sponge::core::Settings::set("video.ssaoEnabled", ssaoEnabled);
            sponge::core::Settings::save();
        }

        auto lodTint = sponge::render::Mesh::getLodTint();
        if (checkboxRow("LOD tint", "##lodtint", lodTint)) {
            sponge::render::Mesh::setLodTint(lodTint);
        }

        auto radius = mazeLayer->settings().ssaoRadius;
        if (sliderRow("Radius", "##ssaoradius", radius, 0.05F, 2.F, "%.2f")) {
            mazeLayer->edit([&](auto& s) { s.ssaoRadius = radius; });
        }

        ImGui::EndTable();
    }
}

void ImGuiLayer::showSsrControls() {
    if (ImGui::BeginTable("Ssr##Table", 2, tableFlags)) {
        const auto mazeLayer = Maze::get().getMazeLayer();

        auto ssrEnabled = mazeLayer->settings().ssrEnabled;
        if (checkboxRow("Enabled", "##ssrenabled", ssrEnabled)) {
            mazeLayer->edit([&](auto& s) { s.ssrEnabled = ssrEnabled; });
        }

        auto planarEnabled = mazeLayer->settings().planarEnabled;
        if (checkboxRow("Planar", "##planarenabled", planarEnabled)) {
            mazeLayer->edit([&](auto& s) { s.planarEnabled = planarEnabled; });
        }

        auto probeEnabled = mazeLayer->settings().probeEnabled;
        if (checkboxRow("Probe", "##probeenabled", probeEnabled)) {
            mazeLayer->edit([&](auto& s) { s.probeEnabled = probeEnabled; });
        }

        auto giEnabled = mazeLayer->settings().giEnabled;
        if (checkboxRow("Global Illumination", "##gienabled", giEnabled)) {
            mazeLayer->edit([&](auto& s) { s.giEnabled = giEnabled; });
        }

        ImGui::EndTable();
    }
}

void ImGuiLayer::showDirectionalLightControls() {
    if (ImGui::BeginTable("DirectionalLights##Table", 2, tableFlags)) {
        const auto mazeLayer  = Maze::get().getMazeLayer();
        auto       castShadow = mazeLayer->settings().directional.castShadow;
        auto       direction  = mazeLayer->settings().directional.direction;
        auto       enabled    = mazeLayer->settings().directional.enabled;

        if (checkboxRow("Enable", "##directionalenable", enabled)) {
            mazeLayer->setDirectionalLightEnabled(enabled);
        }

        static auto colorEditFlags =
            ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel;
        auto dirColor = mazeLayer->settings().directional.color;
        auto color    = ImVec4(dirColor.r, dirColor.g, dirColor.b, 1.F);
        showTableRow([&] {
            ImGui::Text("Color");
            ImGui::TableNextColumn();
            if (ImGui::ColorEdit4("##directionalcolor",
                                  reinterpret_cast<float*>(&color),
                                  colorEditFlags)) {
                mazeLayer->setDirectionalLightColor(
                    glm::vec3(color.x, color.y, color.z));
            }
        });

        std::array vec = { direction.x, direction.y, direction.z };
        showTableRow([&] {
            ImGui::Text("Direction");
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
            if (ImGui::SliderFloat3("##directionaldirection", vec.data(), -50.F,
                                    10.F, "%2.2f",
                                    ImGuiSliderFlags_AlwaysClamp)) {
                mazeLayer->setDirectionalLightDirection(
                    glm::vec3(vec[0], vec[1], vec[2]));
            }
        });

        if (checkboxRow("Cast Shadow", "##directionalshadow", castShadow)) {
            mazeLayer->setDirectionalLightCastsShadow(castShadow);
        }

        ImGui::EndTable();
    }
}

void ImGuiLayer::showShadowControls() {
    if (ImGui::BeginTable("Shadows##Table", 2, tableFlags)) {
        const auto mazeLayer = Maze::get().getMazeLayer();

        showTableRow([&] {
            ImGui::Text("Quality");
            ImGui::TableNextColumn();

            static constexpr std::array<const char*, 3> shadowQualityLabels = {
                "Low",
                "Medium",
                "High",
            };
            static_assert(shadowQualityLabels.size() ==
                          static_cast<size_t>(ShadowQuality::Count));

            auto shadowQualityIndex =
                static_cast<int>(mazeLayer->getShadowQuality());
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
            if (ImGui::Combo("##shadowquality", &shadowQualityIndex,
                             shadowQualityLabels.data(),
                             static_cast<int>(shadowQualityLabels.size()))) {
                const auto quality =
                    static_cast<ShadowQuality>(shadowQualityIndex);
                mazeLayer->setShadowQuality(quality);
                sponge::core::Settings::set("video.shadowQuality",
                                            static_cast<uint32_t>(quality));
                sponge::core::Settings::save();
            }
        });

        auto lambda = mazeLayer->settings().shadowSplitLambda;
        if (sliderRow("Cascade Split", "##shadowsplit", lambda, 0.F, 1.F,
                      "%.2f")) {
            mazeLayer->setShadowSplitLambda(lambda);
        }

        ImGui::EndTable();
    }
}

void ImGuiLayer::showRenderScaleControls() {
    // The slider runs over step counts, so the handle can only rest on a step.
    constexpr int renderScaleStep = 25;
    static_assert(MazeLayer::minRenderScalePercent % renderScaleStep == 0 &&
                  MazeLayer::maxRenderScalePercent % renderScaleStep == 0);

    if (ImGui::BeginTable("RenderScale##Table", 2, tableFlags)) {
        const auto mazeLayer = Maze::get().getMazeLayer();

        showTableRow([&] {
            ImGui::Text("Render Scale");
            ImGui::TableNextColumn();

            const auto percent =
                static_cast<int>(mazeLayer->getRenderScalePercent());
            auto steps = percent / renderScaleStep;
            // "%%" keeps the percent sign through the slider's own format.
            const auto text = std::to_string(percent) + "%%";
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
            if (ImGui::SliderInt(
                    "##renderscale", &steps,
                    static_cast<int>(MazeLayer::minRenderScalePercent) /
                        renderScaleStep,
                    static_cast<int>(MazeLayer::maxRenderScalePercent) /
                        renderScaleStep,
                    text.c_str())) {
                mazeLayer->setRenderScalePercent(
                    static_cast<uint32_t>(steps * renderScaleStep));
            }
            // Saved once the drag ends, not on every frame of it.
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                sponge::core::Settings::set("video.renderScalePercent",
                                            mazeLayer->getRenderScalePercent());
                sponge::core::Settings::save();
            }
        });

        ImGui::EndTable();
    }
}

void ImGuiLayer::showPointLightControls() {
    const auto mazeLayer = Maze::get().getMazeLayer();
    auto       numLights = mazeLayer->settings().numLights;
    auto       range     = mazeLayer->settings().pointRange;
    if (ImGui::SliderInt("Lights ", &numLights, 0, mazeLayer->maxNumLights())) {
        mazeLayer->setNumLights(numLights);
    }

    // Order must match ClusterDebugView.
    static constexpr std::array<const char*, 3> clusterViews = {
        "Off", "Depth slice", "Lights per cluster"
    };
    auto clusterView = static_cast<int>(mazeLayer->getClusterDebug());
    if (ImGui::Combo("Cluster view", &clusterView, clusterViews.data(),
                     static_cast<int>(clusterViews.size()))) {
        mazeLayer->setClusterDebug(
            static_cast<sponge::render::ClusterDebugView>(clusterView));
    }

    // The lights of a model keep the range their file gives them.
    ImGui::BeginDisabled(mazeLayer->hasModelLights());
    if (ImGui::SliderFloat("Range", &range, minLightRange, maxLightRange,
                           "%.0f", ImGuiSliderFlags_Logarithmic)) {
        mazeLayer->setPointRange(range);
    }
    ImGui::EndDisabled();

    if (ImGui::BeginTable("PointLights##Table", 1,
                          ImGuiTableFlags_NoPadInnerX |
                              ImGuiTableFlags_NoPadOuterX)) {
        auto ambientStrength = mazeLayer->getAmbientStrength();

        showTableRow([&] {
            if (ImGui::SliderFloat("Ambient Strength", &ambientStrength, 0.F,
                                   1.F, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
                mazeLayer->setAmbientStrength(ambientStrength);
            }
        });

        ImGui::EndTable();
    }
}

void ImGuiLayer::showResourcesSection() {
    if (!ImGui::CollapsingHeader("Resources")) {
        return;
    }

    showResourceTree("Fonts", [] { showFontsTable(); });
    showResourceTree("Layers", [] {
        auto* const layerStack = Maze::get().getLayerStack();
        showLayersTable(layerStack);
    });
    showResourceTree("Models", [] { showModelsTable(); });
    showResourceTree("Shaders", [] { showShadersTable(); });
    showResourceTree("Textures", [] { showTexturesTable(); });
}

void ImGuiLayer::showLogWindow(const float width, const float height) {
    ImGui::SetNextWindowPos({ 0.F, height - logHeight });
    ImGui::SetNextWindowSize({ width, logHeight });

    if (ImGui::Begin("Logging", &hasLogMenu,
                     windowFlags | ImGuiWindowFlags_NoScrollbar)) {
        showLogging();
    } else {
        hasLogMenu = false;
    }
    ImGui::End();
}

float ImGuiLayer::getLogSelectionMaxWidth(
    const std::span<const char* const> list) {
    const auto maxWidth = std::accumulate(
        list.begin(), list.end(), 0.0f,
        [](const float currMax, const char* item) {
            return std::max(ImGui::CalcTextSize(item).x, currMax);
        });

    return maxWidth + (ImGui::GetStyle().FramePadding.x * 2) +
           ImGui::GetFrameHeight();
}

void ImGuiLayer::showMenu() {
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Exit")) {
                Maze::get().exit();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            if (ImGui::MenuItem("App Info", nullptr, hasAppInfoMenu)) {
                hasAppInfoMenu = !hasAppInfoMenu;
            }
            if (ImGui::MenuItem("Logging", nullptr, hasLogMenu)) {
                hasLogMenu = !hasLogMenu;
            }
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }
}

void ImGuiLayer::showFontsTable() {
    const auto& fonts = AssetManager::getFonts();
    showSimpleTable("fontsTable", fonts);
}

void ImGuiLayer::showLayersTable(LayerStack* const layerStack) {
    const auto activeColor   = ImGui::GetColorU32(ImVec4(.3F, .7F, .3F, .35F));
    const auto inactiveColor = ImGui::GetColorU32(ImVec4(.5F, .5F, .3F, .3F));

    if (ImGui::BeginTable("layerTable", 1)) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, compactSpacing);

        for (auto it = layerStack->rbegin(); it != layerStack->rend(); ++it) {
            const auto& layer = *it;
            ImGui::TableNextRow();

            const ImU32 cellBgColor =
                layer->isActive() ? activeColor : inactiveColor;
            ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, cellBgColor);

            ImGui::TableNextColumn();
            ImGui::Text("%s", layer->getName().c_str());
        }

        ImGui::PopStyleVar();
        ImGui::EndTable();
    }
}

void ImGuiLayer::showModelsTable() {
    if (ImGui::BeginTable("modelsTable", 1)) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, compactSpacing);

        const auto& models = AssetManager::getModels();

        for (const auto& key : models | std::views::keys) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto& model = models.at(key);
            ImGui::Text("%s", fmt::format("{:10s} vertices {:7d} indices {:7d}",
                                          key, model->getNumVertices(),
                                          model->getNumIndices())
                                  .c_str());
        }

        ImGui::PopStyleVar();
        ImGui::EndTable();
    }
}

void ImGuiLayer::showShadersTable() {
    const auto& shaders = AssetManager::getShaders();
    showSimpleTable("shaderTable", shaders);
}

void ImGuiLayer::showTexturesTable() {
    if (ImGui::BeginTable("textureTable", 1)) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, compactSpacing);

        const auto& textures = AssetManager::getTextures();

        for (const auto& key : textures | std::views::keys) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%s", key.c_str());
            ImGui::Image(textures.at(key)->imguiTextureId(), ImVec2(200, 200));
        }

        ImGui::PopStyleVar();
        ImGui::EndTable();
    }
}

void ImGuiLayer::showLogging() {
    static ImGuiTextFilter filter;
    static auto            logLevelWidth = getLogSelectionMaxWidth(levelNames);
    static auto categoriesWidth = getLogSelectionMaxWidth(categoryNames);
    static spdlog::level::level_enum activeLogLevel = spdlog::get_level();
    static auto                      activeCategory = 0;

    showLogControls(filter, logLevelWidth, categoriesWidth, activeLogLevel,
                    activeCategory);
    showLogMessages(filter, activeLogLevel, activeCategory);
}

void ImGuiLayer::showLogControls(ImGuiTextFilter&           filter,
                                 const float                logLevelWidth,
                                 const float                categoriesWidth,
                                 spdlog::level::level_enum& activeLogLevel,
                                 int&                       activeCategory) {
    ImGui::SetNextItemWidth(logLevelWidth);
    ImGui::Combo("##activeLogLevel", reinterpret_cast<int*>(&activeLogLevel),
                 levelNames.data(), static_cast<int>(levelNames.size()));
    ImGui::SameLine();

    ImGui::SetNextItemWidth(categoriesWidth);
    ImGui::Combo("##categories", reinterpret_cast<int*>(&activeCategory),
                 categoryNames.data(), static_cast<int>(categoryNames.size()));
    ImGui::SameLine();

    ImGui::TextUnformatted("Filter:");
    ImGui::SameLine();

    filter.Draw("##filter", ImGui::GetWindowWidth() - ImGui::GetCursorPosX() -
                                ImGui::CalcTextSize("Reset").x -
                                (ImGui::GetStyle().FramePadding.x * 6));
    ImGui::SameLine();

    if (ImGui::Button("Reset")) {
        activeLogLevel = spdlog::get_level();
        activeCategory = 0;
        filter.Clear();
    }

    ImGui::Separator();
}

void ImGuiLayer::showLogMessages(const ImGuiTextFilter&          filter,
                                 const spdlog::level::level_enum activeLogLevel,
                                 const int activeCategory) {
    ImGui::BeginChild("LogTextView",
                      ImVec2(0, -ImGui::GetStyle().ItemSpacing.y),
                      ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_HorizontalScrollbar);

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4, 1));

    sponge::logging::MessageBuffer::get().forEach(
        [&](const sponge::logging::LogItem& item) {
            const auto level =
                static_cast<spdlog::level::level_enum>(item.level);
            if (shouldShowLogMessage(item.message, item.loggerName, level,
                                     filter, activeLogLevel, activeCategory)) {
                renderLogMessage(item.message, level);
            }
        });

    ImGui::PopStyleVar();

    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
        ImGui::SetScrollHereY(1.F);
    }

    ImGui::EndChild();
}

bool ImGuiLayer::shouldShowLogMessage(
    const std::string& message, const std::string& loggerName,
    const spdlog::level::level_enum level, const ImGuiTextFilter& filter,
    const spdlog::level::level_enum activeLogLevel, const int activeCategory) {
    if (level < activeLogLevel) {
        return false;
    }

    if (activeCategory > 0) {
        if (const auto category = std::string(categoryNames[activeCategory]);
            !isCaseInsensitiveEqual(loggerName, category)) {
            return false;
        }
    }

    return filter.PassFilter(message.c_str());
}

void ImGuiLayer::renderLogMessage(const std::string&              message,
                                  const spdlog::level::level_enum level) {
    const auto color    = getLogLevelColor(level);
    const bool hasColor = color.has_value();

    if (hasColor) {
        ImGui::PushStyleColor(ImGuiCol_Text, color.value());
    }

    ImGui::TextUnformatted(message.c_str());

    if (hasColor) {
        ImGui::PopStyleColor();
    }
}

std::optional<ImVec4>
    ImGuiLayer::getLogLevelColor(const spdlog::level::level_enum level) {
    switch (level) {
        case spdlog::level::debug:
            return darkDebugColor;
        case spdlog::level::warn:
            return darkWarnColor;
        case spdlog::level::err:
            return darkErrorColor;
        default:
            return std::nullopt;
    }
}

bool ImGuiLayer::isCaseInsensitiveEqual(const std::string& str1,
                                        const std::string& str2) {
    return str1.size() == str2.size() &&
           std::equal(str1.begin(), str1.end(), str2.begin(),
                      [](char a, char b) {
                          return std::tolower(static_cast<unsigned char>(a)) ==
                                 std::tolower(static_cast<unsigned char>(b));
                      });
}
}  // namespace game::layer::imgui
