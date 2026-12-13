#include "ImguiController.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cctype>
#include <fstream>
#include <iterator>
#include <iostream>
#include <memory>
#include <regex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "WorldController.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#include <sys/types.h>
#endif

#include "Component/ComponentRegistry.h"
#include "Controllers/Window/WindowController.h"
#include "Model/Model.h"
#include "GameUI/UIComponent.h"
#include "Audio/AudioSource.h"
#include "Object/GameObject/GameObject.h"

namespace
{
    // Ruta de l'escena carregada o creada actualment.
    fs::path g_activeScenePath;

    // Ruta original del backup creat en iniciar Play.
    fs::path g_playBackupScenePath;

    // GLFW rep fitxers arrossegats des del gestor de fitxers del sistema.
    struct ExternalFileDrop
    {
        std::vector<fs::path> files;
        double x = 0.0, y = 0.0;
    };
    std::vector<ExternalFileDrop> g_externalFileDrops;
    GLFWdropfun g_previousDropCallback = nullptr;

    void OnExternalFilesDropped(GLFWwindow* glfwWindow, int count, const char** paths)
    {
        if (count > 0 && paths != nullptr)
        {
            ExternalFileDrop drop;
            glfwGetCursorPos(glfwWindow, &drop.x, &drop.y);
            for (int i = 0; i < count; ++i)
                if (paths[i] != nullptr) drop.files.emplace_back(paths[i]);
            if (!drop.files.empty())
            {
                std::cerr << "[Asset Browser] GLFW ha rebut " << drop.files.size()
                          << " fitxer(s) extern(s).\n";
                g_externalFileDrops.push_back(std::move(drop));
            }
        }
        if (g_previousDropCallback != nullptr)
            g_previousDropCallback(glfwWindow, count, paths);
    }

    struct ModelEditorState
    {
        std::array<char, 256> modelPath{};
        std::array<char, 256> texturePath{};
    };

    std::unordered_map<Model*, ModelEditorState> g_modelEditorStates;
    std::unordered_map<UIComponent*, std::array<char, 512>> g_uiEditorPaths;

    // Mides preferides dels panells (es conserven durant la sessió).
    struct EditorPanelSizes
    {
        float hierarchy = 275.0f;
        float inspector = 340.0f;
        float assets = 265.0f;
    };

    struct EditorPanelLayout
    {
        float width, height;
        float verticalGrip, horizontalGrip;
        float hierarchy, viewport, inspector, upper, assets;
        float minHierarchy, minViewport, minInspector, minUpper, minAssets;
    };

    EditorPanelLayout CalculateEditorLayout(const ImVec2& available,
                                            const EditorPanelSizes& preferred)
    {
        EditorPanelLayout l{};
        // ImGui necessita una mida positiva fins i tot en finestres molt petites.
        l.width = std::max(available.x, 16.0f);
        l.height = std::max(available.y, 12.0f);
        l.verticalGrip = std::min(8.0f, (l.width - 12.0f) * 0.5f);
        l.horizontalGrip = std::min(8.0f, l.height - 8.0f);
        const float usableWidth = l.width - 2.0f * l.verticalGrip;
        const float usableHeight = l.height - l.horizontalGrip;

        // Si es redueix molt la finestra, reduïm també els mínims dels panells.
        const float widthScale = std::min(1.0f, (usableWidth - 12.0f) / 528.0f);
        l.minHierarchy = 4.0f + 156.0f * widthScale;
        l.minViewport = 4.0f + 196.0f * widthScale;
        l.minInspector = 4.0f + 176.0f * widthScale;
        const float heightScale = std::min(1.0f, (usableHeight - 8.0f) / 252.0f);
        l.minUpper = 4.0f + 136.0f * heightScale;
        l.minAssets = 4.0f + 116.0f * heightScale;

        l.hierarchy = std::clamp(preferred.hierarchy, l.minHierarchy,
            std::max(l.minHierarchy, usableWidth - l.minViewport - l.minInspector));
        l.inspector = std::clamp(preferred.inspector, l.minInspector,
            std::max(l.minInspector, usableWidth - l.hierarchy - l.minViewport));
        l.viewport = usableWidth - l.hierarchy - l.inspector;
        l.assets = std::clamp(preferred.assets, l.minAssets,
            std::max(l.minAssets, usableHeight - l.minUpper));
        l.upper = usableHeight - l.assets;
        return l;
    }

    struct EditorSplitterInput
    {
        float delta = 0.0f;
        bool hovered = false;
        bool active = false;
    };

    // Només API pública d'ImGui: no requereix docking ni imgui_internal.h.
    EditorSplitterInput HandleEditorSplitter(const char* id, const ImVec2& pos,
                                             const ImVec2& size, bool vertical)
    {
        ImGui::SetCursorScreenPos(pos);
        ImGui::InvisibleButton(id, size);
        EditorSplitterInput result;
        result.hovered = ImGui::IsItemHovered();
        result.active = ImGui::IsItemActive();
        if (result.hovered || result.active)
            ImGui::SetMouseCursor(vertical ? ImGuiMouseCursor_ResizeEW
                                           : ImGuiMouseCursor_ResizeNS);
        // No apliquem el moviment anterior al clic quan s'inicia l'arrossegament.
        if (result.active && !ImGui::IsItemActivated())
            result.delta = vertical ? ImGui::GetIO().MouseDelta.x
                                    : ImGui::GetIO().MouseDelta.y;
        return result;
    }

    void DrawEditorSplitter(const ImVec2& pos, const ImVec2& size,
                            bool vertical, const EditorSplitterInput& input)
    {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImU32 color = ImGui::GetColorU32(input.active ? ImGuiCol_ResizeGripActive :
            input.hovered ? ImGuiCol_ResizeGripHovered : ImGuiCol_Separator);
        if (input.active || input.hovered)
            draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), color, 3.0f);
        else if (vertical)
            draw->AddLine(ImVec2(pos.x + size.x * 0.5f, pos.y),
                          ImVec2(pos.x + size.x * 0.5f, pos.y + size.y), color, 1.0f);
        else
            draw->AddLine(ImVec2(pos.x, pos.y + size.y * 0.5f),
                          ImVec2(pos.x + size.x, pos.y + size.y * 0.5f), color, 1.0f);
    }

    // Tema negre neutre: el color es reserva per als estats i tipus d'asset.
    void ApplyEditorStyle()
    {
        ImGuiStyle& st = ImGui::GetStyle();
        st.WindowPadding = ImVec2(13, 12);
        st.FramePadding = ImVec2(10, 7);
        st.ItemSpacing = ImVec2(9, 8);
        st.ItemInnerSpacing = ImVec2(8, 5);
        st.WindowRounding = 5.0f;
        st.ChildRounding = 4.0f;
        st.FrameRounding = 4.0f;
        st.PopupRounding = 5.0f;
        st.ScrollbarRounding = 5.0f;
        st.GrabRounding = 4.0f;
        st.WindowBorderSize = 0.0f;
        st.ChildBorderSize = 1.0f;
        st.FrameBorderSize = 0.0f;
        st.ScrollbarSize = 11.0f;
        ImVec4* c = st.Colors;

        // Neutralitza també les pestanyes i la resta de colors de la versió
        // d'ImGui instal·lada, sense dependre d'enums específics de versió.
        for (int i = 0; i < ImGuiCol_COUNT; ++i)
        {
            const float gray = c[i].x * .2126f + c[i].y * .7152f + c[i].z * .0722f;
            c[i].x = c[i].y = c[i].z = gray;
        }

        c[ImGuiCol_Text]                  = ImVec4(.94f,.94f,.94f,1);
        c[ImGuiCol_TextDisabled]          = ImVec4(.52f,.52f,.52f,1);
        c[ImGuiCol_WindowBg]              = ImVec4(.025f,.025f,.025f,1);
        c[ImGuiCol_ChildBg]               = ImVec4(.055f,.055f,.055f,1);
        c[ImGuiCol_PopupBg]               = ImVec4(.085f,.085f,.085f,1);
        c[ImGuiCol_Border]                = ImVec4(.20f,.20f,.20f,1);
        c[ImGuiCol_BorderShadow]          = ImVec4(0,0,0,0);
        c[ImGuiCol_FrameBg]               = ImVec4(.12f,.12f,.12f,1);
        c[ImGuiCol_FrameBgHovered]        = ImVec4(.19f,.19f,.19f,1);
        c[ImGuiCol_FrameBgActive]         = ImVec4(.25f,.25f,.25f,1);
        c[ImGuiCol_TitleBg]               = ImVec4(.045f,.045f,.045f,1);
        c[ImGuiCol_TitleBgActive]         = ImVec4(.10f,.10f,.10f,1);
        c[ImGuiCol_TitleBgCollapsed]      = ImVec4(.045f,.045f,.045f,1);
        c[ImGuiCol_MenuBarBg]             = ImVec4(.075f,.075f,.075f,1);
        c[ImGuiCol_Button]                = ImVec4(.15f,.15f,.15f,1);
        c[ImGuiCol_ButtonHovered]         = ImVec4(.24f,.24f,.24f,1);
        c[ImGuiCol_ButtonActive]          = ImVec4(.34f,.34f,.34f,1);
        c[ImGuiCol_Header]                = ImVec4(.15f,.15f,.15f,1);
        c[ImGuiCol_HeaderHovered]         = ImVec4(.23f,.23f,.23f,1);
        c[ImGuiCol_HeaderActive]          = ImVec4(.31f,.31f,.31f,1);
        c[ImGuiCol_Separator]             = ImVec4(.23f,.23f,.23f,1);
        c[ImGuiCol_SeparatorHovered]      = ImVec4(.55f,.55f,.55f,1);
        c[ImGuiCol_SeparatorActive]       = ImVec4(.80f,.80f,.80f,1);
        c[ImGuiCol_CheckMark]             = ImVec4(.90f,.90f,.90f,1);
        c[ImGuiCol_SliderGrab]            = ImVec4(.53f,.53f,.53f,1);
        c[ImGuiCol_SliderGrabActive]      = ImVec4(.80f,.80f,.80f,1);
        c[ImGuiCol_ResizeGrip]            = ImVec4(.45f,.45f,.45f,.3f);
        c[ImGuiCol_ResizeGripHovered]     = ImVec4(.60f,.60f,.60f,.8f);
        c[ImGuiCol_ResizeGripActive]      = ImVec4(.85f,.85f,.85f,1);
        c[ImGuiCol_ScrollbarBg]           = ImVec4(.045f,.045f,.045f,1);
        c[ImGuiCol_ScrollbarGrab]         = ImVec4(.25f,.25f,.25f,1);
        c[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(.37f,.37f,.37f,1);
        c[ImGuiCol_ScrollbarGrabActive]   = ImVec4(.50f,.50f,.50f,1);
    }

    enum class PlaybackIcon { Play, Pause, Stop };

    // Botó ImGui real amb un pictograma vectorial centrat, sense text visible.
    // Conserva els clics, focus i estats disabled, sense textures ni fitxers PNG.
    bool PlaybackIconButton(const char* id, PlaybackIcon icon, const char* tooltip)
    {
        const float height = ImGui::GetFrameHeight();
        const bool pressed = ImGui::Button(id, ImVec2(height * 1.5f, height));
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        const ImVec2 center((min.x + max.x) * .5f, (min.y + max.y) * .5f);
        const float r = height * .25f;
        // GetColorU32 aplica l'alpha de l'estil, inclòs BeginDisabled().
        const ImU32 color = ImGui::GetColorU32(ImGuiCol_Text);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(min, max, true);

        switch (icon)
        {
            case PlaybackIcon::Play:
                draw->AddTriangleFilled(
                    ImVec2(center.x - r * .70f, center.y - r),
                    ImVec2(center.x - r * .70f, center.y + r),
                    ImVec2(center.x + r, center.y), color);
                break;
            case PlaybackIcon::Pause:
                draw->AddRectFilled(
                    ImVec2(center.x - r * .82f, center.y - r),
                    ImVec2(center.x - r * .24f, center.y + r), color, 1.0f);
                draw->AddRectFilled(
                    ImVec2(center.x + r * .24f, center.y - r),
                    ImVec2(center.x + r * .82f, center.y + r), color, 1.0f);
                break;
            case PlaybackIcon::Stop:
                draw->AddRectFilled(
                    ImVec2(center.x - r * .85f, center.y - r * .85f),
                    ImVec2(center.x + r * .85f, center.y + r * .85f), color, 1.0f);
                break;
        }
        draw->PopClipRect();

        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", tooltip);
        return pressed;
    }

    ImU32 AssetColor(const fs::path& path, bool directory)
    {
        if (directory) return IM_COL32(248,186,90,255);
        std::string ext = path.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
            [](unsigned char c){return static_cast<char>(std::tolower(c));});
        if (ext==".png" || ext==".jpg" || ext==".jpeg" || ext==".bmp" || ext==".dds" || ext==".tga") return IM_COL32(107,208,165,255);
        if (ext==".obj" || ext==".fbx" || ext==".gltf" || ext==".glb" || ext==".dae" || ext==".stl" || ext==".3ds") return IM_COL32(130,170,255,255);
        if (ext==".mp3" || ext==".wav" || ext==".flac") return IM_COL32(239,166,110,255);
        if (ext==".sav") return IM_COL32(189,151,248,255);
        if (ext==".h" || ext==".cpp" || ext==".hpp" || ext==".c") return IM_COL32(113,192,243,255);
        return IM_COL32(174,184,200,255);
    }

    // Vector pictograms rendered by ImDrawList; no image/font dependency.
    void DrawAssetIcon(ImDrawList* d, ImVec2 center, float size,
                       const fs::path& path, bool directory)
    {
        const ImU32 color = AssetColor(path, directory);
        const float h = size * .5f;
        if (directory)
        {
            d->AddRectFilled(ImVec2(center.x-h, center.y-h*.55f),
                ImVec2(center.x+h*.10f, center.y-h*.15f), color, 3);
            d->AddRectFilled(ImVec2(center.x-h, center.y-h*.30f),
                ImVec2(center.x+h, center.y+h*.72f), color, 4);
            d->AddLine(ImVec2(center.x-h*.75f,center.y+h*.02f),
                       ImVec2(center.x+h*.75f,center.y+h*.02f),IM_COL32(98,72,43,100),1.4f);
            return;
        }
        std::string ext = path.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
            [](unsigned char c){return static_cast<char>(std::tolower(c));});
        if (ext==".obj" || ext==".fbx" || ext==".gltf" || ext==".glb" || ext==".dae" || ext==".stl" || ext==".3ds")
        {
            const ImVec2 a(center.x,center.y-h*.90f), b(center.x+h*.77f,center.y-h*.42f),
                c(center.x+h*.77f,center.y+h*.50f), e(center.x,center.y+h*.95f),
                f(center.x-h*.77f,center.y+h*.50f),g(center.x-h*.77f,center.y-h*.42f);
            d->AddLine(a,b,color,2.5f); d->AddLine(b,c,color,2.5f);
            d->AddLine(c,e,color,2.5f); d->AddLine(e,f,color,2.5f);
            d->AddLine(f,g,color,2.5f); d->AddLine(g,a,color,2.5f);
            d->AddLine(g,center,color,2); d->AddLine(b,center,color,2);
            d->AddLine(center,e,color,2);
        }
        else if (ext==".png" || ext==".jpg" || ext==".jpeg" || ext==".bmp" || ext==".dds" || ext==".tga")
        {
            d->AddRect(ImVec2(center.x-h,center.y-h*.72f),ImVec2(center.x+h,center.y+h*.72f),color,3,0,2.4f);
            d->AddCircleFilled(ImVec2(center.x+h*.47f,center.y-h*.35f),h*.15f,color,12);
            d->AddLine(ImVec2(center.x-h*.78f,center.y+h*.48f),ImVec2(center.x-h*.20f,center.y-h*.08f),color,2);
            d->AddLine(ImVec2(center.x-h*.20f,center.y-h*.08f),ImVec2(center.x+h*.10f,center.y+h*.24f),color,2);
            d->AddLine(ImVec2(center.x+h*.10f,center.y+h*.24f),ImVec2(center.x+h*.41f,center.y-h*.02f),color,2);
            d->AddLine(ImVec2(center.x+h*.41f,center.y-h*.02f),ImVec2(center.x+h*.80f,center.y+h*.48f),color,2);
        }
        else if (ext==".mp3" || ext==".wav" || ext==".flac")
        {
            d->AddCircleFilled(ImVec2(center.x-h*.32f,center.y+h*.48f),h*.29f,color,16);
            d->AddLine(ImVec2(center.x-h*.07f,center.y+h*.48f),
                       ImVec2(center.x-h*.07f,center.y-h*.78f),color,3.0f);
            d->AddLine(ImVec2(center.x-h*.07f,center.y-h*.78f),
                       ImVec2(center.x+h*.52f,center.y-h*.46f),color,3.0f);
        }
        else
        {
            d->AddRect(ImVec2(center.x-h*.72f,center.y-h),ImVec2(center.x+h*.72f,center.y+h),color,3,0,2.2f);
            d->AddLine(ImVec2(center.x-h*.43f,center.y-h*.30f),ImVec2(center.x+h*.39f,center.y-h*.30f),color,2);
            d->AddLine(ImVec2(center.x-h*.43f,center.y),ImVec2(center.x+h*.39f,center.y),color,2);
            d->AddLine(ImVec2(center.x-h*.43f,center.y+h*.30f),ImVec2(center.x+h*.15f,center.y+h*.30f),color,2);
        }
    }

    // Copiem la ruta al payload: no depenem de la vida d'una variable temporal.
    constexpr const char* kAssetPathPayload = "ENGINE_ASSET_PATH";

    enum class AssetKind { Model, Texture, RmlUi, Audio };

    bool HasAssetExtension(const fs::path& path, AssetKind kind)
    {
        std::string ext = path.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (kind == AssetKind::Audio)
            return ext == ".mp3" || ext == ".wav" || ext == ".flac";
        if (kind == AssetKind::RmlUi) return ext == ".rml";
        if (kind == AssetKind::Texture)
            return ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
                   ext == ".tga" || ext == ".bmp" || ext == ".dds";
        return ext == ".obj" || ext == ".fbx" || ext == ".gltf" ||
               ext == ".glb" || ext == ".dae" || ext == ".3ds" ||
               ext == ".stl";
    }

    // El payload només conté rutes de fitxers originades a l'Asset Browser.
    bool AcceptAssetPath(std::string& target, AssetKind kind)
    {
        bool changed = false;
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* payload =
                    ImGui::AcceptDragDropPayload(kAssetPathPayload))
            {
                if (payload->Data != nullptr && payload->DataSize > 1 &&
                    payload->DataSize <= 4096)
                {
                    const char* data = static_cast<const char*>(payload->Data);
                    const std::size_t size = static_cast<std::size_t>(payload->DataSize);
                    if (data[size - 1] == '\0')
                    {
                        const fs::path path(std::string(data, size - 1));
                        std::error_code ec;
                        if (HasAssetExtension(path, kind) &&
                            fs::is_regular_file(path, ec) && !ec)
                        {
                            // Desa la ruta relativa a l'interior d'Assets/.
                            // Ex.: Assets/test.obj -> test.obj
                            //      Assets/Models/test.obj -> Models/test.obj
                            std::error_code rootEc;
                            const fs::path assetsRoot = fs::weakly_canonical("./Assets", rootEc);
                            if (!rootEc)
                            {
                                const fs::path relative = path.lexically_normal().lexically_relative(assetsRoot);
                                if (!relative.empty() && relative != "." &&
                                    *relative.begin() != "..")
                                {
                                    target = relative.generic_string();
                                    changed = true;
                                }
                            }
                        }
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }
        return changed;
    }


    ModelEditorState& GetModelEditorState(Model* model)
    {
        return g_modelEditorStates[model];
    }

    void RemoveModelEditorState(Model* model)
    {
        if (model != nullptr)
        {
            g_modelEditorStates.erase(model);
        }
    }

    GameObject* CreateGameObject(
        WorldController* worldController,
        const std::string& baseName,
        const bool addModel)
    {
        if (worldController == nullptr)
        {
            return nullptr;
        }

        auto* gameObject = new GameObject(
            Vector3D(0.0f, 0.0f, 0.0f),
            Vector3D(1.0f, 1.0f, 1.0f), worldController);

        const std::size_t objectNumber =
            worldController->GameObjects.size() + 1;

        gameObject->SetName(
            baseName + " " + std::to_string(objectNumber));

        if (addModel)
        {
            gameObject->AddComponent<Model>();
        }

        worldController->AddGameObject(gameObject);

        return gameObject;
    }

    // Read a JSON string, including escaped quotes and backslashes.
    bool ReadManifestString(const std::string& json, std::size_t& pos, std::string& value)
    {
        if (pos >= json.size() || json[pos++] != '"') return false;
        value.clear();
        while (pos < json.size())
        {
            const char c = json[pos++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c != '\\') { value += c; continue; }
            if (pos >= json.size()) return false;
            const char escape = json[pos++];
            if (escape == '"' || escape == '\\' || escape == '/') value += escape;
            else if (escape == 'n') value += '\n';
            else if (escape == 'r') value += '\r';
            else if (escape == 't') value += '\t';
            else if (escape == 'b') value += '\b';
            else if (escape == 'f') value += '\f';
            else if (escape == 'u')
            {
                if (pos + 4 > json.size()) return false;
                for (int i = 0; i < 4; ++i)
                    if (!std::isxdigit(static_cast<unsigned char>(json[pos + i]))) return false;
                pos += 4;
                value += '?'; // Escaped Unicode isn't expected in component paths.
            }
            else return false;
        }
        return false;
    }

    void SkipManifestWhitespace(const std::string& json, std::size_t& pos)
    {
        while (pos < json.size() &&
               std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    }

    // Advance over a complete JSON value; don't interpret brackets inside strings.
    bool SkipManifestValue(const std::string& json, std::size_t& pos)
    {
        SkipManifestWhitespace(json, pos);
        if (pos >= json.size()) return false;
        if (json[pos] == '"')
        {
            std::string unused;
            return ReadManifestString(json, pos, unused);
        }
        if (json[pos] == '{' || json[pos] == '[')
        {
            std::vector<char> stack;
            while (pos < json.size())
            {
                if (json[pos] == '"')
                {
                    std::string unused;
                    if (!ReadManifestString(json, pos, unused)) return false;
                    continue;
                }
                const char c = json[pos++];
                if (c == '{' || c == '[') stack.push_back(c);
                else if (c == '}' || c == ']')
                {
                    if (stack.empty() || (c == '}' && stack.back() != '{') ||
                        (c == ']' && stack.back() != '[')) return false;
                    stack.pop_back();
                    if (stack.empty()) return true;
                }
            }
            return false;
        }
        const std::size_t start = pos;
        while (pos < json.size() && json[pos] != ',' && json[pos] != '}' &&
               json[pos] != ']' && !std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
        return pos > start;
    }

    // Locate the top-level components array without altering any other JSON fields.
    bool FindManifestComponents(const std::string& json, std::size_t& open,
                                std::size_t& close)
    {
        std::size_t pos = 0;
        SkipManifestWhitespace(json, pos);
        if (pos >= json.size() || json[pos++] != '{') return false;
        while (true)
        {
            SkipManifestWhitespace(json, pos);
            if (pos >= json.size() || json[pos] == '}') return false;
            std::string key;
            if (!ReadManifestString(json, pos, key)) return false;
            SkipManifestWhitespace(json, pos);
            if (pos >= json.size() || json[pos++] != ':') return false;
            SkipManifestWhitespace(json, pos);
            if (key == "components")
            {
                if (pos >= json.size() || json[pos] != '[') return false;
                open = pos;
                if (!SkipManifestValue(json, pos)) return false;
                close = pos - 1;
                return true;
            }
            if (!SkipManifestValue(json, pos)) return false;
            SkipManifestWhitespace(json, pos);
            if (pos >= json.size() || json[pos] != ',') return false;
            ++pos;
        }
    }

    // Inspect only direct fields of a component object.
    bool ComponentReferencesDeletedPath(const std::string& json, std::size_t start,
                                         std::size_t end, const fs::path& manifestDir,
                                         const fs::path& deletedPath, bool deletingDirectory)
    {
        std::size_t pos = start;
        SkipManifestWhitespace(json, pos);
        if (pos >= end || json[pos++] != '{') return false;
        while (pos < end)
        {
            SkipManifestWhitespace(json, pos);
            if (pos >= end || json[pos] == '}') break;
            std::string key, value;
            if (!ReadManifestString(json, pos, key)) break;
            SkipManifestWhitespace(json, pos);
            if (pos >= end || json[pos++] != ':') break;
            SkipManifestWhitespace(json, pos);
            if (key == "header" || key == "source")
            {
                if (!ReadManifestString(json, pos, value)) break;
                const fs::path referenced = (manifestDir / fs::path(value)).lexically_normal();
                if (referenced == deletedPath) return true;
                if (deletingDirectory)
                {
                    const fs::path relative = referenced.lexically_relative(deletedPath);
                    if (!relative.empty() && relative != "." &&
                        *relative.begin() != "..") return true;
                }
            }
            else if (!SkipManifestValue(json, pos)) break;
            SkipManifestWhitespace(json, pos);
            if (pos < end && json[pos] == ',') ++pos;
            else break;
        }
        return false;
    }

    // Produce updated manifest text. A false return means no safe change is possible.
    bool BuildManifestAfterDeletion(const std::string& original, const fs::path& manifestDir,
                                    const fs::path& deletedPath, bool deletingDirectory,
                                    std::string& updated, bool& changed)
    {
        std::size_t open = 0, close = 0;
        if (!FindManifestComponents(original, open, close)) return false;
        std::vector<std::string> kept;
        std::size_t pos = open + 1;
        changed = false;
        while (true)
        {
            SkipManifestWhitespace(original, pos);
            if (pos == close) break;
            if (pos > close) return false;
            const std::size_t start = pos;
            if (!SkipManifestValue(original, pos) || pos > close) return false;
            if (ComponentReferencesDeletedPath(original, start, pos, manifestDir,
                                               deletedPath, deletingDirectory))
                changed = true;
            else
                kept.push_back(original.substr(start, pos - start));
            SkipManifestWhitespace(original, pos);
            if (pos == close) break;
            if (pos >= close || original[pos++] != ',') return false;
        }
        if (!changed) { updated = original; return true; }
        // Preserve all metadata outside components, including its indentation.
        std::string replacement;
        const std::size_t lineStart = original.rfind('\n', open);
        std::string indent;
        if (lineStart != std::string::npos)
        {
            std::size_t j = lineStart + 1;
            while (j < open && (original[j] == ' ' || original[j] == '\t'))
                indent += original[j++];
        }
        for (const std::string& entry : kept)
        {
            replacement += (replacement.empty() ? "\n" : ",\n");
            replacement += indent + "  " + entry;
        }
        if (!kept.empty()) replacement += "\n" + indent;
        updated = original.substr(0, open + 1) + replacement + original.substr(close);
        return true;
    }

    // Crea el fitxer d'una escena nova amb un GameObject inicial vàlid.
    // Conserva intacta l'escena actual mentre SaveWorld serialitza la nova.
    // Això evita generar un .sav amb zero GameObjects quan el carregador
    // del motor encara no gestiona correctament aquest cas.
    bool SaveNewSceneWithDefaultGameObject(WorldController* world, const fs::path& path)
    {
        if (world == nullptr) return false;

        decltype(world->GameObjects) previousObjects;
        previousObjects.swap(world->GameObjects);

        GameObject* initialObject = nullptr;
        bool saved = false;
        try
        {
            initialObject = CreateGameObject(world, "GameObject", false);
            if (initialObject != nullptr)
                saved = world->SaveWorld(path.string());
        }
        catch (const std::exception& e)
        {
            std::cerr << "Error creating new scene: " << e.what() << '\n';
        }
        catch (...)
        {
            std::cerr << "Unknown error creating new scene.\n";
        }

        // Neteja l'escena temporal abans de restaurar l'anterior.
        // L'objecte que es mostra després de crear l'escena és una nova instància.
        for (GameObject* object : world->GameObjects)
        {
            if (object != nullptr)
            {
                object->Destroy();
                delete object;
            }
        }
        world->GameObjects.clear();
        previousObjects.swap(world->GameObjects);
        return saved;
    }

    void DestroyGameObject(
        WorldController* worldController,
        GameObject*& selectedGameObject,
        GameObject* gameObject)
    {
        if (worldController == nullptr || gameObject == nullptr)
        {
            return;
        }

        if (Model *model = gameObject->GetComponent<Model>())
        {
            RemoveModelEditorState(model);
        }

        auto& gameObjects = worldController->GameObjects;
        const auto iterator =
            std::find(gameObjects.begin(), gameObjects.end(), gameObject);

        if (iterator == gameObjects.end())
        {
            return;
        }

        for (GameObject* sceneObject : gameObjects)
        {
            if (sceneObject != nullptr && sceneObject->parent == gameObject)
            {
                sceneObject->parent = nullptr;
            }
        }

        if (selectedGameObject == gameObject)
        {
            selectedGameObject = nullptr;
        }

        (*iterator)->Destroy();
        delete *iterator;
        gameObjects.erase(iterator);
    }
}

ImguiController::ImguiController(
    WindowController* controller,
    FrameBufferController* frameBuffer,
    WorldController* controllerWorld)
    : windowController(controller),
      frameBufferController(frameBuffer),
      gameCameraFramebuffer(nullptr),
      worldController(controllerWorld),
      window(nullptr),
      selectedGameObject(nullptr)
{
}

ImguiController::~ImguiController() = default;

void ImguiController::SetGameCamera(FrameBufferController* framebuffer)
{
    gameCameraFramebuffer = framebuffer;
}

bool ImguiController::Init()
{
    if (windowController == nullptr)
    {
        std::cout << "ImguiController: windowController nullptr\n";
        return false;
    }

    window = windowController->GetWindow();

    if (window == nullptr)
    {
        std::cout << "ImguiController: GLFWwindow nullptr\n";
        return false;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ApplyEditorStyle();

    if (!ImGui_ImplGlfw_InitForOpenGL(window, true))
    {
        std::cout << "ImguiController: ImGui_ImplGlfw_InitForOpenGL failed\n";
        return false;
    }

    if (!ImGui_ImplOpenGL3_Init("#version 330"))
    {
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        std::cout << "ImguiController: ImGui_ImplOpenGL3_Init failed\n";
        return false;
    }

    g_previousDropCallback = glfwSetDropCallback(window, OnExternalFilesDropped);
    if (g_previousDropCallback == OnExternalFilesDropped)
        g_previousDropCallback = nullptr;

    std::cout << "ImguiController: Init OK\n";
    return true;
}

update_status ImguiController::PreUpdate()
{
    if (worldController != nullptr && !worldController->SceneToLoad.empty())
        g_activeScenePath = worldController->SceneToLoad;

    // Actualitza la pestanya Game quan el WorldController canvia de framebuffer.
    FrameBufferController* currentGameFramebuffer =
        worldController != nullptr ? worldController->GetGameFrameBufferController() : nullptr;

    if (gameCameraFramebuffer != currentGameFramebuffer)
        SetGameCamera(currentGameFramebuffer);

    return UPDATE_CONTINUE;
}

update_status ImguiController::PostUpdate()
{
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();

    ImGuiIO& io = ImGui::GetIO();

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(io.DisplaySize);

    const ImGuiWindowFlags editorFlags =
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_MenuBar;

    if (worldController != nullptr && !worldController->SceneToLoad.empty())
        worldController->SceneToLoad = "";

    ImGui::Begin("Game Engine Editor", nullptr, editorFlags);

    if (ImGui::BeginMenuBar())
    {
        const bool canEditSceneFile = worldController != nullptr &&
            worldController->SceneStatus == STOPPED;

        if (ImGui::BeginMenu("File"))
        {
            if (ImGui::MenuItem("Reload Scene", nullptr, false, canEditSceneFile))
            {
                if (worldController != nullptr)
                {
                    if (g_activeScenePath.string() != "")
                    {
                        const fs::path scenePath = g_activeScenePath.string();
                        // Invalida la selecció i la memòria cau abans de substituir
                        // els GameObjects: LoadWorld pot destruir els anteriors.
                        selectedGameObject = nullptr;
                        g_modelEditorStates.clear();
                        try
                        {
                            if (worldController->LoadWorld(scenePath.string()))
                            {
                                g_activeScenePath = fs::absolute(scenePath).lexically_normal();
                                std::cout << "[Scene] Reloaded: " << scenePath << '\n';
                            }
                            else
                            {
                                std::cerr << "Failed to reload scene: " << scenePath << '\n';
                            }
                        }
                        catch (const std::exception& e)
                        {
                            std::cerr << "Error reloading scene: " << e.what() << '\n';
                        }
                    }
                }
            }

            if (ImGui::MenuItem("Save Scene", nullptr, false, canEditSceneFile))
            {
                if (worldController == nullptr || g_activeScenePath.empty())
                {
                    std::cerr << "No active scene to save. Open or create a scene first.\n";
                }
                else if (!worldController->SaveWorld(g_activeScenePath.string()))
                {
                    std::cerr << "Failed to save scene: " << g_activeScenePath << '\n';
                }
            }

            ImGui::Separator();
            ImGui::MenuItem("Exit");
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("GameObject"))
        {
            if (ImGui::MenuItem("Create Empty"))
            {
                selectedGameObject =
                    CreateGameObject(worldController, "GameObject", false);
            }

            if (ImGui::MenuItem("Create Model"))
            {
                selectedGameObject =
                    CreateGameObject(worldController, "Model", true);
            }

            ImGui::EndMenu();
        }

        // El hot reload també utilitza el backup: no el sobreescrivim durant Play.
        ImGui::BeginDisabled(!canEditSceneFile || g_activeScenePath.empty());
        if (ImGui::Button("Reload C++ Code"))
        {
            worldController->SaveWorld(g_activeScenePath.string(), true);
            CurrentSceneName = g_activeScenePath.string();
            PerformRestartWithBackup = true;
        }
        ImGui::EndDisabled();

        if (worldController != nullptr)
        {
            auto& status = worldController->SceneStatus;

            // PLAY: només creem el backup en passar de STOPPED a RUNNING.
            ImGui::BeginDisabled(status == RUNNING ||
                (status == STOPPED && g_activeScenePath.empty()));
            if (PlaybackIconButton("##Play", PlaybackIcon::Play,
                                   status == PAUSED ? "Resume" : "Play"))
            {
                if (status == PAUSED)
                {
                    status = RUNNING;
                }
                else if (status == STOPPED)
                {
                    const fs::path scenePath = g_activeScenePath;
                    try
                    {
                        if (worldController->SaveWorld(scenePath.string(), true))
                        {
                            g_playBackupScenePath = scenePath;
                            status = RUNNING;
                        }
                        else
                            std::cerr << "[Scene] Failed to create play backup: "
                                      << scenePath << '\n';
                    }
                    catch (const std::exception& e)
                    {
                        std::cerr << "[Scene] Error creating play backup: "
                                  << e.what() << '\n';
                    }
                }
            }
            ImGui::EndDisabled();

            // PAUSE: mantenim l'escena actual i el backup original.
            ImGui::BeginDisabled(status != RUNNING);
            if (PlaybackIconButton("##Pause", PlaybackIcon::Pause, "Pause"))
                status = PAUSED;
            ImGui::EndDisabled();

            // STOP: restaurem el mateix backup que es va crear en iniciar Play.
            ImGui::BeginDisabled(status == STOPPED || g_playBackupScenePath.empty());
            if (PlaybackIconButton("##Stop", PlaybackIcon::Stop, "Stop"))
            {
                const fs::path scenePath = g_playBackupScenePath;
                status = PAUSED;

                // LoadWorld pot destruir objectes, components i framebuffers.
                selectedGameObject = nullptr;
                g_modelEditorStates.clear();
                g_uiEditorPaths.clear();
                SetGameCamera(nullptr);

                try
                {
                    if (worldController->LoadWorld(scenePath.string(), true))
                    {
                        g_activeScenePath = scenePath;
                        g_playBackupScenePath.clear();
                        status = STOPPED;
                    }
                    else
                        std::cerr << "[Scene] Failed to restore play backup: "
                                  << scenePath << '\n';
                }
                catch (const std::exception& e)
                {
                    std::cerr << "[Scene] Error restoring play backup: "
                              << e.what() << '\n';
                }

                // Refresquem el framebuffer abans de dibuixar la pestanya Game.
                SetGameCamera(worldController->GetGameFrameBufferController());
            }
            ImGui::EndDisabled();

            switch (status)
            {
                case STOPPED:
                    ImGui::TextDisabled("STOPPED");
                    break;
                case RUNNING:
                    ImGui::TextColored(ImVec4(.40f,.85f,.60f,1), "RUNNING");
                    break;
                case PAUSED:
                    ImGui::TextColored(ImVec4(1,.75f,.30f,1), "PAUSED");
                    break;
            }
        }

        ImGui::EndMenuBar();
    }

    const ImVec2 available = ImGui::GetContentRegionAvail();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    static EditorPanelSizes preferred;
    EditorPanelLayout layout = CalculateEditorLayout(available, preferred);

    // Les tres zones d'arrossegament es processen abans de dibuixar els panells.
    // Així la nova mida s'aplica al mateix frame i no se solapa amb els controls.
    const EditorSplitterInput leftSplitter = HandleEditorSplitter(
        "##HierarchySplitter", ImVec2(origin.x + layout.hierarchy, origin.y),
        ImVec2(layout.verticalGrip, layout.upper), true);
    const EditorSplitterInput rightSplitter = HandleEditorSplitter(
        "##InspectorSplitter", ImVec2(origin.x + layout.hierarchy +
            layout.verticalGrip + layout.viewport, origin.y),
        ImVec2(layout.verticalGrip, layout.upper), true);
    const EditorSplitterInput bottomSplitter = HandleEditorSplitter(
        "##AssetsSplitter", ImVec2(origin.x, origin.y + layout.upper),
        ImVec2(layout.width, layout.horizontalGrip), false);

    // Moure un separador lateral només modifica els dos panells adjacents.
    if (leftSplitter.delta != 0.0f)
    {
        preferred.hierarchy = std::clamp(layout.hierarchy + leftSplitter.delta,
            layout.minHierarchy, std::max(layout.minHierarchy,
                layout.hierarchy + layout.viewport - layout.minViewport));
        preferred.inspector = layout.inspector;
    }
    if (rightSplitter.delta != 0.0f)
    {
        preferred.inspector = std::clamp(layout.inspector - rightSplitter.delta,
            layout.minInspector, std::max(layout.minInspector,
                layout.inspector + layout.viewport - layout.minViewport));
        preferred.hierarchy = layout.hierarchy;
    }
    if (bottomSplitter.delta != 0.0f)
    {
        preferred.assets = std::clamp(layout.assets - bottomSplitter.delta,
            layout.minAssets, std::max(layout.minAssets,
                layout.assets + layout.upper - layout.minUpper));
    }

    layout = CalculateEditorLayout(available, preferred);
    DrawEditorSplitter(ImVec2(origin.x + layout.hierarchy, origin.y),
        ImVec2(layout.verticalGrip, layout.upper), true, leftSplitter);
    DrawEditorSplitter(ImVec2(origin.x + layout.hierarchy + layout.verticalGrip +
        layout.viewport, origin.y), ImVec2(layout.verticalGrip, layout.upper), true, rightSplitter);
    DrawEditorSplitter(ImVec2(origin.x, origin.y + layout.upper),
        ImVec2(layout.width, layout.horizontalGrip), false, bottomSplitter);

    // Scene hierarchy
    ImGui::SetCursorScreenPos(origin);
    ImGui::BeginChild(
        "SceneHierarchy",
        ImVec2(layout.hierarchy, layout.upper),
        true);

    // Mostra sempre el nom del fitxer .sav que tenim obert.
    const std::string activeSceneName = g_activeScenePath.empty()
        ? "Cap escena oberta"
        : g_activeScenePath.filename().string();
    ImGui::TextColored(ImVec4(.87f,.87f,.87f,1), "SCENE HIERARCHY");
    ImGui::TextDisabled("%s", activeSceneName.c_str());
    if (!g_activeScenePath.empty() && ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", g_activeScenePath.string().c_str());
    ImGui::Separator();

    if (worldController == nullptr)
    {
        ImGui::TextDisabled("WorldController no disponible.");
    }
    else
    {
        auto& gameObjects = worldController->GameObjects;

        ImGui::Text("GameObjects: %zu", gameObjects.size());
        ImGui::Separator();

        // Petició de reparentatge diferida fins que s'hagi acabat
        // de dibuixar la jerarquia del frame actual.
        GameObject* objectToReparent = nullptr;
        GameObject* newParent = nullptr;
        bool reparentRequested = false;

        const bool sceneOpen =
            ImGui::TreeNodeEx("Scene", ImGuiTreeNodeFlags_DefaultOpen);

        // Drop sobre Scene = convertir l'objecte en root.
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* payload =
                    ImGui::AcceptDragDropPayload("GAMEOBJECT_HIERARCHY"))
            {
                if (payload->DataSize == sizeof(GameObject*))
                {
                    GameObject* draggedObject =
                        *static_cast<GameObject* const*>(payload->Data);

                    if (draggedObject != nullptr)
                    {
                        objectToReparent = draggedObject;
                        newParent = nullptr;
                        reparentRequested = true;
                    }
                }
            }

            ImGui::EndDragDropTarget();
        }

        if (sceneOpen)
        {
            GameObject* gameObjectToDelete = nullptr;

            auto& sceneObjects = gameObjects;

            auto existsInScene = [&](GameObject* object) -> bool
            {
                return object != nullptr &&
                       std::find(
                           sceneObjects.begin(),
                           sceneObjects.end(),
                           object) != sceneObjects.end();
            };

            std::unordered_map<GameObject*, std::vector<GameObject*>> children;
            std::vector<GameObject*> roots;

            for (GameObject* gameObject : sceneObjects)
            {
                if (gameObject == nullptr)
                {
                    continue;
                }

                if (gameObject->parent != nullptr &&
                    gameObject->parent != gameObject &&
                    existsInScene(gameObject->parent))
                {
                    children[gameObject->parent].push_back(gameObject);
                }
                else
                {
                    roots.push_back(gameObject);
                }
            }

            std::unordered_set<GameObject*> drawnObjects;

            auto drawGameObject =
                [&](auto&& self, GameObject* gameObject) -> void
                {
                    if (gameObject == nullptr)
                    {
                        return;
                    }

                    if (!drawnObjects.insert(gameObject).second)
                    {
                        return;
                    }

                    const auto childrenIt = children.find(gameObject);
                    const bool hasChildren =
                        childrenIt != children.end() &&
                        !childrenIt->second.empty();

                    std::string visibleName = gameObject->GetName();

                    if (visibleName.empty())
                    {
                        visibleName = "GameObject";
                    }

                    ImGui::PushID(gameObject);

                    ImGuiTreeNodeFlags flags =
                        ImGuiTreeNodeFlags_OpenOnArrow |
                        ImGuiTreeNodeFlags_OpenOnDoubleClick |
                        ImGuiTreeNodeFlags_SpanAvailWidth;

                    if (selectedGameObject == gameObject)
                    {
                        flags |= ImGuiTreeNodeFlags_Selected;
                    }

                    if (hasChildren)
                    {
                        flags |= ImGuiTreeNodeFlags_DefaultOpen;
                    }
                    else
                    {
                        flags |= ImGuiTreeNodeFlags_Leaf |
                                 ImGuiTreeNodeFlags_NoTreePushOnOpen;
                    }

                    const bool nodeOpen = ImGui::TreeNodeEx(
                        "##GameObjectHierarchyNode",
                        flags,
                        "%s",
                        visibleName.c_str());

                    // Drag source: permet arrossegar aquest GameObject.
                    if (ImGui::BeginDragDropSource())
                    {
                        GameObject* draggedObject = gameObject;

                        ImGui::SetDragDropPayload(
                            "GAMEOBJECT_HIERARCHY",
                            &draggedObject,
                            sizeof(GameObject*));

                        ImGui::Text(
                            "Move %s",
                            visibleName.c_str());

                        ImGui::EndDragDropSource();
                    }

                    if (ImGui::BeginDragDropTarget())
                    {
                        if (const ImGuiPayload* payload =
                                ImGui::AcceptDragDropPayload(
                                    "GAMEOBJECT_HIERARCHY"))
                        {
                            if (payload->DataSize == sizeof(GameObject*))
                            {
                                GameObject* draggedObject =
                                    *static_cast<GameObject* const*>(
                                        payload->Data);

                                if (draggedObject != nullptr &&
                                    draggedObject != gameObject)
                                {
                                    bool createsCycle = false;
                                    GameObject* ancestor = gameObject;

                                    while (ancestor != nullptr)
                                    {
                                        if (ancestor == draggedObject)
                                        {
                                            createsCycle = true;
                                            break;
                                        }

                                        ancestor = ancestor->parent;
                                    }

                                    if (!createsCycle)
                                    {
                                        objectToReparent = draggedObject;
                                        newParent = gameObject;
                                        reparentRequested = true;
                                    }
                                }
                            }
                        }

                        ImGui::EndDragDropTarget();
                    }

                    if (ImGui::IsItemClicked() &&
                        !ImGui::IsItemToggledOpen())
                    {
                        selectedGameObject = gameObject;
                    }

                    if (ImGui::BeginPopupContextItem("GameObjectContextMenu"))
                    {
                        ImGui::Separator();

                        if (ImGui::MenuItem("Delete"))
                        {
                            gameObjectToDelete = gameObject;
                        }

                        ImGui::EndPopup();
                    }

                    if (hasChildren && nodeOpen)
                    {
                        for (GameObject* child : childrenIt->second)
                        {
                            self(self, child);
                        }

                        ImGui::TreePop();
                    }

                    ImGui::PopID();
                };

            // Primer dibuixem totes les arrels.
            for (GameObject* root : roots)
            {
                drawGameObject(drawGameObject, root);
            }

            // Fallback de seguretat:
            // si hi ha dades de parentatge circulars/corruptes, cap objecte
            // de GameObjects queda completament invisible.
            for (GameObject* gameObject : sceneObjects)
            {
                if (gameObject != nullptr &&
                    drawnObjects.find(gameObject) == drawnObjects.end())
                {
                    drawGameObject(drawGameObject, gameObject);
                }
            }

            if (gameObjectToDelete != nullptr)
            {
                DestroyGameObject(
                    worldController,
                    selectedGameObject,
                    gameObjectToDelete);
            }

            ImGui::TreePop();
        }

        // Apliquem el canvi quan ja no estem recorrent la jerarquia.
        if (reparentRequested && objectToReparent != nullptr)
        {
            objectToReparent->parent = newParent;
            selectedGameObject = objectToReparent;
        }

        if (ImGui::Button("Create Empty", ImVec2(-1.0f, 0.0f)))
        {
            selectedGameObject =
                CreateGameObject(worldController, "GameObject", false);
        }
    }

    ImGui::EndChild();

    // Viewport: dues pestanyes independents, com a Unity.
    ImGui::SetCursorScreenPos(ImVec2(origin.x + layout.hierarchy +
        layout.verticalGrip, origin.y));

    const ImGuiWindowFlags viewportFlags =
        ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::BeginChild(
        "Viewport",
        ImVec2(layout.viewport, layout.upper),
        true,
        viewportFlags);

    // Només es dibuixa la vista activa. Cada pestanya usa el seu framebuffer.
    if (ImGui::BeginTabBar("CameraViewTabs"))
    {
        if (ImGui::BeginTabItem("Scene"))
        {
            ImVec2 viewportSize = ImGui::GetContentRegionAvail();
            viewportSize.x = std::max(viewportSize.x, 1.0f);
            viewportSize.y = std::max(viewportSize.y, 1.0f);

            if (frameBufferController != nullptr)
            {
                const GLuint sceneTexture =
                    frameBufferController->GetColorTexture();

                ImGui::Image(
                    (ImTextureID)(intptr_t)sceneTexture,
                    viewportSize,
                    ImVec2(0, 1),
                    ImVec2(1, 0));
            }
            else
            {
                ImGui::TextDisabled("FrameBufferController d'escena no disponible.");
            }

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Game"))
        {
            ImVec2 viewportSize = ImGui::GetContentRegionAvail();

            viewportSize.x = std::max(viewportSize.x, 1.0f);
            viewportSize.y = std::max(viewportSize.y, 1.0f);

            if (gameCameraFramebuffer != nullptr)
            {
                const GLuint gameTexture =
                    gameCameraFramebuffer->GetColorTexture();

                ImGui::Image(
                    (ImTextureID)(intptr_t)gameTexture,
                    viewportSize,
                    ImVec2(0, 1),
                    ImVec2(1, 0)
                );

                ImVec2 imageMin = ImGui::GetItemRectMin();
                ImVec2 imageMax = ImGui::GetItemRectMax();

                if (worldController != nullptr)
                {
                    auto* gameUI = worldController->GetGameUIController();

                    if (gameUI)
                    {
                        gameUI->SetViewport(
                            imageMin.x,
                            imageMin.y,
                            imageMax.x - imageMin.x,
                            imageMax.y - imageMin.y
                        );

                        gameUI->SetViewportHovered(
                            ImGui::IsItemHovered()
                        );
                    }
                }
            }
            else
            {
                ImGui::TextDisabled("Game camera no assignada.");
            }

            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::EndChild();

    // Inspector
    ImGui::SetCursorScreenPos(ImVec2(origin.x + layout.hierarchy +
        layout.verticalGrip + layout.viewport + layout.verticalGrip, origin.y));
    ImGui::BeginChild("Inspector", ImVec2(layout.inspector, layout.upper), true);

    ImGui::TextColored(ImVec4(.87f,.87f,.87f,1), "INSPECTOR");
    ImGui::Separator();

    if (selectedGameObject == nullptr)
    {
        ImGui::TextDisabled("No hi ha cap GameObject seleccionat.");
    }
    else
    {
        char nameBuffer[128]{};
        const std::string& currentName = selectedGameObject->GetName();

        std::snprintf(
            nameBuffer,
            sizeof(nameBuffer),
            "%s",
            currentName.c_str());

        ImGui::SetNextItemWidth(-1.0f);

        if (ImGui::InputText(
                "##GameObjectName",
                nameBuffer,
                sizeof(nameBuffer),
                ImGuiInputTextFlags_EnterReturnsTrue) ||
            ImGui::IsItemDeactivatedAfterEdit())
        {
            selectedGameObject->SetName(nameBuffer);
        }

        ImGui::Spacing();
        ImGui::Separator();

        if (ImGui::CollapsingHeader(
                "Transform",
                ImGuiTreeNodeFlags_DefaultOpen))
        {
            float position[3] = {
                selectedGameObject->position.x,
                selectedGameObject->position.y,
                selectedGameObject->position.z};

            float rotation[3] = {
                selectedGameObject->rotation.x,
                selectedGameObject->rotation.y,
                selectedGameObject->rotation.z};

            float scale[3] = {
                selectedGameObject->size.x,
                selectedGameObject->size.y,
                selectedGameObject->size.z};

            if (ImGui::DragFloat3("Position", position, 0.1f))
            {
                selectedGameObject->position =
                    Vector3D(position[0], position[1], position[2]);
            }

            if (ImGui::DragFloat3("Rotation", rotation, 0.5f))
            {
                selectedGameObject->rotation =
                    Vector3D(rotation[0], rotation[1], rotation[2]);
            }

            if (ImGui::DragFloat3(
                    "Scale",
                    scale,
                    0.05f,
                    0.001f,
                    1000.0f))
            {
                selectedGameObject->size =
                    Vector3D(scale[0], scale[1], scale[2]);
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextColored(ImVec4(.87f,.87f,.87f,1), "COMPONENTS");
        ImGui::Spacing();

        const auto& components =
            selectedGameObject->GetFullComponentsList();

        if (components.empty())
        {
            ImGui::TextDisabled("Aquest GameObject no té components.");
        }

        ImGuiFieldVisitor visitor;
        Component* componentToDelete = nullptr;

        for (std::size_t i = 0; i < components.size(); ++i)
        {
            Component* component = components[i];

            if (component == nullptr)
            {
                continue;
            }

            ImGui::PushID(component);

            if (ImGui::CollapsingHeader(
            component->GetTypeName(),
            ImGuiTreeNodeFlags_DefaultOpen))
            {
                if (!ComponentRegistry::VisitFields(*component, visitor))
                {
                    ImGui::TextDisabled("Component no registrat");
                }

                // AudioSource: assigna un fitxer des de l'Asset Browser.
                if (auto* audioSource = dynamic_cast<AudioSource*>(component))
                {
                    ImGui::TextUnformatted("Audio file (drag & drop)");

                    const std::string label = audioSource->audioPath.empty()
                        ? "Drop .mp3 / .wav / .flac here###AudioAsset"
                        : fs::path(audioSource->audioPath).filename().string()
                            + "###AudioAsset";

                    ImGui::Button(label.c_str(), ImVec2(-1.0f, 0.0f));
                    AcceptAssetPath(audioSource->audioPath, AssetKind::Audio);

                    if (ImGui::IsItemHovered() && !audioSource->audioPath.empty())
                        ImGui::SetTooltip("%s", audioSource->audioPath.c_str());
                }
            }

            // Paths del component Model: arrossega fitxers des de l'Asset Browser.
            if (Model* modelComponent = dynamic_cast<Model*>(component))
            {
                ModelEditorState& assetState = GetModelEditorState(modelComponent);
                // Evita perdre les modificacions mentre s'edita el text.
                ImGui::TextUnformatted("Model file (drag & drop)");
                if (!ImGui::IsAnyItemActive())
                    std::snprintf(assetState.modelPath.data(), assetState.modelPath.size(),
                                  "%s", modelComponent->FileName.c_str());
                if (ImGui::InputText("##ModelAsset", assetState.modelPath.data(),
                                     assetState.modelPath.size()))
                    modelComponent->FileName = assetState.modelPath.data();
                if (AcceptAssetPath(modelComponent->FileName, AssetKind::Model))
                    std::snprintf(assetState.modelPath.data(), assetState.modelPath.size(),
                                  "%s", modelComponent->FileName.c_str());

                ImGui::TextUnformatted("Texture file (drag & drop)");
                if (!ImGui::IsAnyItemActive())
                    std::snprintf(assetState.texturePath.data(), assetState.texturePath.size(),
                                  "%s", modelComponent->TextureName.c_str());
                if (ImGui::InputText("##TextureAsset", assetState.texturePath.data(),
                                     assetState.texturePath.size()))
                    modelComponent->TextureName = assetState.texturePath.data();
                if (AcceptAssetPath(modelComponent->TextureName, AssetKind::Texture))
                    std::snprintf(assetState.texturePath.data(), assetState.texturePath.size(),
                                  "%s", modelComponent->TextureName.c_str());

                if (ImGui::Button("Load Model"))
                {
                    try
                    {
                        if (modelComponent->FileName.empty())
                        {
                            std::cerr << "Select a 3D model first.\n";
                        }
                        else
                        {
                            if (!modelComponent->TextureName.empty())
                                modelComponent->LoadModel(modelComponent->FileName,
                                                          modelComponent->TextureName);
                            else
                                modelComponent->LoadModel(modelComponent->FileName);
                            modelComponent->CalcNumVerticesTriangles();
                        }

                    }
                    catch (const std::exception& exception)
                    {
                        std::cerr
                            << "Error loading model: "
                            << exception.what()
                            << '\n';
                    }
                }
            }

            // Fitxers .rml: arrossega una UI de l'Asset Browser.
            if (UIComponent* uiComponent = dynamic_cast<UIComponent*>(component))
            {
                auto& uiPathBuffer = g_uiEditorPaths[uiComponent];

                ImGui::TextUnformatted("RmlUi file (drag & drop)");
                if (!ImGui::IsAnyItemActive())
                    std::snprintf(uiPathBuffer.data(), uiPathBuffer.size(),
                                  "%s", uiComponent->uiFilePath.c_str());

                if (ImGui::InputText("##RmlUiAsset", uiPathBuffer.data(), uiPathBuffer.size()))
                    uiComponent->uiFilePath = uiPathBuffer.data();

                if (AcceptAssetPath(uiComponent->uiFilePath, AssetKind::RmlUi))
                    std::snprintf(uiPathBuffer.data(), uiPathBuffer.size(),
                                  "%s", uiComponent->uiFilePath.c_str());
            }

            ImGui::Spacing();

            if (ImGui::Button("Remove Component"))
            {
                componentToDelete = component;
            }

            if (componentToDelete != nullptr)
            {
                if (Model* model = dynamic_cast<Model*>(componentToDelete))
                {
                    RemoveModelEditorState(model);
                }
                if (UIComponent* ui = dynamic_cast<UIComponent*>(componentToDelete))
                {
                    g_uiEditorPaths.erase(ui);
                }

                selectedGameObject->RemoveComponent(componentToDelete);
            }

            ImGui::PopID();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        if (ImGui::Button("Add Component", ImVec2(-1.0f, 0.0f)))
        {
            ImGui::OpenPopup("AddComponentPopup");
        }

        if (ImGui::BeginPopup("AddComponentPopup"))
        {
            const bool alreadyHasModel =
                selectedGameObject->GetComponent<Model>() != nullptr;

            std::vector<std::string> names = ComponentRegistry::GetRegisteredComponents();

            for (std::string comp_name : names)
            {
                if (ImGui::MenuItem(comp_name.c_str()))
                {
                    AddComponent(comp_name, selectedGameObject);
                }
            }

            ImGui::EndPopup();
        }

        ImGui::Spacing();

        if (ImGui::Button(
                "Delete GameObject",
                ImVec2(-1.0f, 0.0f)))
        {
            ImGui::OpenPopup("DeleteGameObjectPopup");
        }

        if (ImGui::BeginPopupModal(
                "DeleteGameObjectPopup",
                nullptr,
                ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::Text(
                "Vols eliminar '%s'?",
                selectedGameObject->GetName().c_str());

            ImGui::Spacing();

            if (ImGui::Button("Delete", ImVec2(120.0f, 0.0f)))
            {
                GameObject* objectToDelete = selectedGameObject;
                DestroyGameObject(
                    worldController,
                    selectedGameObject,
                    objectToDelete);
                ImGui::CloseCurrentPopup();
            }

            ImGui::SameLine();

            if (ImGui::Button("Cancel", ImVec2(120.0f, 0.0f)))
            {
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }
    }

    ImGui::EndChild();

    // Asset browser
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + layout.upper +
        layout.horizontalGrip));
    ImGui::BeginChild(
        "FileBrowser",
        ImVec2(layout.width, layout.assets),
        true);

    ImGui::TextColored(ImVec4(.87f,.87f,.87f,1), "ASSET BROWSER");
    ImGui::SameLine();
    ImGui::TextDisabled("  /  Project files");
    ImGui::Separator();

    static char searchBuffer[128] = "";
    ImGui::SetNextItemWidth(std::max(1.0f, std::min(300.0f, ImGui::GetContentRegionAvail().x)));
    ImGui::InputTextWithHint(
        "##AssetSearch",
        "Search files...",
        searchBuffer,
        IM_ARRAYSIZE(searchBuffer));

    ImGui::Spacing();

    // Els drops externs els lliura GLFW a nivell de finestra.
    // No comprovem glfwGetCursorPos(): durant un drag extern (especialment a
    // Linux/Wayland) pot contenir una posicio antiga i descartar el fitxer.
    // Qualsevol drop rebut a la finestra s'importa al directori obert.
    DrawAssetBrowser();
    g_externalFileDrops.clear();

    ImGui::EndChild();
    ImGui::End();

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    return UPDATE_CONTINUE;
}

Component* ImguiController::AddComponent(const std::string& className, GameObject* gameObject)
{
    if (!gameObject)
        return nullptr;

    Component* component = ComponentRegistry::Create(className, *gameObject);

    if (!component)
        return nullptr;

    if (Model* model = dynamic_cast<Model*>(component))
    {
        ModelEditorState& state = GetModelEditorState(model);
        state.modelPath[0] = '\0';
    }

    return component;
}

void ImguiController::DrawAssetBrowser()
{
    static fs::path rootDir;
    static fs::path currentDir;
    static fs::path selectedEntry;
    static fs::path pendingDelete;

    static char folderName[256] = "";
    static char componentName[256] = "";
    static char sceneName[256] = "";

    static std::string errorMessage;
    static bool initialized = false;

    // Initialize the Assets directory
    if (!initialized)
    {
        std::error_code ec;

        fs::create_directories("./Assets", ec);

        if (!ec)
            rootDir = fs::canonical("./Assets", ec);

        if (ec)
        {
            ImGui::Text("Error: %s", ec.message().c_str());
            return;
        }

        currentDir = rootDir;
        initialized = true;
    }

    ImGui::TextDisabled("Drop files from your desktop to import into this folder.");

    // Importa fitxers externs a la carpeta actual, sense tocar els originals.
    for (const auto& drop : g_externalFileDrops)
    {
        for (const fs::path& source : drop.files)
        {
            std::error_code ec;
            if (fs::is_symlink(source, ec) || ec || !fs::is_regular_file(source, ec) || ec)
            {
                errorMessage = "Només es poden importar fitxers regulars: " + source.string();
                continue;
            }

            const fs::path base = source.filename();
            if (base.empty() || base == "." || base == "..") continue;
            fs::path destination = currentDir / base;
            const fs::path stem = base.stem();
            const fs::path extension = base.extension();
            // Evita sobreescriure fitxers existents; crea nom (1), nom (2), etc.
            for (unsigned int n = 1; fs::exists(destination, ec) && !ec; ++n)
                destination = currentDir / (stem.string() + " (" + std::to_string(n) + ")" + extension.string());
            if (ec || !fs::copy_file(source, destination, fs::copy_options::none, ec) || ec)
            {
                errorMessage = "No s'ha pogut copiar " + source.string() + ": " + ec.message();
                continue;
            }
            selectedEntry = destination;
            std::cerr << "[Asset Browser] Importat: " << destination << '\n';
        }
    }

    // Check whether a path is inside the Assets directory
    auto isInsideAssets = [&](const fs::path& path) -> bool
    {
        std::error_code ec;
        fs::path resolved = fs::weakly_canonical(path, ec);

        if (ec)
            return false;

        auto rootIt = rootDir.begin();
        auto pathIt = resolved.begin();

        for (; rootIt != rootDir.end(); ++rootIt, ++pathIt)
        {
            if (pathIt == resolved.end() || *rootIt != *pathIt)
                return false;
        }

        return true;
    };

    // Validate a C++ class identifier
    auto isValidClassName = [](const std::string& name) -> bool
    {
        if (name.empty())
            return false;

        unsigned char first = static_cast<unsigned char>(name[0]);

        if (!std::isalpha(first) && first != '_')
            return false;

        for (unsigned char c : name)
        {
            if (!std::isalnum(c) && c != '_')
                return false;
        }

        // Reject reserved C++ keywords
        static const std::vector<std::string> keywords = {
            "alignas", "alignof", "and", "and_eq", "asm",
            "auto", "bitand", "bitor", "bool", "break",
            "case", "catch", "char", "char8_t", "char16_t",
            "char32_t", "class", "compl", "concept", "const",
            "consteval", "constexpr", "constinit", "const_cast",
            "continue", "co_await", "co_return", "co_yield",
            "decltype", "default", "delete", "do", "double",
            "dynamic_cast", "else", "enum", "explicit",
            "export", "extern", "false", "float", "for",
            "friend", "goto", "if", "inline", "int", "long",
            "mutable", "namespace", "new", "noexcept", "not",
            "not_eq", "nullptr", "operator", "or", "or_eq",
            "private", "protected", "public", "register",
            "reinterpret_cast", "requires", "return", "short",
            "signed", "sizeof", "static", "static_assert",
            "static_cast", "struct", "switch", "template",
            "this", "thread_local", "throw", "true", "try",
            "typedef", "typeid", "typename", "union",
            "unsigned", "using", "virtual", "void",
            "volatile", "wchar_t", "while", "xor", "xor_eq"
        };

        if (std::find(keywords.begin(), keywords.end(), name)
            != keywords.end())
        {
            return false;
        }

        // Reject identifiers reserved for the implementation
        if (name.find("__") != std::string::npos)
            return false;

        if (name.size() >= 2 &&
            name[0] == '_' &&
            std::isupper(static_cast<unsigned char>(name[1])))
        {
            return false;
        }

        return true;
    };

    // Keep navigation restricted to Assets
    if (!isInsideAssets(currentDir))
        currentDir = rootDir;

    // Navigation toolbar
    if (ImGui::Button("<"))
    {
        if (currentDir != rootDir)
        {
            fs::path parent = currentDir.parent_path();

            if (isInsideAssets(parent))
            {
                currentDir = parent;
                selectedEntry.clear();
            }
        }
    }

    ImGui::SameLine();

    if (ImGui::Button("Assets"))
    {
        currentDir = rootDir;
        selectedEntry.clear();
    }

    ImGui::SameLine();

    fs::path relativePath = currentDir.lexically_relative(rootDir);

    std::string displayPath =
        relativePath.empty() || relativePath == "."
        ? "/"
        : "/ " + relativePath.generic_string();

    ImGui::TextUnformatted(displayPath.c_str());

    // Create folder button
    if (ImGui::Button("+ Folder"))
    {
        folderName[0] = '\0';
        ImGui::OpenPopup("CreateFolder");
    }

    ImGui::SameLine();

    // Canviar d'escena o reiniciar el motor invalidaria el backup de Play.
    const bool canEditSceneFile = worldController != nullptr &&
        worldController->SceneStatus == STOPPED;
    ImGui::BeginDisabled(!canEditSceneFile);

    // Create C++ component button
    if (ImGui::Button("+ Component"))
    {
        componentName[0] = '\0';
        ImGui::OpenPopup("CreateComponent");
    }

    ImGui::SameLine();

    // Create a .sav scene asset in the selected Assets folder.
    if (ImGui::Button("+ Scene"))
    {
        sceneName[0] = '\0';
        ImGui::OpenPopup("CreateScene");
    }
    ImGui::EndDisabled();

    ImGui::Separator();

    // Create scene dialog. SaveWorld writes the engine's actual scene format.
    if (ImGui::BeginPopupModal("CreateScene", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Scene name:");
        ImGui::InputText("##SceneName", sceneName, sizeof(sceneName));
        ImGui::TextWrapped("Folder: %s", currentDir.string().c_str());

        if (ImGui::Button("Create Scene") && canEditSceneFile)
        {
            std::string name = sceneName;
            // Accept either MyScene or MyScene.sav, but no other extension.
            fs::path inputName(name);
            if (inputName.extension() == ".sav")
                name = inputName.stem().string();

            const bool validName =
                !name.empty() && name != "." && name != ".." &&
                name.back() != ' ' && name.back() != '.' &&
                name.find_first_of("/\\:*?\"<>|") == std::string::npos &&
                name.find_first_of("\r\n\t") == std::string::npos;

            if (!validName)
                errorMessage = "Invalid scene name.";
            else if (worldController == nullptr)
                errorMessage = "WorldController is not available.";
            else
            {
                const fs::path scenePath = currentDir / (name + ".sav");
                std::error_code sceneEc;
                if (!isInsideAssets(scenePath))
                    errorMessage = "Scene path is outside Assets.";
                else if (fs::exists(scenePath, sceneEc))
                    errorMessage = "A scene with this name already exists.";
                else if (sceneEc)
                    errorMessage = sceneEc.message();
                else if (!SaveNewSceneWithDefaultGameObject(worldController, scenePath))
                    errorMessage = "Could not create empty scene: " + scenePath.string();
                else
                {
                    // Un cop el nou .sav buit ja existeix, canviem a aquesta
                    // escena. Els GameObjects de l'escena anterior no es copien.
                    while (!worldController->GameObjects.empty())
                    {
                        GameObject* object = worldController->GameObjects.back();
                        if (object != nullptr)
                            DestroyGameObject(worldController, selectedGameObject, object);
                        else
                            worldController->GameObjects.pop_back();
                    }
                    selectedGameObject = nullptr;
                    g_modelEditorStates.clear();
                    // La nova escena comença amb un GameObject sense components.
                    // El fitxer .sav ja conté el mateix objecte de base.
                    selectedGameObject = CreateGameObject(worldController, "GameObject", false);
                    selectedEntry = scenePath;
                    g_activeScenePath = fs::absolute(scenePath).lexically_normal();
                    sceneName[0] = '\0';
                    ImGui::CloseCurrentPopup();
                }
            }
        }

        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            sceneName[0] = '\0';
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // Create folder dialog
    if (ImGui::BeginPopupModal(
        "CreateFolder",
        nullptr,
        ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::Text("Folder Name:");

        ImGui::InputText(
            "##FolderName",
            folderName,
            sizeof(folderName));

        if (ImGui::Button("Create"))
        {
            std::string name = folderName;

            bool validName =
                !name.empty() &&
                name != "." &&
                name != ".." &&
                name.find('/') == std::string::npos &&
                name.find('\\') == std::string::npos;

            if (validName)
            {
                fs::path newPath = currentDir / name;

                if (isInsideAssets(newPath))
                {
                    std::error_code ec;

                    bool created = fs::create_directory(newPath, ec);

                    if (created)
                    {
                        ImGui::CloseCurrentPopup();
                    }
                    else
                    {
                        errorMessage = ec
                            ? ec.message()
                            : "Folder already exists.";
                    }
                }
                else
                {
                    errorMessage = "Path is outside Assets.";
                }
            }
            else
            {
                errorMessage = "Invalid folder name.";
            }
        }

        ImGui::SameLine();

        if (ImGui::Button("Cancel"))
            ImGui::CloseCurrentPopup();

        ImGui::EndPopup();
    }

    // Create component from ExampleComponent.h (in the current Asset Browser folder)
    if (ImGui::BeginPopupModal(
        "CreateComponent", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Component Class Name:");
        ImGui::InputText("##ComponentName", componentName, sizeof(componentName));
        ImGui::TextWrapped("Destination: %s", currentDir.string().c_str());

        if (ImGui::Button("Create Component") && canEditSceneFile)
        {
            const std::string name = componentName;
            if (!isValidClassName(name))
            {
                errorMessage = "Invalid C++ class name.";
            }
            else if (!isInsideAssets(currentDir) ||
                     !fs::is_directory(currentDir))
            {
                errorMessage = "Invalid destination folder.";
            }
            else
            {
                // Locate the real header template. Do not generate a hard-coded class.
                const fs::path projectRoot = rootDir.parent_path();
                const std::vector<fs::path> templateCandidates = {
                    projectRoot / "GraphicsEngine_GL" / "Component" / "ExampleComponent.h",
                    projectRoot / "Component" / "ExampleComponent.h",
                    projectRoot.parent_path() / "GraphicsEngine_GL" / "Component" / "ExampleComponent.h",
                    projectRoot / "ExampleComponent.h",
                    rootDir / "ExampleComponent.h"
                };

                fs::path templateHeader;
                for (const fs::path& candidate : templateCandidates)
                {
                    std::error_code checkEc;
                    if (fs::is_regular_file(candidate, checkEc) && !checkEc)
                    {
                        templateHeader = candidate;
                        break;
                    }
                }

                if (templateHeader.empty())
                {
                    errorMessage = "ExampleComponent.h template not found.";
                }
                else
                {
                    const fs::path headerPath = currentDir / (name + ".h");
                    const fs::path templateCpp =
                        templateHeader.parent_path() / "ExampleComponent.cpp";
                    std::error_code templateEc;
                    const bool hasCppTemplate =
                        fs::is_regular_file(templateCpp, templateEc) && !templateEc;
                    const fs::path sourcePath = currentDir / (name + ".cpp");
                    std::error_code ec;

                    const bool headerExists = fs::exists(headerPath, ec);
                    if (ec)
                        errorMessage = ec.message();
                    else
                    {
                        const bool sourceExists = fs::exists(sourcePath, ec);
                        if (ec)
                            errorMessage = ec.message();
                        else if (headerExists || (hasCppTemplate && sourceExists))
                            errorMessage = "Component files already exist.";
                        else if (!isInsideAssets(headerPath) ||
                                 (hasCppTemplate && !isInsideAssets(sourcePath)))
                            errorMessage = "Destination is outside Assets.";
                        else
                        {
                            // Read the template exactly as stored on disk.
                            auto readFile = [](const fs::path& path,
                                               std::string& content) -> bool
                            {
                                std::ifstream file(path, std::ios::binary);
                                if (!file)
                                    return false;
                                content.assign(
                                    std::istreambuf_iterator<char>(file),
                                    std::istreambuf_iterator<char>());
                                return !file.bad();
                            };

                            auto replaceAll = [](std::string& content,
                                                 const std::string& from,
                                                 const std::string& to)
                            {
                                if (from.empty()) return;
                                std::size_t pos = 0;
                                while ((pos = content.find(from, pos)) !=
                                       std::string::npos)
                                {
                                    content.replace(pos, from.size(), to);
                                    pos += to.size();
                                }
                            };

                            auto uppercase = [](std::string text)
                            {
                                for (char& ch : text)
                                    ch = static_cast<char>(std::toupper(
                                        static_cast<unsigned char>(ch)));
                                return text;
                            };

                            auto adaptClassName = [&](std::string& content)
                            {
                                // Preserve the template's layout, fields,
                                // methods, inheritance and namespaces.
                                replaceAll(content, "EXAMPLE_COMPONENT", uppercase(name));
                                replaceAll(content, "EXAMPLECOMPONENT", uppercase(name));
                                replaceAll(content, "ExampleComponent", name);
                            };

                            // Find Engine.projectFile. Keep existing metadata intact.
                            const std::vector<fs::path> manifestCandidates = {
                                projectRoot / "Engine.projectFile",
                                projectRoot.parent_path() / "Engine.projectFile",
                                projectRoot / "GraphicsEngine_GL" / "Engine.projectFile"
                            };
                            fs::path manifestPath;
                            for (const fs::path& candidate : manifestCandidates)
                            {
                                std::error_code manifestEc;
                                if (fs::is_regular_file(candidate, manifestEc) && !manifestEc)
                                {
                                    manifestPath = fs::canonical(candidate, manifestEc);
                                    if (!manifestEc) break;
                                    manifestPath.clear();
                                }
                            }

                            // Read the project file as plain text. We only edit the
                            // top-level "components" array, preserving the rest verbatim.
                            std::string manifestText;
                            std::size_t componentsClose = std::string::npos;
                            std::size_t componentsOpen = std::string::npos;
                            bool componentsEmpty = false;

                            if (manifestPath.empty())
                            {
                                errorMessage = "Engine.projectFile not found.";
                            }
                            else
                            {
                                std::ifstream input(manifestPath, std::ios::binary);
                                if (!input)
                                {
                                    errorMessage = "Could not open Engine.projectFile.";
                                }
                                else
                                {
                                    manifestText.assign(
                                        std::istreambuf_iterator<char>(input),
                                        std::istreambuf_iterator<char>());
                                    if (input.bad())
                                        errorMessage = "Could not read Engine.projectFile.";
                                }
                            }

                            // Find the JSON array at root level, correctly skipping
                            // quoted strings, escapes and nested objects/arrays.
                            if (errorMessage.empty())
                            {
                                auto skipWhitespace = [&](std::size_t& pos)
                                {
                                    while (pos < manifestText.size() &&
                                           std::isspace(static_cast<unsigned char>(manifestText[pos])))
                                        ++pos;
                                };

                                auto readJsonString = [&](std::size_t& pos, std::string& out) -> bool
                                {
                                    if (pos >= manifestText.size() || manifestText[pos] != '"')
                                        return false;
                                    ++pos;
                                    out.clear();
                                    while (pos < manifestText.size())
                                    {
                                        const char ch = manifestText[pos++];
                                        if (ch == '"') return true;
                                        if (ch == '\\')
                                        {
                                            if (pos >= manifestText.size()) return false;
                                            const char escaped = manifestText[pos++];
                                            if (escaped == '"' || escaped == '\\' || escaped == '/')
                                                out += escaped;
                                            else if (escaped == 'n') out += '\n';
                                            else if (escaped == 'r') out += '\r';
                                            else if (escaped == 't') out += '\t';
                                            else if (escaped == 'b') out += '\b';
                                            else if (escaped == 'f') out += '\f';
                                            else if (escaped == 'u')
                                            {
                                                // Not needed for the ASCII key "components".
                                                if (pos + 4 > manifestText.size()) return false;
                                                for (int i = 0; i < 4; ++i)
                                                    if (!std::isxdigit(static_cast<unsigned char>(manifestText[pos+i])))
                                                        return false;
                                                pos += 4;
                                                out += '?';
                                            }
                                            else return false;
                                        }
                                        else
                                        {
                                            if (static_cast<unsigned char>(ch) < 0x20) return false;
                                            out += ch;
                                        }
                                    }
                                    return false;
                                };

                                auto skipJsonValue = [&](std::size_t& pos) -> bool
                                {
                                    skipWhitespace(pos);
                                    if (pos >= manifestText.size()) return false;
                                    // Find the end of this value (for nested structures,
                                    // track all brackets while ignoring strings).
                                    if (manifestText[pos] == '"')
                                    {
                                        std::string ignored;
                                        return readJsonString(pos, ignored);
                                    }
                                    if (manifestText[pos] == '{' || manifestText[pos] == '[')
                                    {
                                        std::vector<char> stack;
                                        while (pos < manifestText.size())
                                        {
                                            const char ch = manifestText[pos];
                                            if (ch == '"')
                                            {
                                                std::string ignored;
                                                if (!readJsonString(pos, ignored)) return false;
                                                continue;
                                            }
                                            if (ch == '{' || ch == '[')
                                                stack.push_back(ch);
                                            else if (ch == '}' || ch == ']')
                                            {
                                                if (stack.empty()) return false;
                                                if ((ch == '}' && stack.back() != '{') ||
                                                    (ch == ']' && stack.back() != '[')) return false;
                                                stack.pop_back();
                                                ++pos;
                                                if (stack.empty()) return true;
                                                continue;
                                            }
                                            ++pos;
                                        }
                                        return false;
                                    }
                                    while (pos < manifestText.size() &&
                                           manifestText[pos] != ',' && manifestText[pos] != '}' &&
                                           manifestText[pos] != ']' &&
                                           !std::isspace(static_cast<unsigned char>(manifestText[pos])))
                                        ++pos;
                                    return true;
                                };

                                std::size_t pos = 0;
                                skipWhitespace(pos);
                                if (pos >= manifestText.size() || manifestText[pos++] != '{')
                                    errorMessage = "Engine.projectFile must be a JSON object.";
                                else
                                {
                                    bool found = false;
                                    while (errorMessage.empty())
                                    {
                                        skipWhitespace(pos);
                                        if (pos >= manifestText.size() || manifestText[pos] == '}') break;
                                        std::string key;
                                        if (!readJsonString(pos, key))
                                        {
                                            errorMessage = "Invalid key in Engine.projectFile.";
                                            break;
                                        }
                                        skipWhitespace(pos);
                                        if (pos >= manifestText.size() || manifestText[pos++] != ':')
                                        {
                                            errorMessage = "Invalid Engine.projectFile: missing colon.";
                                            break;
                                        }
                                        skipWhitespace(pos);
                                        if (key == "components")
                                        {
                                            found = true;
                                            if (pos >= manifestText.size() || manifestText[pos] != '[')
                                                errorMessage = "The components field must be an array.";
                                            else
                                            {
                                                const std::size_t arrayOpen = pos;
                                                componentsOpen = arrayOpen;
                                                if (!skipJsonValue(pos))
                                                    errorMessage = "Invalid components array.";
                                                else
                                                {
                                                    componentsClose = pos - 1;
                                                    std::size_t first = arrayOpen + 1;
                                                    skipWhitespace(first);
                                                    componentsEmpty = first == componentsClose;
                                                }
                                            }
                                            break;
                                        }
                                        if (!skipJsonValue(pos))
                                        {
                                            errorMessage = "Invalid Engine.projectFile value.";
                                            break;
                                        }
                                        skipWhitespace(pos);
                                        if (pos < manifestText.size() && manifestText[pos] == ',')
                                            ++pos;
                                        else if (pos >= manifestText.size() || manifestText[pos] != '}')
                                            errorMessage = "Invalid Engine.projectFile object.";
                                    }
                                    if (!found && errorMessage.empty())
                                        errorMessage = "Missing components array in Engine.projectFile.";
                                }
                            }

                            if (errorMessage.empty())
                            {
                                // Class names are validated C++ identifiers, so the
                                // name cannot contain JSON quotation/escape characters.
                                const std::regex duplicate(
                                    "\\\"class\\\"[[:space:]]*:[[:space:]]*\\\"" + name + "\\\"");
                                // Search ONLY inside the components array (not elsewhere).
                                if (componentsOpen != std::string::npos &&
                                    std::regex_search(manifestText.substr(componentsOpen, componentsClose - componentsOpen), duplicate))
                                    errorMessage = "Component is already registered in Engine.projectFile.";
                            }

                            std::string headerContent;
                            std::string cppContent;
                            if (!errorMessage.empty())
                            {
                                // Report the manifest validation error.
                            }
                            else if (!readFile(templateHeader, headerContent))
                                errorMessage = "Could not read ExampleComponent.h.";
                            else if (headerContent.find("ExampleComponent") ==
                                     std::string::npos)
                                errorMessage = "Template does not contain ExampleComponent.";
                            else if (hasCppTemplate &&
                                     !readFile(templateCpp, cppContent))
                                errorMessage = "Could not read ExampleComponent.cpp.";
                            else
                            {
                                adaptClassName(headerContent);
                                if (hasCppTemplate)
                                    adaptClassName(cppContent);

                                // Roll back only files created by this operation.
                                auto writeFile = [](const fs::path& path,
                                                    const std::string& content) -> bool
                                {
                                    std::ofstream file(path, std::ios::binary | std::ios::out);
                                    if (!file) return false;
                                    file.write(content.data(),
                                               static_cast<std::streamsize>(content.size()));
                                    file.close();
                                    return static_cast<bool>(file);
                                };

                                // Check was done above; don't overwrite existing files.
                                if (!writeFile(headerPath, headerContent))
                                    errorMessage = "Could not write component header.";
                                else
                                {
                                    if (hasCppTemplate)
                                    {
                                        if (!writeFile(sourcePath, cppContent))
                                            errorMessage = "Could not write component source.";
                                    }
                                }

                                if (errorMessage.empty())
                                {
                                    // Paths in the manifest are relative to its folder.
                                    const fs::path manifestDir = manifestPath.parent_path();
                                    const std::string relativeHeader =
                                        headerPath.lexically_relative(manifestDir).generic_string();
                                    const std::string relativeSource =
                                        sourcePath.lexically_relative(manifestDir).generic_string();

                                    if (relativeHeader.empty() ||
                                        (hasCppTemplate && relativeSource.empty()))
                                    {
                                        errorMessage = "Could not calculate project-relative paths.";
                                    }
                                    else
                                    {
                                        // Append an object to the existing array without a JSON library.
                                        // File names can include spaces and other characters.
                                        // Escape JSON-sensitive characters in string values.
                                        auto jsonEscape = [](const std::string& value)
                                        {
                                            std::string result;
                                            for (unsigned char ch : value)
                                            {
                                                if (ch == '"') result += "\\\"";
                                                else if (ch == '\\') result += "\\\\";
                                                else if (ch == '\n') result += "\\n";
                                                else if (ch == '\r') result += "\\r";
                                                else if (ch == '\t') result += "\\t";
                                                else if (ch < 0x20)
                                                {
                                                    const char* hex = "0123456789abcdef";
                                                    result += "\\u00";
                                                    result += hex[ch >> 4];
                                                    result += hex[ch & 15];
                                                }
                                                else result += static_cast<char>(ch);
                                            }
                                            return result;
                                        };
                                        //json class message
                                        std::string entry =
                                            "{\n      \"class\": \"" + jsonEscape(name) + "\",\n" +
                                            "      \"name\": \"" + jsonEscape(name) + "\",\n" +
                                            "      \"header\": \"" + jsonEscape(relativeHeader) + "\"";
                                        if (hasCppTemplate)
                                            entry += ",\n      \"source\": \"" + jsonEscape(relativeSource) + "\"";
                                        entry += "\n    }";

                                        std::size_t insertAt = componentsClose;
                                        while (insertAt > componentsOpen + 1 &&
                                               std::isspace(static_cast<unsigned char>(manifestText[insertAt - 1])))
                                            --insertAt;
                                        manifestText.insert(insertAt,
                                            (componentsEmpty ? "\n    " : ",\n    ") + entry);

                                        // Write a temporary file before replacing the manifest.
                                        const fs::path tempManifest =
                                            manifestPath.string() + ".tmp";
                                        std::error_code tempEc;
                                        if (fs::exists(tempManifest, tempEc) || tempEc)
                                        {
                                            errorMessage = "Temporary project file already exists or cannot be checked.";
                                        }
                                        else
                                        {
                                            const std::string& jsonText = manifestText;
                                            if (!writeFile(tempManifest, jsonText))
                                            {
                                                errorMessage = "Could not write temporary Engine.projectFile.";
                                                fs::remove(tempManifest, tempEc);
                                            }
                                            else
                                            {
                                                // Use a backup so replacement works on Windows too.
                                                const fs::path backupManifest =
                                                    manifestPath.string() + ".bak";
                                                std::error_code backupEc;
                                                if (fs::exists(backupManifest, backupEc) || backupEc)
                                                {
                                                    errorMessage = "Project backup file already exists or cannot be checked.";
                                                    fs::remove(tempManifest, tempEc);
                                                }
                                                else
                                                {
                                                    fs::rename(manifestPath, backupManifest, backupEc);
                                                    if (backupEc)
                                                    {
                                                        errorMessage = "Could not back up Engine.projectFile: " + backupEc.message();
                                                        fs::remove(tempManifest, tempEc);
                                                    }
                                                    else
                                                    {
                                                        std::error_code renameEc;
                                                        fs::rename(tempManifest, manifestPath, renameEc);
                                                        if (renameEc)
                                                        {
                                                            // Restore the original project file.
                                                            std::error_code restoreEc;
                                                            fs::rename(backupManifest, manifestPath, restoreEc);
                                                            errorMessage = "Could not update Engine.projectFile: " + renameEc.message();
                                                            if (restoreEc)
                                                                errorMessage += " Original file remains at: " + backupManifest.string();
                                                            fs::remove(tempManifest, tempEc);
                                                        }
                                                        else
                                                        {
                                                            std::error_code cleanupEc;
                                                            fs::remove(backupManifest, cleanupEc);
                                                            // A failed backup cleanup does not invalidate the update.
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }

                                if (!errorMessage.empty())
                                {
                                    std::error_code cleanupEc;
                                    fs::remove(headerPath, cleanupEc);
                                    if (hasCppTemplate) fs::remove(sourcePath, cleanupEc);
                                }
                                else
                                {
                                    componentName[0] = '\0';
                                    ImGui::CloseCurrentPopup();
                                    worldController->SaveWorld(g_activeScenePath.string(), true);
                                    CurrentSceneName = g_activeScenePath.string();
                                    PerformRestartWithBackup = true;
                                }
                            }
                        }
                    }
                }
            }
        }

        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            componentName[0] = '\0';
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // Read current directory contents
    std::vector<fs::directory_entry> entries;
    std::error_code ec;

    fs::directory_iterator it(
        currentDir,
        fs::directory_options::skip_permission_denied,
        ec);

    fs::directory_iterator end;

    while (!ec && it != end)
    {
        const auto& entry = *it;

        std::error_code entryEc;

        // Ignore symbolic links
        if (!entry.is_symlink(entryEc) &&
            !entryEc &&
            isInsideAssets(entry.path()))
        {
            entries.push_back(entry);
        }

        it.increment(ec);
    }

    if (ec)
        errorMessage = ec.message();

    // Sort directories first, then files alphabetically
    std::sort(
        entries.begin(),
        entries.end(),
        [](const fs::directory_entry& a,
           const fs::directory_entry& b)
        {
            std::error_code ecA, ecB;

            bool dirA = a.is_directory(ecA);
            bool dirB = b.is_directory(ecB);

            if (dirA != dirB)
                return dirA;

            return a.path().filename().string() <
                   b.path().filename().string();
        });

    // Open code files with the operating system's default application.
    auto openExternalEditor = [&](const fs::path& filePath)
    {
        std::error_code checkEc;
        if (!isInsideAssets(filePath) || !fs::is_regular_file(filePath, checkEc) || checkEc)
        {
            errorMessage = "Invalid file path: " + filePath.string();
            return;
        }
#ifdef _WIN32
        const std::wstring nativePath = filePath.wstring();
        HINSTANCE result = ShellExecuteW(nullptr, L"open", nativePath.c_str(),
                                         nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32)
            errorMessage = "Could not open the default application for: " + filePath.string();
#else
        const std::string nativePath = filePath.string();
        const pid_t child = fork();
        if (child == 0)
        {
#ifdef __APPLE__
            execlp("open", "open", nativePath.c_str(), static_cast<char*>(nullptr));
#else
            execlp("xdg-open", "xdg-open", nativePath.c_str(), static_cast<char*>(nullptr));
#endif
            _exit(127);
        }
        else if (child < 0)
            errorMessage = "Could not launch the default application: " + filePath.string();
#endif
    };

    // Scrollable asset content
    ImGui::BeginChild("AssetContent", ImVec2(0, 0), false);

    constexpr float buttonWidth = 132.0f;
    constexpr float buttonHeight = 102.0f;

    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float availableWidth = ImGui::GetContentRegionAvail().x;
    const int columns = std::max(1, static_cast<int>((availableWidth + spacing) / (buttonWidth + spacing)));
    ImGui::Columns(columns, "AssetColumns", false);

    for (const auto& entry : entries)
    {
        fs::path path = entry.path();
        std::error_code typeEc;
        bool isDirectory = entry.is_directory(typeEc);
        if (typeEc) continue;
        const std::string filename = path.filename().string();
        ImGui::PushID(filename.c_str());
        const bool isSelected = selectedEntry == path;

        // The same ImGui button provides click, context menu and drag source.
        ImGui::PushStyleColor(ImGuiCol_Button, isSelected ?
            ImVec4(.24f,.24f,.24f,1) : ImVec4(.105f,.105f,.105f,1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(.19f,.19f,.19f,1));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 9.0f);
        ImGui::Button("##AssetTile", ImVec2(buttonWidth,buttonHeight));
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);

        const ImVec2 tileMin = ImGui::GetItemRectMin();
        const ImVec2 tileMax = ImGui::GetItemRectMax();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImU32 border = isSelected ? IM_COL32(200,200,200,255) : IM_COL32(48,48,48,255);
        draw->AddRect(tileMin, tileMax, border, 9.0f, 0, isSelected ? 2.0f : 1.0f);
        DrawAssetIcon(draw, ImVec2((tileMin.x+tileMax.x)*.5f, tileMin.y+35.0f), 37.0f, path, isDirectory);
        std::string displayName = filename;
        // Clip long names so they cannot overflow the neighbouring tiles.
        while (displayName.size() > 3 && ImGui::CalcTextSize(displayName.c_str()).x > buttonWidth-14.0f)
            displayName.pop_back();
        if (displayName != filename) displayName += "...";
        const ImVec2 textSize = ImGui::CalcTextSize(displayName.c_str());
        draw->AddText(ImVec2(tileMin.x+(buttonWidth-textSize.x)*.5f,tileMin.y+72.0f),
            IM_COL32(230,230,230,255), displayName.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",path.filename().string().c_str());

        // Drag source: exporta la ruta del fitxer a l'Inspector.
        if (!isDirectory && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
        {
            const std::string assetPath = path.string();
            ImGui::SetDragDropPayload(kAssetPathPayload,
                assetPath.c_str(), assetPath.size() + 1);
            ImGui::TextUnformatted(filename.c_str());
            ImGui::EndDragDropSource();
        }

        // Un clic selecciona l'asset i obre els fitxers compatibles.
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
        {
            selectedEntry = path;
            if (!isDirectory && isInsideAssets(path))
            {
                std::string extension = path.extension().string();
                std::transform(extension.begin(), extension.end(), extension.begin(),
                    [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });

                if (extension == ".cpp" || extension == ".h")
                {
                    openExternalEditor(path);
                }
                else if (extension == ".sav")
                {
                    if (worldController != nullptr && !canEditSceneFile)
                    {
                        errorMessage = "Stop the scene before loading another scene.";
                    }
                    else if (worldController != nullptr)
                    {
                        // Els components de l'escena anterior poden ser destruïts
                        // durant LoadWorld. No conservem punters de l'Inspector.
                        selectedGameObject = nullptr;
                        g_modelEditorStates.clear();
                        try
                        {
                            std::cout << "[Scene] Loading: " << path << '\n';
                            if (worldController->LoadWorld(path.string()))
                            {
                                g_activeScenePath = fs::absolute(path).lexically_normal();
                                std::cout << "[Scene] Loaded: " << path << '\n';
                            }
                            else
                            {
                                errorMessage = "Could not load scene: " + path.string();
                            }
                        }
                        catch (const std::exception& e)
                        {
                            errorMessage = "Error loading scene: " + std::string(e.what());
                            std::cerr << errorMessage << '\n';
                        }
                    }
                    else
                        errorMessage = "WorldController is not available.";
                }
            }
        }

        // Open directories with a double click
        if (isDirectory &&
            ImGui::IsItemHovered() &&
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            if (isInsideAssets(path))
            {
                currentDir = path;
                selectedEntry.clear();
            }
        }

        // Item context menu
        if (ImGui::BeginPopupContextItem("FileContext"))
        {
            if (isDirectory && ImGui::MenuItem("Open"))
            {
                if (isInsideAssets(path))
                {
                    currentDir = path;
                    selectedEntry.clear();
                }
            }

            if (ImGui::MenuItem("Delete", nullptr, false, canEditSceneFile))
            {
                pendingDelete = path;
            }

            ImGui::EndPopup();
        }

        ImGui::PopID();
        ImGui::NextColumn();
    }

    ImGui::Columns(1);
    ImGui::EndChild();

    // Delete confirmation dialog
    if (!pendingDelete.empty() &&
        !ImGui::IsPopupOpen("ConfirmDelete"))
    {
        ImGui::OpenPopup("ConfirmDelete");
    }

    if (ImGui::BeginPopupModal(
        "ConfirmDelete",
        nullptr,
        ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextWrapped(
            "Delete '%s'?",
            pendingDelete.filename().string().c_str());

        // C++ class files are a pair: Class.h and Class.cpp.
        const std::string deleteExtension = pendingDelete.extension().string();
        const bool deletingClassFile =
            deleteExtension == ".h" || deleteExtension == ".cpp";
        fs::path pairedFile = pendingDelete;
        if (deletingClassFile)
            pairedFile.replace_extension(deleteExtension == ".h" ? ".cpp" : ".h");

        if (deletingClassFile)
        {
            ImGui::TextWrapped("Both class files will be deleted:");
            ImGui::BulletText("%s", pendingDelete.filename().string().c_str());
            std::error_code pairEc;
            if (fs::is_regular_file(pairedFile, pairEc) && !pairEc)
                ImGui::BulletText("%s", pairedFile.filename().string().c_str());
            ImGui::TextUnformatted("The component will also be removed from Engine.projectFile.");
        }
        else
        {
            ImGui::TextUnformatted("Deleting a folder also deletes its contents.");
        }

        if (ImGui::Button("Delete") && canEditSceneFile)
        {
            if (!pendingDelete.empty() &&
                pendingDelete != rootDir &&
                isInsideAssets(pendingDelete))
            {
                // Locate the same manifest used by Create Component.
                const fs::path projectRoot = rootDir.parent_path();
                const std::vector<fs::path> manifestCandidates = {
                    projectRoot / "Engine.projectFile",
                    projectRoot.parent_path() / "Engine.projectFile",
                    projectRoot / "GraphicsEngine_GL" / "Engine.projectFile"
                };
                fs::path manifestPath;
                for (const fs::path& candidate : manifestCandidates)
                {
                    std::error_code ec;
                    if (fs::is_regular_file(candidate, ec) && !ec)
                    {
                        manifestPath = candidate;
                        break;
                    }
                }

                std::error_code typeEc;
                const bool deletingDirectory = fs::is_directory(pendingDelete, typeEc);
                // Only delete the matching counterpart inside Assets, never a symlink.
                std::error_code pairEc;
                const bool hasPair = deletingClassFile &&
                    isInsideAssets(pairedFile) &&
                    !fs::is_symlink(pairedFile, pairEc) && !pairEc &&
                    fs::is_regular_file(pairedFile, pairEc) && !pairEc;
                if (typeEc)
                    errorMessage = typeEc.message();
                else if (manifestPath.empty())
                    errorMessage = "Engine.projectFile not found. Nothing was deleted.";
                else
                {
                    std::ifstream input(manifestPath, std::ios::binary);
                    std::string original((std::istreambuf_iterator<char>(input)),
                                         std::istreambuf_iterator<char>());
                    std::string updated;
                    bool changed = false;
                    if (!input.is_open() || input.bad())
                        errorMessage = "Could not read Engine.projectFile.";
                    else if (!BuildManifestAfterDeletion(
                                 original, manifestPath.parent_path(),
                                 pendingDelete.lexically_normal(), deletingDirectory,
                                 updated, changed))
                        errorMessage = "Invalid components array in Engine.projectFile.";
                    else
                    {
                        if (hasPair)
                        {
                            std::string pairUpdated;
                            bool pairChanged = false;
                            if (!BuildManifestAfterDeletion(updated,
                                    manifestPath.parent_path(),
                                    pairedFile.lexically_normal(), false,
                                    pairUpdated, pairChanged))
                                errorMessage = "Invalid components array in Engine.projectFile.";
                            else
                            {
                                updated = std::move(pairUpdated);
                                changed = changed || pairChanged;
                            }
                        }
                        if (errorMessage.empty())
                        {
                        // Save a backup before touching disk, to restore on failure.
                        const fs::path backup = manifestPath.string() + ".delete.bak";
                        const fs::path temp = manifestPath.string() + ".delete.tmp";
                        std::error_code ec;
                        if (changed && (fs::exists(backup, ec) || ec ||
                                        fs::exists(temp, ec) || ec))
                            errorMessage = "A project backup/temp file already exists.";
                        else
                        {
                            bool manifestUpdated = !changed;
                            if (changed)
                            {
                                std::ofstream output(temp, std::ios::binary | std::ios::trunc);
                                output.write(updated.data(), static_cast<std::streamsize>(updated.size()));
                                output.close();
                                if (!output)
                                    errorMessage = "Could not write temporary Engine.projectFile.";
                                else
                                {
                                    fs::rename(manifestPath, backup, ec);
                                    if (!ec)
                                    {
                                        fs::rename(temp, manifestPath, ec);
                                        if (!ec) manifestUpdated = true;
                                        else
                                        {
                                            std::error_code restoreEc;
                                            fs::rename(backup, manifestPath, restoreEc);
                                            if (restoreEc)
                                                errorMessage = "Could not restore Engine.projectFile. Backup: " + backup.string();
                                        }
                                    }
                                    if (!manifestUpdated && errorMessage.empty())
                                        errorMessage = "Could not update Engine.projectFile: " + ec.message();
                                }
                                std::error_code cleanupEc;
                                fs::remove(temp, cleanupEc);
                            }
                            if (manifestUpdated)
                            {
                                // Stage both files before final removal, so a failed
                                // rename can roll back without losing one of the pair.
                                std::vector<fs::path> targets{pendingDelete};
                                if (hasPair) targets.push_back(pairedFile);
                                std::vector<std::pair<fs::path, fs::path>> staged;
                                std::error_code deleteEc;
                                for (const fs::path& target : targets)
                                {
                                    fs::path stagedPath = target;
                                    stagedPath += ".engine_delete_pending";
                                    std::error_code checkEc;
                                    if (fs::exists(stagedPath, checkEc) || checkEc)
                                    {
                                        errorMessage = "Temporary deletion path already exists: " + stagedPath.string();
                                        break;
                                    }
                                    fs::rename(target, stagedPath, deleteEc);
                                    if (deleteEc)
                                    {
                                        errorMessage = "Could not stage deletion: " + deleteEc.message();
                                        break;
                                    }
                                    staged.emplace_back(target, stagedPath);
                                }
                                if (!errorMessage.empty())
                                {
                                    for (auto it = staged.rbegin(); it != staged.rend(); ++it)
                                    {
                                        std::error_code restoreEc;
                                        fs::rename(it->second, it->first, restoreEc);
                                        if (restoreEc)
                                            errorMessage += " Could not restore: " + it->second.string();
                                    }
                                    if (changed)
                                    {
                                        std::error_code restoreEc;
                                        fs::remove(manifestPath, restoreEc);
                                        fs::rename(backup, manifestPath, restoreEc);
                                        if (restoreEc)
                                            errorMessage += " Manifest backup: " + backup.string();
                                    }
                                }
                                else
                                {
                                    if (changed)
                                    {
                                        std::error_code cleanupEc;
                                        fs::remove(backup, cleanupEc);
                                    }
                                    selectedEntry.clear();
                                    worldController->SaveWorld(g_activeScenePath.string(), true);
                                    CurrentSceneName = g_activeScenePath.string();
                                    PerformRestartWithBackup = true;
                                    for (const auto& item : staged)
                                    {
                                        std::error_code cleanupEc;
                                        fs::remove_all(item.second, cleanupEc);
                                        if (cleanupEc)
                                            errorMessage += " Could not remove: " + item.second.string() + " (" + cleanupEc.message() + ")";
                                    }
                                }
                            }
                        }
                        }
                    }
                }
            }
            pendingDelete.clear();
            ImGui::CloseCurrentPopup();

        }

        ImGui::SameLine();

        if (ImGui::Button("Cancel"))
        {
            pendingDelete.clear();
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }

    // Error dialog
    if (!errorMessage.empty())
        ImGui::OpenPopup("AssetError");

    if (ImGui::BeginPopupModal(
        "AssetError",
        nullptr,
        ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextWrapped("%s", errorMessage.c_str());

        if (ImGui::Button("OK"))
        {
            errorMessage.clear();
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }
}

bool ImguiController::CleanUp()
{
    g_modelEditorStates.clear();
    g_uiEditorPaths.clear();
    g_playBackupScenePath.clear();
    g_externalFileDrops.clear();
    if (window != nullptr)
    {
        glfwSetDropCallback(window, g_previousDropCallback);
        g_previousDropCallback = nullptr;
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    window = nullptr;
    selectedGameObject = nullptr;

    std::cout << "ImguiController: CleanUp OK\n";
    return true;
}