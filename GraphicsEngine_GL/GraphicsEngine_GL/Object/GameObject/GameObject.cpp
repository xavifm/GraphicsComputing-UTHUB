#include "GameObject.h"

#include "AudioSource.h"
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

    if (parent)
    {
        savedParentPosition = parent->position;
        savedParentRotation = parent->rotation;
    }
}

void GameObject::Update(float _deltaTime)
{
    Object::Update(_deltaTime);
    SCENE_STATUS sceneStatus = worldController->SceneStatus;

    if (parent)
    {
        if (parent->rotation != savedParentRotation)
        {
            Mat4x4 oldRotation =
                Mat4x4::RotateEuler(savedParentRotation);

            Mat4x4 newRotation =
                Mat4x4::RotateEuler(parent->rotation);

            Mat4x4 deltaRotation =
                newRotation * oldRotation.Transpose();

            Vector3D offset = position - savedParentPosition;

            offset = deltaRotation.TransformDirection(offset);

            position = parent->position + offset;

            rotation = (
                deltaRotation * Mat4x4::RotateEuler(rotation)
            ).ToEuler();
        }
        else
        {
            position += parent->position - savedParentPosition;
        }

        savedParentPosition = parent->position;
        savedParentRotation = parent->rotation;
    }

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
                dynamic_cast<UIComponent*>(component) ||
                dynamic_cast<AudioSource*>(component))
                component->Update();

            continue;
        }

        component->Update();
    }
}

void GameObject::Destroy()
{
    Object::Destroy();
}
