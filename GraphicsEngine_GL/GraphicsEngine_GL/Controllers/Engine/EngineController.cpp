#include "EngineController.h"
#include "ImguiController.h"
#include <fstream>
#include <sstream>
#include <iomanip>
#include <filesystem>


EngineController::EngineController(ImguiController* _imguiController)
{
    imguiController = _imguiController;
}

EngineController::~EngineController()
{
}

bool EngineController::Init() {
    return Controller::Init();
}

update_status EngineController::PreUpdate()
{
    return Controller::PreUpdate();
}

update_status EngineController::Update()
{
    if (imguiController != nullptr)
    {
        if (imguiController->RestartEngine)
        {
            RestartEngine();
            imguiController->RestartEngine = false;
        }

        if (imguiController->PerformRestartWithBackup)
        {
            imguiController->PerformRestartWithBackup = false;
            RestartEngine(imguiController->CurrentSceneName);
        }
    }

    return Controller::Update();
}

bool EngineController::CleanUp()
{
    return Controller::CleanUp();
}

bool EngineController::RestartEngine(const std::string& sceneName)
{
    namespace fs = std::filesystem;

    const fs::path projectDir = fs::current_path();
    const fs::path buildDir = projectDir;

    auto runCommand = [](const char* const argv[]) -> bool
    {
        pid_t pid = fork();

        if (pid < 0)
            return false;

        if (pid == 0)
        {
            execvp(argv[0], const_cast<char* const*>(argv));
            _exit(127);
        }

        int status = 0;

        if (waitpid(pid, &status, 0) < 0)
            return false;

        return WIFEXITED(status) && WEXITSTATUS(status) == 0;
    };

    const std::string project = projectDir.string() + "/../";
    const std::string build = buildDir.string();

    const char* configureArgs[] = {
        "cmake",
        "-S", project.c_str(),
        "-B", build.c_str(),
        nullptr
    };

    if (!runCommand(configureArgs))
    {
        std::cerr << "Error configurant CMake\n";
        return false;
    }

    const fs::path registerHeader = projectDir.parent_path() / "GraphicsEngine_GL/Generated/RegisterComponents.h";
    std::cout << registerHeader;

    if (!SetLastLoadedWorld(registerHeader, sceneName))
    {
        std::cerr << "Error guardant LastLoadedWorld\n";
        return false;
    }

    const char* buildArgs[] = {
        "cmake",
        "--build", build.c_str(),
        "-j", "4",
        nullptr
    };

    if (!runCommand(buildArgs))
    {
        std::cerr << "Error compilant el motor\n";
        return false;
    }

    const fs::path executable = buildDir / "GraphicsEngine_GL";

    const std::string exePath = executable.string();

    char* const args[] = {
        const_cast<char*>(exePath.c_str()),
        nullptr
    };

    execv(exePath.c_str(), args);

    std::cerr << "Error reiniciant el motor\n";
    return false;
}

bool EngineController::SetLastLoadedWorld(
    const std::filesystem::path& headerPath,
    const std::string& sceneName)
{
    std::ifstream input(headerPath);

    if (!input)
        return false;

    std::ostringstream buffer;
    buffer << input.rdbuf();

    std::string content = buffer.str();

    input.close();

    const std::string variable = "std::string LastLoadedWorld";

    const size_t start = content.find(variable);

    if (start == std::string::npos)
        return false;

    size_t end = content.find('\n', start);

    if (end == std::string::npos)
        end = content.size();

    if (sceneName.find_first_of("\r\n") != std::string::npos)
        return false;

    std::ostringstream declaration;

    declaration << variable
                << " = "
                << std::quoted(sceneName)
                << ";";

    content.replace(
        start,
        end - start,
        declaration.str());

    std::ofstream output(headerPath, std::ios::trunc);

    if (!output)
        return false;

    output << content;
    output.close();

    return static_cast<bool>(output);
}