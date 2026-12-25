#include <iostream>
#include "Application.h"
#include "Controllers/Worlds/WorldController.h"
#include "Engine/Engine.h"

int main()
{
    Engine* EngineController = new Engine();

    EngineController->StartApplication(Engine::EDITOR_MODE);
    Application* App = EngineController->GetApplication();

    while (true)
    {
        update_status status = App->PreUpdate();

        if (status == UPDATE_STOP ||
            status == UPDATE_ERROR)
            break;

        status = App->Update();

        if (status == UPDATE_STOP ||
            status == UPDATE_ERROR)
            break;

        status = App->PostUpdate();

        if (status == UPDATE_STOP ||
            status == UPDATE_ERROR)
            break;
    }

    if (!App->CleanUp())
    {
        std::cerr
            << "[MAIN] Error cleaning up engine."
            << std::endl;

        delete App;
        return -1;
    }

    delete App;

    return 0;
}
