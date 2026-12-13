#pragma once

#include "Controller.h"

class RefactorEngine : public Controller
{
public:

    RefactorEngine();
    ~RefactorEngine() override;

    bool Init() override;

    update_status PreUpdate() override;
    update_status Update() override;
    update_status PostUpdate() override;

    bool RenameAllClassesFromScenes(std::string _oldName, std::string _newName);

    bool RenameReferenceFromScenes(std::string _oldName, std::string _newName);

    bool CleanUp() override;

private:

};