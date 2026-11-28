#pragma once

#include <RmlUi/Include/RmlUi/Core/Core.h>
#include <RmlUi/Backends/RmlUi_Renderer_GL3.h>
#include "Controller.h"
#include "InputController.h"

class GameUIController : public Controller
{
public:
    GameUIController(InputController* _inputController) { inputController = _inputController; }
    ~GameUIController() override;

    void SetViewport(float x, float y, float width, float height);
    void SetViewportHovered(bool hovered);

    bool Init() override;

    update_status PreUpdate() override;
    update_status Update() override;
    update_status PostUpdate() override;

    void ProcessMouseMove(int x, int y);

    bool CleanUp() override;

    void Render();
    void Shutdown();

    Rml::Context* GetContext();

    void UnloadDocuments();

private:
    Rml::Context* context = nullptr;
    std::unique_ptr<RenderInterface_GL3> renderer;
    InputController* inputController;

    float viewportX = 0.0f;
    float viewportY = 0.0f;

    float viewportWidth = 0.0f;
    float viewportHeight = 0.0f;

    bool viewportHovered = false;
    bool mouseWasPressed = false;
    bool uiMousePressed = false;
};
