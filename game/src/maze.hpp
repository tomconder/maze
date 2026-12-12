#pragma once

#include "event/applicationevent.hpp"
#include "event/event.hpp"
#include "layer/fpslayer.hpp"
#include "layer/loadinglayer.hpp"
#include "layer/mazelayer.hpp"
#include "layer/menu/audiomenu.hpp"
#include "layer/menu/confirmmenu.hpp"
#include "layer/menu/exitmenu.hpp"
#include "layer/menu/intromenu.hpp"
#include "layer/menu/keymapmenu.hpp"
#include "layer/splashscreenlayer.hpp"
#include "platform/glfw/core/application.hpp"

#ifdef ENABLE_IMGUI
#include "layer/imgui/imguilayer.hpp"
#else
#include "layer/imgui/noopimguilayer.hpp"
#endif

#include "layer/menu/optionmenu.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace game {
#ifndef NDEBUG
// Debug builds only; the command-line flags fill it in.
struct CaptureOptions {
    // Non-zero skips the splash and intro screens, loads the maze and renders
    // that many frames, then exits. See FrameCapture.
    uint32_t    frames   = 0;
    bool        nanStats = false;
    std::string off;
    float       walk     = 0.F;
    uint32_t    cascades = 0;
    int32_t     lights   = -1;
    // Non-empty skips the splash, shows that menu screen and writes one
    // capture. See MenuCaptureLayer.
    std::string menu;
    // Non-empty loads assets/scenes/<scene>.yaml instead of maze.yaml.
    std::string scene;
};
#endif

class Maze final : public sponge::platform::glfw::core::Application {
public:
#ifdef NDEBUG
    explicit Maze(
        sponge::platform::glfw::core::ApplicationSpecification specification);
#else
    Maze(sponge::platform::glfw::core::ApplicationSpecification specification,
         CaptureOptions                                         capture = {});
#endif

    bool onUserCreate() override;

    bool onUserDestroy() override;

    bool onUserUpdate(double elapsedTime) override;

    void onEvent(sponge::event::Event& event) override;

    static Maze& get() {
        return static_cast<Maze&>(Application::get());
    }

    std::shared_ptr<layer::menu::AudioMenu> getAudioMenu() const {
        return audioMenu;
    }

    std::shared_ptr<layer::menu::ConfirmMenu> getConfirmMenu() const {
        return confirmMenu;
    }

    std::shared_ptr<layer::menu::ExitMenu> getExitMenu() const {
        return exitMenu;
    }

    std::shared_ptr<layer::imgui::ImGuiLayer> getImGuiLayer() const {
        return imguiLayer;
    }

    std::shared_ptr<layer::menu::IntroMenu> getIntroMenu() const {
        return introMenu;
    }

    std::shared_ptr<layer::menu::KeyMapMenu> getKeyMapMenu() const {
        return keyMapMenu;
    }

    // The options screen is one layer per tab, and only one of them is ever
    // active — ask this rather than any single layer.
    bool isOptionsOpen() const {
        return optionMenu->isActive() || keyMapMenu->isActive() ||
               audioMenu->isActive();
    }

    std::shared_ptr<layer::LoadingLayer> getLoadingLayer() const {
        return loadingLayer;
    }

    std::shared_ptr<layer::MazeLayer> getMazeLayer() const {
        return mazeLayer;
    }

    std::shared_ptr<layer::menu::OptionMenu> getOptionMenu() const {
        return optionMenu;
    }

    thread::AntiAliasing getAntiAliasing() const {
        return mazeLayer->settings().antiAliasing;
    }

    void setAntiAliasing(thread::AntiAliasing val) {
        mazeLayer->setAntiAliasing(val);
    }

    bool isBloomEnabled() const {
        return mazeLayer->settings().bloomEnabled;
    }

    void setBloomEnabled(bool val) {
        mazeLayer->edit([val](auto& s) { s.bloomEnabled = val; });
    }

    void exit() {
        isRunning = false;
    }

private:
    // The render thread clears it when a capture run ends.
    std::atomic<bool> isRunning{ true };

#ifndef NDEBUG
    CaptureOptions capture;

    void setUpCapture();
    void startCaptureLoad();
#endif

    std::shared_ptr<layer::menu::AudioMenu> audioMenu =
        std::make_shared<layer::menu::AudioMenu>();
    std::shared_ptr<layer::menu::ConfirmMenu> confirmMenu =
        std::make_shared<layer::menu::ConfirmMenu>();
    std::shared_ptr<layer::menu::ExitMenu> exitMenu =
        std::make_shared<layer::menu::ExitMenu>();
    std::shared_ptr<layer::FpsLayer> fpsLayer =
        std::make_shared<layer::FpsLayer>();
    std::shared_ptr<layer::imgui::ImGuiLayer> imguiLayer =
        std::make_shared<layer::imgui::ImGuiLayer>();
    std::shared_ptr<layer::menu::IntroMenu> introMenu =
        std::make_shared<layer::menu::IntroMenu>();
    std::shared_ptr<layer::menu::KeyMapMenu> keyMapMenu =
        std::make_shared<layer::menu::KeyMapMenu>();
    std::shared_ptr<layer::LoadingLayer> loadingLayer =
        std::make_shared<layer::LoadingLayer>();
    std::shared_ptr<layer::MazeLayer>        mazeLayer;
    std::shared_ptr<layer::menu::OptionMenu> optionMenu =
        std::make_shared<layer::menu::OptionMenu>();
    std::shared_ptr<layer::SplashScreenLayer> splashScreenLayer =
        std::make_shared<layer::SplashScreenLayer>();

    bool onWindowClose(const sponge::event::WindowCloseEvent& event);
};
}  // namespace game
