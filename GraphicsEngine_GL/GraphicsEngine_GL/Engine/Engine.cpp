#include "Engine.h"
#include <Generated/RegisterComponents.h>

bool Engine::StartApplication(RunTimeMode _mode)
{
    application = new Application();

    RegisterProjectComponents();

    windowController = new WindowController();

    openGLController = new OpenGLController();

    frameBufferController = new FrameBufferController(0);

    inputController = new InputController();

    gameUIController = new GameUIController(inputController);

    audioController = new AudioController();

    worldController = new WorldController(
        frameBufferController,
        gameUIController,
        inputController,
        audioController
    );

    //if(_mode == EDITOR_MODE)
    worldController->SceneToLoad = LastLoadedWorld;

    auto* refactorEngineController = new RefactorEngine();

    auto* imguiController = new ImguiController(
        windowController,
        frameBufferController,
        worldController,
        refactorEngineController
    );

    auto* engineController = new EngineController(imguiController);

    application->AddController(windowController);
    application->AddController(openGLController);
    application->AddController(frameBufferController);
    application->AddController(worldController);
    application->AddController(imguiController);
    application->AddController(engineController);
    application->AddController(audioController);

    auto& controllers = application->GetControllers();

    std::swap(controllers[1], controllers[4]);
    std::swap(controllers[4], controllers[2]);

    controllers.insert(
        controllers.begin() + 3,
        gameUIController
    );

    if (!application->Init())
    {
        std::cerr
            << "[MAIN] Error starting the engine."
            << std::endl;

        delete application;
        return false;
    }

    return true;
}