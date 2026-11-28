#include "Object/GameObject/GameObject.h"
#include "CameraComponent.h"
#include "Globals.h"
#include "WorldController.h"

CameraComponent::CameraComponent()
{
    frameBufferController = new FrameBufferController(1);
    frameBufferController->Init();
}

CameraComponent::~CameraComponent()
{
}

void CameraComponent::Update()
{
    if (GetAttachedGameObject() != nullptr && cameraController != nullptr)
    {
        InputController* inputController = GetAttachedGameObject()->worldController->GetInputController();
        cameraController = new CameraController(false, inputController);
        cameraController->Init();
    }

    SerializableComponent<CameraComponent>::Update();

    Vector3D worldPosition = GetAttachedGameObject()->position;
    Vector3D worldRotation = GetAttachedGameObject()->rotation;

    positionX = worldPosition.x + localX;
    positionY = worldPosition.y + localY;
    positionZ = worldPosition.z + localZ;

    rotationX = worldRotation.x + localRX;
    rotationY = worldRotation.y + localRY;
    rotationZ = worldRotation.z + localRZ;

    if (cameraController)
    {
        cameraController->SetCameraPosition(Vector3D(positionX, positionY, positionZ));
        cameraController->SetCameraRotation(Vector3D(rotationX, rotationY, rotationZ));
        cameraController->Update();
    }
}
