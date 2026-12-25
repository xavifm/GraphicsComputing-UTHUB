#include "Application.h"
#include "AudioController.h"
#include "FrameBufferController.h"
#include "ImguiController.h"
#include "InputController.h"
#include "OpenGLController.h"
#include "WindowController.h"
#include "WorldController.h"
#include "Engine/EngineController.h"
#include "GameUI/GameUIController.h"
#include "Refactor/RefactorEngine.h"

class Engine
{
public:
    enum RunTimeMode { EDITOR_MODE, PLAY_MODE };
    Application* GetApplication() { return application; };
    bool StartApplication(RunTimeMode _mode);

    template <typename T>
    T* GetController()
    {
        if (!std::is_base_of_v<Controller, T> || !application)
        {
            std::cout << "T Should hederate from Component!" << std::endl;
            return nullptr;
        }

        for (auto& component : application->GetControllers())
        {
            if (T* result = dynamic_cast<T*>(component))
            {
                return result;
            }
        }

        return nullptr;
    }


private:
    Application* application;

    WindowController* windowController;
    OpenGLController* openGLController;
    FrameBufferController* frameBufferController;
    InputController* inputController;
    GameUIController* gameUIController;
    AudioController* audioController;
    WorldController* worldController;
    RefactorEngine* refactorEngineController;
    ImguiController* imguiController;
    EngineController* engineController;
};
