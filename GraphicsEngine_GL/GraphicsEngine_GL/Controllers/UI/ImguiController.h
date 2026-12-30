#pragma once


#include "FrameBufferController.h"
#include "ThirdParty/include/imgui/imgui.h"
#include "ThirdParty/include/imgui/imgui_impl_glfw.h"
#include "ThirdParty/include/imgui/imgui_impl_opengl3.h"
#include "WindowController.h"
#include "../Controller.h"
#include <filesystem>
#include <algorithm>
#include <vector>
#include <string>
#include <cstring>
#include <system_error>

#include "Refactor/RefactorEngine.h"

class GameObject;
class Component;
class WorldController;

namespace fs = std::filesystem;

class ImguiController : public Controller
{
public:
    ImguiController(WindowController* controller, FrameBufferController* frameBuffer, WorldController* controllerWorld, RefactorEngine* refactorEngine);
    ~ImguiController();

    bool Init() override;
    update_status PreUpdate() override;
    update_status PostUpdate() override;

    Component *AddComponent(const std::string &className, GameObject *gameObject);

    void ReplaceAll(std::string &text, const std::string &from, const std::string &to);

    void SetGameCamera(FrameBufferController* framebuffer);

    void DrawAssetBrowser();

    bool CleanUp() override;

    WorldController* GetWorldController() { return worldController; }

    bool RestartEngine;
    bool PerformRestartWithBackup;

    std::string CurrentSceneName;

private:
    bool contextCreated = false;
    WindowController* windowController;
    FrameBufferController* frameBufferController;
    WorldController* worldController;
    GameObject* selectedGameObject = nullptr;
    GLFWwindow* window;
    FrameBufferController* gameCameraFramebuffer;
    RefactorEngine* refactorEngineController;
};