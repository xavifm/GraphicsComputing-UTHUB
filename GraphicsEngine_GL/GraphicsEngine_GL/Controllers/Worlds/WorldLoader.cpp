#include "WorldLoader.h"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

#include "Model.h"
#include "Component/ComponentRegistry.h"
#include "Object/Object.h"
#include "Object/GameObject//GameObject.h"
#include "Model/Model.h"


std::vector<GameObject*> WorldLoader::GetWorldObjects(std::string _fileName, WorldController* _worldController, bool _isReloading)
{
    std::vector<GameObject*> objects;

    if (_isReloading)
        _fileName.append(BACKUP_EXTENSION);

    std::ifstream file(_fileName);

    if (!file.is_open())
    {
        std::cerr << "WorldLoader: Could not open the file: "
                  << _fileName << std::endl;

        return objects;
    }

    std::string token;

    while (file >> token)
    {
        if (token != "OBJECT")
            continue;

        std::string objectType;
        file >> objectType;

        Object* object = nullptr;

        // ---------------------------------------------------------
        // GAME OBJECT
        // ---------------------------------------------------------

        if (objectType == "GAMEOBJECT")
        {
            Vector3D position;
            Vector3D rotation;
            Vector3D size;

            position = { 0.0f, 0.0f, 0.0f };
            rotation = { 0.0f, 0.0f, 0.0f };
            size     = { 1.0f, 1.0f, 1.0f };

            GameObject* gameObject = new GameObject(position, size, _worldController);

            while (file >> token)
            {
                if (token == "NAME")
                {
                    std::string name;
                    file >> std::quoted(name);

                    gameObject->SetName(name);
                }

                else if (token == "PARENT_OBJECT")
                {
                    std::string parentNameStr;
                    file >> std::quoted(parentNameStr);
                    gameObject->parentName = parentNameStr;
                }

                else if (token == "POSITION")
                {
                    file >> gameObject->position.x
                         >> gameObject->position.y
                         >> gameObject->position.z;
                }

                else if (token == "ROTATION")
                {
                    file >> gameObject->rotation.x
                         >> gameObject->rotation.y
                         >> gameObject->rotation.z;
                }

                else if (token == "SIZE")
                {
                    file >> gameObject->size.x
                         >> gameObject->size.y
                         >> gameObject->size.z;
                }

                // -------------------------------------------------
                // COMPONENT
                // -------------------------------------------------

                else if (token == "COMPONENT")
                {
                    std::string componentType;
                    file >> componentType;

                    Component* component = ComponentRegistry::Create(componentType, *gameObject);

                    if (component != nullptr)
                    {
                        component->Load(file);

                        if (!file)
                        {
                            throw std::runtime_error(
                                "Error reading the component: " + componentType);
                        }
                    }
                }

                else if (token == "END_OBJECT")
                {
                    objects.push_back(gameObject);
                    break;
                }
            }

            object = gameObject;
        }
    }

    file.close();

    return objects;
}


bool WorldLoader::SaveWorld(
    std::vector<GameObject*> _objects,
    std::string _fileName,
    bool _isReloading
)
{
    if (_isReloading)
        _fileName.append(BACKUP_EXTENSION);

    std::ofstream file(_fileName);

    if (!file.is_open())
    {
        std::cerr << "WorldLoader: Could not create the file: "
                  << _fileName << std::endl;

        return false;
    }

    for (Object* object : _objects)
    {
        if (object == nullptr)
            continue;

        // ---------------------------------------------------------
        // GAME OBJECT
        // ---------------------------------------------------------

        if (GameObject* gameObject = dynamic_cast<GameObject*>(object))
        {
            file << "OBJECT GAMEOBJECT\n";

            file << "NAME "
                 << std::quoted(gameObject->GetName())
                 << "\n";

            if (gameObject->parent != nullptr)
            {
                file << "PARENT_OBJECT "
                     << std::quoted(gameObject->parent->GetName())
                     << "\n";
            }

            file << "POSITION "
                 << gameObject->position.x << " "
                 << gameObject->position.y << " "
                 << gameObject->position.z << "\n";

            file << "ROTATION "
                 << gameObject->rotation.x << " "
                 << gameObject->rotation.y << " "
                 << gameObject->rotation.z << "\n";

            file << "SIZE "
                 << gameObject->size.x << " "
                 << gameObject->size.y << " "
                 << gameObject->size.z << "\n";

            // -----------------------------------------------------
            // COMPONENTS
            // -----------------------------------------------------

            for (Component* component : gameObject->GetFullComponentsList())
            {
                if (!component)
                    continue;

                file << "COMPONENT " << component->GetTypeName() << "\n";
                component->Save(file);
            }

            file << "END_OBJECT\n\n";
        }
    }

    file.close();

    return true;
}