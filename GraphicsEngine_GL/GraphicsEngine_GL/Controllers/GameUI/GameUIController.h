#pragma once

#include <unordered_set>
#include <RmlUi/Include/RmlUi/Core/Core.h>
#include <RmlUi/Backends/RmlUi_Renderer_GL3.h>
#include "Controller.h"
#include "InputController.h"
#include "RmlUi/Core/EventListener.h"

class GameUIController : public Controller, public Rml::EventListener
{
public:
    GameUIController(InputController* _inputController, int _mode) { inputController = _inputController; mode = _mode; }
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

    void ProcessEvent(Rml::Event &event);

    Rml::Element* GetElement(std::string id);

    std::string GetUIText(std::string id);
    void SetUIText(std::string id, std::string text);
    
    bool WasButtonClicked(std::string id);

    void SetUISliderValue(std::string id, float value);
    float GetUISliderValue(std::string id);

private:
    Rml::Context* context = nullptr;
    std::unique_ptr<RenderInterface_GL3> renderer;
    InputController* inputController;

    float viewportX = 0.0f;
    float viewportY = 0.0f;

    float viewportWidth = 0.0f;
    float viewportHeight = 0.0f;

    int mode;

    bool viewportHovered = false;
    bool mouseWasPressed = false;
    bool uiMousePressed = false;

    std::unordered_set<std::string> clickedButtons;

    const float PERCENTAGE_MULTIPLIER = 100.f;
};
