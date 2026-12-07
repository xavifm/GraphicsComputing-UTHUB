#include "GameObject.h"

#include "BoxCollider.h"
#include "CapsuleCollider.h"
#include "Light.h"
#include "RigidBody.h"
#include "SphereCollider.h"
#include "UIComponent.h"
#include "WorldController.h"
#include "BulletInverseDynamics/details/MultiBodyTreeImpl.hpp"

void GameObject::Start()
{
    Object::Start();
}

void GameObject::Update(float _deltaTime)
{
    Object::Update(_deltaTime);
    SCENE_STATUS sceneStatus = worldController->SceneStatus;

    for (auto& component : GetFullComponentsList())
    {
        if (sceneStatus == SCENE_STATUS::STOPPED || sceneStatus == SCENE_STATUS::PAUSED)
        {
            if (dynamic_cast<CameraComponent*>(component) ||
                dynamic_cast<Light*>(component) ||
                dynamic_cast<Model*>(component) ||
                dynamic_cast<CapsuleCollider*>(component) ||
                dynamic_cast<BoxCollider*>(component) ||
                dynamic_cast<SphereCollider*>(component) ||
                dynamic_cast<UIComponent*>(component))
                component->Update();

            continue;
        }

        component->Update();
    }
}

void GameObject::Destroy()
{
    Object::Destroy();

    for (auto& component : GetFullComponentsList())
    {
        component->Destroy();
    }
}
