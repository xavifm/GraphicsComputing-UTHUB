#include "Object/GameObject/GameObject.h"
#include "CameraComponent.h"
#include "Globals.h"
#include "WorldController.h"

CameraComponent::CameraComponent()
{
    cameraController = nullptr;

    frameBufferController = new FrameBufferController(1);
    frameBufferController->Init();
}

CameraComponent::~CameraComponent()
{
    if (cameraController)
    {
        delete cameraController;
        cameraController = nullptr;
    }

    if (frameBufferController)
    {
        frameBufferController->CleanUp();

        delete frameBufferController;
        frameBufferController = nullptr;
    }
}

void CameraComponent::Update()
{
    auto* object = GetAttachedGameObject();

    if (!object || !object->worldController)
        return;

    SerializableComponent<CameraComponent>::Update();

    if (!cameraController)
    {
        auto* inputController =
            object->worldController->GetInputController();

        if (!inputController)
            return;

        cameraController = new CameraController(false, inputController);
        cameraController->Init();
    }

    cameraController->SetCameraPosition(
        object->position + Vector3D(localX, localY, localZ)
    );

    cameraController->SetCameraRotation(
        object->rotation + Vector3D(localRX, localRY, localRZ)
    );

    cameraController->Update();
}
