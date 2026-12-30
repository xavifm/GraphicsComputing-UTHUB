#pragma once

#include <iostream>
#include <memory>
#include <string>
#include <vector>
#include <algorithm>
#include "Component/Component.h"

class Object
{
public:
    Object() = default;
    virtual ~Object() = default;

    std::string& GetName();
    void SetName(std::string _name);

    void AddComponent(Component* component);

    template<typename T, typename... Args>
    T* AddComponent(Args&&... args)
    {
        static_assert(
            std::is_base_of_v<Component, T>,
            "T should inherit from Component"
        );

        if (T* existing = GetComponent<T>())
        {
            return existing;
        }

        T* component = new T(std::forward<Args>(args)...);

        AddComponent(component);

        return component;
    }

    bool RemoveComponent(Component* component)
    {
        if (component == nullptr)
            return false;

        auto it = std::find(
            components.begin(),
            components.end(),
            component
        );

        if (it == components.end())
            return false;

        Component* componentToDelete = *it;

        components.erase(it);

        componentToDelete->Destroy();
        delete componentToDelete;

        return true;
    }

    template <typename T>
    T* GetComponent()
    {
        if (!std::is_base_of_v<Component, T>)
        {
            std::cout << "T Should hederate from Component!" << std::endl;
            return nullptr;
        }

        for (auto& component : components)
        {
            if (T* result = dynamic_cast<T*>(component))
            {
                return result;
            }
        }

        return nullptr;
    }

    template <typename T>
    std::vector<T*> GetComponents()
    {
        if (!std::is_base_of_v<Component, T>)
        {
            std::cout << "T Should hederate from Component!" << std::endl;
            return {};
        }

        std::vector<T*> result;

        for (auto& component : components)
        {
            if (T* casted = dynamic_cast<T*>(component))
            {
                result.push_back(casted);
            }
        }

        return result;
    }

    std::vector<Component*>& GetFullComponentsList() { return components; }

    virtual void Start();

    virtual void Update(float _deltaTime = 0.0f);

    virtual void Destroy();

protected:
    std::vector<Component*> components;

private:
    std::string name;
};