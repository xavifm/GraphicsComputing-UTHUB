#include "GameUIController.h"
#include <memory>
#include <iostream>
#include "RmlUi/Core/Context.h"
#include "RmlUi/Core/Element.h"
#include "GLFW/glfw3.h"
#include "RmlUi/Core/ElementDocument.h"
#include "RmlUi/Core/Elements/ElementFormControlInput.h"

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
        Rml::Vector2i(SCREEN_WIDTH, SCREEN_HEIGHT)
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

    context->AddEventListener("click", this, true);

    if (!Rml::LoadFontFace(
        "../Lato-Regular.ttf"))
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

    float localX = (mode == 1) ? mousePosition.x - viewportX : mousePosition.x;
    float localY = (mode == 1) ? mousePosition.y - viewportY : mousePosition.y;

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

    if (mode == 0)
        inside = true;

    if (inside)
    {
        Rml::Vector2i dimensions = context->GetDimensions();

        int mouseX = static_cast<int>(
            localX * dimensions.x / viewportWidth
        );

        int mouseY = static_cast<int>(
            localY * dimensions.y / viewportHeight
        );

        if (mode == 1)
            ProcessMouseMove(mouseX, mouseY);
        else
            ProcessMouseMove(localX, localY);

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

    context->Update();

    bool hasVisibleDocuments = false;

    for (int i = 0; i < context->GetNumDocuments(); ++i)
    {
        auto* document = context->GetDocument(i);

        if (document && document->IsVisible())
        {
            hasVisibleDocuments = true;
            break;
        }
    }

    if (!hasVisibleDocuments)
        return;

    GLint fbo = 0;

    glGetIntegerv(
        GL_DRAW_FRAMEBUFFER_BINDING,
        &fbo
    );

    Rml::Vector2i dimensions = context->GetDimensions();

    renderer->SetViewport(
        dimensions.x,
        dimensions.y
    );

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
        clickedButtons.clear();
    }
}

Rml::Context* GameUIController::GetContext()
{
    return context;
}

void GameUIController::UnloadDocuments()
{
    if (!context)
        return;

    context->UnloadAllDocuments();
    clickedButtons.clear();
}

void GameUIController::ProcessEvent(Rml::Event& event)
{
    if (event.GetType() != "click")
        return;

    Rml::Element* element = event.GetTargetElement();

    while (element)
    {
        if (element->GetTagName() == "button")
        {
            std::string id = element->GetId();
            auto clickedButton = clickedButtons.find(id);

            if (clickedButton == clickedButtons.end())
                clickedButtons.insert(id);

            return;
        }

        element = element->GetParentNode();
    }
}

Rml::Element* GameUIController::GetElement(std::string id)
{
    if (!context)
        return nullptr;

    for (int i = 0; i < context->GetNumDocuments(); ++i)
    {
        auto* document = context->GetDocument(i);
        Rml::Element* element = document->GetElementById(id);

        return element;
    }
}

std::string GameUIController::GetUIText(std::string id)
{
    Rml::Element* element = GetElement(id);

    if (!element)
        return "";

    return element->GetInnerRML();

}

void GameUIController::SetUIText(std::string id, std::string text)
{
    Rml::Element* element = GetElement(id);

    if (!element)
        return;

    element->SetInnerRML(text);
}

bool GameUIController::WasButtonClicked(std::string id)
{
    auto it = clickedButtons.find(id);

    if (it == clickedButtons.end())
        return false;

    clickedButtons.erase(it);
    return true;
}

void GameUIController::SetUISliderValue(std::string id, float value)
{
    auto* element = dynamic_cast<Rml::ElementFormControlInput*>(GetElement(id));

    if (!element)
        return;

    float finalFloat = value * PERCENTAGE_MULTIPLIER;

    element->SetValue(std::to_string(finalFloat));
}

float GameUIController::GetUISliderValue(std::string id)
{
    auto* element = dynamic_cast<Rml::ElementFormControlInput*>(GetElement(id));

    if (!element)
        return -1.f;

    return std::stof(element->GetValue());

}
