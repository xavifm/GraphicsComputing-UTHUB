#include "GameUIController.h"
#include <memory>
#include <iostream>
#include "RmlUi/Core/Context.h"
#include "RmlUi/Core/Element.h"
#include "GLFW/glfw3.h"

GameUIController::~GameUIController() = default;

void GameUIController::SetViewport(float x, float y, float width, float height)
{
    viewportX = x;
    viewportY = y;

    viewportWidth = width;
    viewportHeight = height;
}

void GameUIController::SetViewportHovered(bool hovered)
{
    viewportHovered = hovered;
}

bool GameUIController::Init()
{
    if (context)
        return true;

    renderer = std::make_unique<RenderInterface_GL3>();

    if (!static_cast<bool>(*renderer))
    {
        std::cerr
            << "[GameUIController] Failed to create GL3 renderer\n";

        renderer.reset();
        return false;
    }

    renderer->SetViewport(SCREEN_WIDTH, SCREEN_HEIGHT);

    Rml::SetRenderInterface(renderer.get());

    if (!Rml::Initialise())
    {
        std::cerr
            << "[GameUIController] Failed to initialize RmlUi\n";

        Rml::SetRenderInterface(nullptr);
        renderer.reset();
        return false;
    }

    context = Rml::CreateContext(
        "GameUI",
        Rml::Vector2i(1280, 720)
    );

    if (!context)
    {
        std::cerr
            << "[GameUIController] Failed to create context\n";

        Rml::Shutdown();
        Rml::SetRenderInterface(nullptr);
        renderer.reset();
        return false;
    }

    if (!Rml::LoadFontFace(
        "./Assets/Lato-Regular.ttf"))
    {
        std::cerr
            << "[GameUIController] Failed to load font\n";
    }

    std::cout
        << "[GameUIController] RmlUi initialized\n";

    return true;
}


update_status GameUIController::PreUpdate()
{
    return UPDATE_CONTINUE;
}

update_status GameUIController::Update()
{
    if (!context || !inputController)
        return UPDATE_CONTINUE;

    Vector2D mousePosition =
        inputController->GetMousePosition();

    float localX = mousePosition.x - viewportX;
    float localY = mousePosition.y - viewportY;

    bool mousePressed = inputController->GetMouseButton(
        GLFW_MOUSE_BUTTON_LEFT,
        GLFW_PRESS
    );

    bool inside =
        viewportHovered &&
        viewportWidth > 0 &&
        viewportHeight > 0 &&
        localX >= 0 &&
        localY >= 0 &&
        localX < viewportWidth &&
        localY < viewportHeight;

    if (inside)
    {
        Rml::Vector2i dimensions = context->GetDimensions();

        int mouseX = static_cast<int>(
            localX * dimensions.x / viewportWidth
        );

        int mouseY = static_cast<int>(
            localY * dimensions.y / viewportHeight
        );

        ProcessMouseMove(mouseX, mouseY);

        if (mousePressed && !mouseWasPressed)
        {
            context->ProcessMouseButtonDown(0, 0);
            uiMousePressed = true;
        }
    }
    else
    {
        context->ProcessMouseLeave();
    }

    if (!mousePressed && uiMousePressed)
    {
        context->ProcessMouseButtonUp(0, 0);
        uiMousePressed = false;
    }

    mouseWasPressed = mousePressed;

    context->Update();

    return UPDATE_CONTINUE;
}

update_status GameUIController::PostUpdate()
{
    return UPDATE_CONTINUE;
}

void GameUIController::ProcessMouseMove(int x, int y)
{
    if (!context)
        return;

    context->ProcessMouseMove(x, y, 0);

    Rml::Element* element = context->GetHoverElement();

    if (element)
    {
        std::cout
            << "[GameUI] Mouse: " << x << ", " << y
            << " | Tag: " << element->GetTagName()
            << " | ID: " << element->GetId()
            << '\n';
    }
}

bool GameUIController::CleanUp()
{
    Shutdown();
    return true;
}

void GameUIController::Render()
{
    if (!context || !renderer)
        return;

    GLint fbo = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);

    context->Update();

    renderer->SetViewport(1280, 720);

    renderer->BeginFrame();
    context->Render();
    renderer->EndFrame();

    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
}

void GameUIController::Shutdown()
{
    if (context)
    {
        Rml::RemoveContext(context->GetName());
        context = nullptr;
    }
}

Rml::Context* GameUIController::GetContext()
{
    return context;
}
