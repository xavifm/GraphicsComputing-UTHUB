#include "ImguiController.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cctype>
#include <fstream>
#include <functional>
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

    // Compartit entre PostUpdate() i DrawAssetBrowser(), sense canviar el .h.
    char g_assetSearch[128] = "";

    std::string AssetSearchLower(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(),
            [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return text;
    }

    bool AssetMatchesSearch(const fs::path& path, const std::string& lowerQuery)
    {
        return lowerQuery.empty() ||
            AssetSearchLower(path.filename().string()).find(lowerQuery) != std::string::npos;
    }

    // symlink_status també detecta enllaços trencats: no els sobreescrivim.
    bool AssetPathOccupied(const fs::path& path, std::error_code& ec)
    {
        const auto status = fs::symlink_status(path, ec);
        if (ec == std::errc::no_such_file_or_directory)
        {
            ec.clear();
            return false;
        }
        return !ec && status.type() != fs::file_type::not_found;
    }

    // Asset Browser passes paths relative to Assets, but older serializers may
    // store project-relative, absolute or Windows-style paths instead.
    struct AssetReferenceRename
    {
        fs::path root, oldPath, newPath;
        bool enabled = false;
        bool allowBareFilename = false;
    };

    fs::path NormalizedAssetReference(std::string value)
    {
        for (char& c : value) if (c == '\\') c = '/';
        return fs::path(value).lexically_normal();
    }

    AssetReferenceRename MakeAssetReferenceRename(const fs::path& root,
                                                   const std::string& oldName,
                                                   const std::string& newName)
    {
        AssetReferenceRename rename;
        rename.root = root;
        rename.oldPath = (root / NormalizedAssetReference(oldName)).lexically_normal();
        rename.newPath = (root / NormalizedAssetReference(newName)).lexically_normal();
        const auto inside = [&](const fs::path& path) {
            const auto rel = path.lexically_relative(root);
            return !rel.empty() && rel != "." && *rel.begin() != "..";
        };
        if (!inside(rename.oldPath) || !inside(rename.newPath) ||
            rename.oldPath.parent_path() != rename.newPath.parent_path()) return rename;
        std::error_code ec;
        const bool newExists = fs::is_regular_file(rename.newPath, ec);
        ec.clear();
        if (!newExists && !fs::is_regular_file(rename.oldPath, ec)) return rename;
        rename.enabled = true;
        // A filename without its directory is safe to migrate only when no
        // other asset has either the old or the new filename.
        rename.allowBareFilename = true;
        ec.clear();
        fs::recursive_directory_iterator it(root, ec), end;
        for (; !ec && it != end; it.increment(ec))
        {
            const auto path = it->path();
            if (path == rename.oldPath || path == rename.newPath) continue;
            if (path.filename() != rename.oldPath.filename() &&
                path.filename() != rename.newPath.filename()) continue;
            if (!it->is_directory(ec) || ec)
            { rename.allowBareFilename = false; break; }
        }
        if (ec) rename.allowBareFilename = false;
        return rename;
    }

    bool RewriteAssetReference(const AssetReferenceRename& rename,
                               const std::string& value, std::string& updated)
    {
        if (!rename.enabled || value.empty()) return false;
        const fs::path path = NormalizedAssetReference(value);
        const auto oldFilename = rename.oldPath.filename().string();
        const auto newFilename = rename.newPath.filename().string();
        // Retain original prefix, slash style and relative/absolute spelling.
        const auto sep = value.find_last_of("/\\");
        const auto start = sep == std::string::npos ? 0 : sep + 1;
        if (value.substr(start) != oldFilename) return false;
        bool matches = false;
        if (path.is_absolute()) matches = path == rename.oldPath;
        else
        {
            const auto assetRelative = (rename.root / path).lexically_normal();
            const auto projectRelative = (rename.root.parent_path() / path).lexically_normal();
            if (assetRelative == rename.oldPath || projectRelative == rename.oldPath)
            {
                // Do not change a reference with a different existing resolution.
                const auto other = assetRelative == rename.oldPath ? projectRelative : assetRelative;
                std::error_code ec;
                matches = other == rename.oldPath ||
                    (!fs::exists(other, ec) && !ec);
            }
            else if (path == path.filename() && start == 0)
                matches = rename.allowBareFilename;
        }
        if (!matches) return false;
        updated = value.substr(0, start) + newFilename;
        return true;
    }

    bool IsPortableAssetFilename(const std::string& name)
    {
        if (name.empty() || name == "." || name == ".." ||
            name.back() == '.' || name.back() == ' ' ||
            name.find_first_of("/\\:*?\"<>|") != std::string::npos)
            return false;
        for (unsigned char ch : name)
            if (ch < 32 || ch == 127) return false;
        const auto base = AssetSearchLower(name.substr(0, name.find('.')));
        if (base == "con" || base == "prn" || base == "aux" || base == "nul") return false;
        if (base.size() == 4 && (base.compare(0, 3, "com") == 0 ||
            base.compare(0, 3, "lpt") == 0) && base[3] >= '0' && base[3] <= '9') return false;
        return true;
    }

    // Una còpia és sempre un fitxer independent i mai substitueix un altre asset.
    fs::path CopyAssetFile(const fs::path& source, const fs::path& directory,
                           std::error_code& ec)
    {
        ec.clear();
        const auto base = source.filename();
        const auto stem = base.stem().string();
        const auto ext = base.extension().string();
        for (unsigned int n = 0; n < 100000; ++n)
        {
            const fs::path destination = directory / (n == 0 ? base :
                fs::path(stem + " (" + std::to_string(n) + ")" + ext));
            if (AssetPathOccupied(destination, ec)) continue;
            if (ec) return {};
            if (fs::copy_file(source, destination, fs::copy_options::none, ec))
                return destination;
            if (ec == std::errc::file_exists) { ec.clear(); continue; }
            if (!ec) ec = std::make_error_code(std::errc::io_error);
            return {};
        }
        ec = std::make_error_code(std::errc::file_exists);
        return {};
    }

    // Mides preferides dels panells (es conserven durant la sessió).
    struct EditorPanelSizes
    {
        float hierarchy = 250.0f;
        float inspector = 350.0f;
        float assets = 290.0f;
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

    // Paleta i tipografia de l'editor. Només API pública d'ImGui.
    const ImVec4 kEditorAccent(.38f, .62f, .94f, 1.0f);
    const ImVec4 kEditorMuted(.55f, .60f, .67f, 1.0f);
    const ImVec4 kEditorSuccess(.34f, .80f, .59f, 1.0f);
    const ImVec4 kEditorWarning(.96f, .72f, .36f, 1.0f);

    void ApplyEditorStyle()
    {
        ImGuiStyle& st = ImGui::GetStyle();
        st.WindowPadding = ImVec2(10, 9);
        st.FramePadding = ImVec2(9, 5);
        st.ItemSpacing = ImVec2(7, 6);
        st.ItemInnerSpacing = ImVec2(5, 4);
        st.IndentSpacing = 17.0f;
        st.WindowRounding = 4.0f;
        st.ChildRounding = 5.0f;
        st.FrameRounding = 4.0f;
        st.PopupRounding = 6.0f;
        st.ScrollbarRounding = 5.0f;
        st.GrabRounding = 4.0f;
        st.TabRounding = 4.0f;
        st.WindowBorderSize = 0.0f;
        st.ChildBorderSize = 1.0f;
        st.PopupBorderSize = 1.0f;
        st.FrameBorderSize = 0.0f;
        st.ScrollbarSize = 10.0f;
        st.GrabMinSize = 9.0f;

        ImVec4* c = st.Colors;
        c[ImGuiCol_Text]                  = ImVec4(.88f,.90f,.93f,1);
        c[ImGuiCol_TextDisabled]          = kEditorMuted;
        c[ImGuiCol_WindowBg]              = ImVec4(.080f,.090f,.110f,1);
        c[ImGuiCol_ChildBg]               = ImVec4(.116f,.129f,.151f,1);
        c[ImGuiCol_PopupBg]               = ImVec4(.145f,.160f,.185f,1);
        c[ImGuiCol_Border]                = ImVec4(.205f,.227f,.260f,1);
        c[ImGuiCol_BorderShadow]          = ImVec4(0,0,0,0);
        c[ImGuiCol_FrameBg]               = ImVec4(.080f,.092f,.113f,1);
        c[ImGuiCol_FrameBgHovered]        = ImVec4(.18f,.21f,.26f,1);
        c[ImGuiCol_FrameBgActive]         = ImVec4(.21f,.27f,.36f,1);
        c[ImGuiCol_TitleBg]               = ImVec4(.10f,.12f,.15f,1);
        c[ImGuiCol_TitleBgActive]         = ImVec4(.14f,.16f,.20f,1);
        c[ImGuiCol_TitleBgCollapsed]      = c[ImGuiCol_TitleBg];
        c[ImGuiCol_MenuBarBg]             = ImVec4(.135f,.150f,.175f,1);
        c[ImGuiCol_Button]                = ImVec4(.19f,.22f,.27f,1);
        c[ImGuiCol_ButtonHovered]         = ImVec4(.26f,.31f,.39f,1);
        c[ImGuiCol_ButtonActive]          = ImVec4(.26f,.39f,.58f,1);
        c[ImGuiCol_Header]                = ImVec4(.19f,.23f,.29f,1);
        c[ImGuiCol_HeaderHovered]         = ImVec4(.24f,.32f,.43f,1);
        c[ImGuiCol_HeaderActive]          = ImVec4(.22f,.36f,.56f,1);
        c[ImGuiCol_Separator]             = c[ImGuiCol_Border];
        c[ImGuiCol_SeparatorHovered]      = kEditorAccent;
        c[ImGuiCol_SeparatorActive]       = ImVec4(.53f,.72f,1,1);
        c[ImGuiCol_CheckMark]             = kEditorAccent;
        c[ImGuiCol_SliderGrab]            = ImVec4(.36f,.49f,.67f,1);
        c[ImGuiCol_SliderGrabActive]      = kEditorAccent;
        c[ImGuiCol_ResizeGrip]            = ImVec4(.23f,.30f,.40f,.5f);
        c[ImGuiCol_ResizeGripHovered]     = kEditorAccent;
        c[ImGuiCol_ResizeGripActive]      = kEditorAccent;
        c[ImGuiCol_ScrollbarBg]           = ImVec4(.09f,.10f,.12f,1);
        c[ImGuiCol_ScrollbarGrab]         = ImVec4(.24f,.28f,.33f,1);
        c[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(.34f,.39f,.46f,1);
        c[ImGuiCol_ScrollbarGrabActive]   = ImVec4(.42f,.48f,.57f,1);
        c[ImGuiCol_Tab]                   = ImVec4(.13f,.15f,.18f,1);
        c[ImGuiCol_TabHovered]            = ImVec4(.23f,.32f,.46f,1);
#if IMGUI_VERSION_NUM >= 19090
        c[ImGuiCol_TabSelected]           = ImVec4(.23f,.34f,.49f,1);
        c[ImGuiCol_TabDimmed]             = c[ImGuiCol_Tab];
        c[ImGuiCol_TabDimmedSelected]     = ImVec4(.18f,.24f,.33f,1);
#else
        c[ImGuiCol_TabActive]             = ImVec4(.23f,.34f,.49f,1);
        c[ImGuiCol_TabUnfocused]          = c[ImGuiCol_Tab];
        c[ImGuiCol_TabUnfocusedActive]    = ImVec4(.18f,.24f,.33f,1);
#endif
        c[ImGuiCol_TextSelectedBg]        = ImVec4(.30f,.49f,.77f,.40f);
        c[ImGuiCol_DragDropTarget]        = kEditorAccent;
    }

    // Retalla noms sense deixar una seqüència UTF-8 incompleta.
    std::string EditorEllipsis(std::string text, float width)
    {
        if (width <= 0.0f) return {};
        if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
        if (ImGui::CalcTextSize("...").x > width) return {};
        while (!text.empty())
        {
            std::size_t end = text.size() - 1;
            while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
                --end;
            text.resize(end);
            if (ImGui::CalcTextSize((text + "...").c_str()).x <= width)
                return text + "...";
        }
        return "...";
    }

    void EditorPanelHeader(const char* label)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddRectFilled(
            ImVec2(p.x, p.y + 2.0f), ImVec2(p.x + 3.0f, p.y + h - 2.0f),
            ImGui::GetColorU32(kEditorAccent), 1.0f);
        ImGui::Indent(10.0f);
        ImGui::TextUnformatted(label);
        ImGui::Unindent(10.0f);
        ImGui::Separator();
    }

    bool EditorAccentButton(const char* label, ImVec2 size)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.21f,.36f,.57f,1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(.29f,.46f,.70f,1));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(.17f,.29f,.47f,1));
        const bool pressed = ImGui::Button(label, size);
        ImGui::PopStyleColor(3);
        return pressed;
    }

    bool EditorDangerButton(const char* label, ImVec2 size = ImVec2(0, 0))
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.98f,.70f,.70f,1));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.26f,.15f,.17f,1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(.39f,.20f,.22f,1));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(.49f,.22f,.25f,1));
        const bool pressed = ImGui::Button(label, size);
        ImGui::PopStyleColor(4);
        return pressed;
    }

    // Camps XYZ compactes; en panells molt estrets passen a una columna.
    bool EditorVector3(const char* label, float value[3], float speed,
                       float min = 0.0f, float max = 0.0f)
    {
        ImGui::PushID(label);
        ImGui::TextDisabled("%s", label);
        const float available = ImGui::GetContentRegionAvail().x;
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const bool horizontal = available >= 225.0f;
        const float width = horizontal ? (available - 2.0f * gap) / 3.0f : available;
        const char* formats[] = {"X %.3f", "Y %.3f", "Z %.3f"};
        bool changed = false;
        for (int axis = 0; axis < 3; ++axis)
        {
            if (axis != 0 && horizontal) ImGui::SameLine();
            ImGui::PushID(axis);
            ImGui::SetNextItemWidth(std::max(1.0f, width));
            changed |= ImGui::DragFloat("##Axis", &value[axis], speed, min, max, formats[axis]);
            ImGui::PopID();
        }
        ImGui::PopID();
        return changed;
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

    bool IsGameObjectNameTaken(const WorldController& world,
                               const std::string& name,
                               const GameObject* ignored = nullptr)
    {
        for (GameObject* object : world.GameObjects)
        {
            if (object != nullptr && object != ignored && object->GetName() == name)
                return true;
        }
        return false;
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

        std::size_t objectNumber = worldController->GameObjects.size() + 1;
        std::string candidate;
        do
        {
            candidate = baseName + " " + std::to_string(objectNumber++);
        }
        while (IsGameObjectNameTaken(*worldController, candidate, gameObject));

        gameObject->SetName(candidate);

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

    // Els scripts C++ registrats es reanomenen com a parella, inclosa la classe.
    bool IsPairedScript(const fs::path& path)
    {
        const auto ext = AssetSearchLower(path.extension().string());
        return ext == ".h" || ext == ".cpp";
    }

    bool IsCppAsset(const fs::path& path)
    {
        const auto ext = AssetSearchLower(path.extension().string());
        return IsPairedScript(path) || ext == ".hpp" || ext == ".hh" ||
            ext == ".hxx" || ext == ".c" || ext == ".cc" || ext == ".cxx" ||
            ext == ".inl" || ext == ".ipp";
    }

    bool ReadScriptRenameFile(const fs::path& path, std::string& content)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input) return false;
        content.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        return !input.bad();
    }

    std::string EncodeScriptRenameJson(const std::string& value)
    {
        std::string result = "\"";
        for (unsigned char ch : value)
        {
            if (ch == '\\' || ch == '"') { result += '\\'; result += static_cast<char>(ch); }
            else if (ch < 32)
            {
                const char* hex = "0123456789abcdef";
                result += "\\u00";
                result += hex[ch >> 4]; result += hex[ch & 15];
            }
            else result += static_cast<char>(ch);
        }
        return result + '"';
    }

    struct ScriptManifestPath
    {
        std::size_t begin, end;
        fs::path path;
        fs::path storedPath;
    };
    struct ScriptManifestEntry
    {
        std::vector<ScriptManifestPath> paths;
        std::size_t nameBegin = std::string::npos, nameEnd = std::string::npos;
        std::string name;
        std::size_t classBegin = std::string::npos, classEnd = std::string::npos;
        std::string className;
    };

    // Llegeix els camps directes header, source, name i class; preserva la resta del JSON.
    bool ReadScriptManifestPaths(const std::string& json, const fs::path& manifestDir,
                                 const fs::path& assetsRoot,
                                 std::vector<ScriptManifestEntry>& entries)
    {
        std::size_t open = 0, close = 0;
        if (!FindManifestComponents(json, open, close)) return false;
        std::size_t pos = open + 1;
        SkipManifestWhitespace(json, pos);
        while (pos < close)
        {
            if (json[pos++] != '{') return false;
            ScriptManifestEntry entry;
            SkipManifestWhitespace(json, pos);
            while (pos < close && json[pos] != '}')
            {
                std::string key;
                if (!ReadManifestString(json, pos, key)) return false;
                SkipManifestWhitespace(json, pos);
                if (pos >= close || json[pos++] != ':') return false;
                SkipManifestWhitespace(json, pos);
                if ((key == "header" || key == "source") && pos < close && json[pos] == '"')
                {
                    const std::size_t start = pos;
                    std::string value;
                    if (!ReadManifestString(json, pos, value)) return false;
                    if (!value.empty())
                    {
                        // Primer la base oficial del manifest. Per a manifests antics,
                        // admet rutes relatives al projecte o a Assets si són inequívocament existents.
                        std::replace(value.begin(), value.end(), '\\', '/');
                        const fs::path stored(value);
                        std::error_code ec;
                        auto resolved = fs::weakly_canonical(manifestDir / stored, ec);
                        if (ec) return false;
                        if (!stored.is_absolute() && !AssetPathOccupied(resolved, ec) && !ec)
                        {
                            std::vector<fs::path> alternatives;
                            for (const auto& base : {assetsRoot.parent_path(), assetsRoot})
                            {
                                const auto candidate = fs::weakly_canonical(base / stored, ec);
                                if (ec) return false;
                                if (fs::is_regular_file(candidate, ec) && !ec &&
                                    std::find(alternatives.begin(), alternatives.end(), candidate) == alternatives.end())
                                    alternatives.push_back(candidate);
                                if (ec && ec != std::errc::no_such_file_or_directory) return false;
                                ec.clear();
                            }
                            if (alternatives.size() > 1) return false;
                            if (!alternatives.empty()) resolved = alternatives.front();
                        }
                        if (ec) return false;
                        entry.paths.push_back({start, pos, resolved, stored});
                    }
                }
                else if (key == "name" && pos < close && json[pos] == '"')
                {
                    entry.nameBegin = pos;
                    if (!ReadManifestString(json, pos, entry.name)) return false;
                    entry.nameEnd = pos;
                }
                else if (key == "class" && pos < close && json[pos] == '"')
                {
                    entry.classBegin = pos;
                    if (!ReadManifestString(json, pos, entry.className)) return false;
                    entry.classEnd = pos;
                }
                else if (!SkipManifestValue(json, pos)) return false;
                SkipManifestWhitespace(json, pos);
                if (pos >= close) return false;
                if (json[pos] == '}') break;
                if (json[pos++] != ',') return false;
                SkipManifestWhitespace(json, pos);
            }
            if (pos >= close || json[pos++] != '}') return false;
            entries.push_back(std::move(entry));
            SkipManifestWhitespace(json, pos);
            if (pos == close) break;
            if (pos >= close || json[pos++] != ',') return false;
            SkipManifestWhitespace(json, pos);
            if (pos == close) return false;
        }
        return pos == close;
    }

    using ScriptRenamePaths = std::vector<std::pair<fs::path, fs::path>>;
    struct ScriptRenameEdit
    {
        fs::path original, destination;
        std::string content;
    };

    // Actualitza includes literals que apunten als fitxers moguts. No toca
    // identificadors C++, comentaris generals ni cadenes de serialització.
    std::string RewriteScriptIncludes(const std::string& text, const fs::path& file,
                                      const fs::path& root, const fs::path& manifestDir,
                                      const ScriptRenamePaths& moves)
    {
        static const std::regex includeLine(R"inc(^[\t ]*#[\t ]*include[\t ]*(["<])([^"<>\r\n]+)([">]))inc",
            std::regex_constants::ECMAScript | std::regex_constants::multiline);
        std::string result;
        std::size_t previous = 0;
        for (std::sregex_iterator it(text.begin(), text.end(), includeLine), end; it != end; ++it)
        {
            const auto& match = *it;
            if ((match[1].str() == "\"" && match[3].str() != "\"") ||
                (match[1].str() == "<" && match[3].str() != ">")) continue;
            const fs::path include(match[2].str());
            const std::vector<fs::path> bases = {file.parent_path(), root, manifestDir};
            for (const auto& base : bases)
            {
                const auto resolved = (base / include).lexically_normal();
                auto moved = std::find_if(moves.begin(), moves.end(), [&](const auto& item) { return item.first == resolved; });
                if (moved != moves.end())
                {
                    const auto replacement = include.is_absolute() ? moved->second : moved->second.lexically_relative(base);
                    if (!replacement.empty())
                    {
                        const auto start = static_cast<std::size_t>(match.position(2));
                        result.append(text, previous, start - previous);
                        result += replacement.generic_string();
                        previous = start + static_cast<std::size_t>(match.length(2));
                    }
                    break;
                }
                // No confonguem un include local existent amb un fitxer homònim.
                std::error_code ec;
                if (AssetPathOccupied(resolved, ec) || ec) break;
            }
        }
        result.append(text, previous, std::string::npos);
        return result;
    }

    // Tokenització lleugera: preserva comentaris, literals i identificadors més llargs.
    // No és un refactoring semàntic de Clang; el format dels components és el de la plantilla.
    const std::regex& ScriptClassTokens()
    {
        static const std::regex tokens(
            R"rx(#[\t ]*include[\t ]*<[^>\r\n]+>|//[^\r\n]*|/\*[\s\S]*?\*/|(?:u8|u|U|L)?R"([^\s()\\]{0,16})\([\s\S]*?\)\1"|(?:u8|u|U|L)?"(?:\\[\s\S]|[^"\\\r\n])*"|(?:u8|u|U|L)?'(?:\\[\s\S]|[^'\\\r\n])*'|[A-Za-z_][A-Za-z0-9_]*)rx");
        return tokens;
    }

    bool IsScriptClassIdentifier(const std::string& value)
    {
        static const std::regex identifier("[A-Za-z_][A-Za-z0-9_]*");
        return std::regex_match(value, identifier);
    }

    // Recupera també els noms antics d'un component parcialment reanomenat:
    // class CameraComponenta : public SerializableComponent<CameraComponentd>.
    bool CollectScriptHeaderClasses(const std::string& text, std::unordered_set<std::string>& names)
    {
        std::string code = text;
        for (std::sregex_iterator it(text.begin(), text.end(), ScriptClassTokens()), end; it != end; ++it)
        {
            if (!IsScriptClassIdentifier(it->str()))
                std::fill_n(code.begin() + it->position(), it->length(), ' ');
        }
        static const std::regex declaration(
            R"rx(\b(?:class|struct)\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?:final\s*)?:\s*public\s+(?:[A-Za-z_][A-Za-z0-9_]*::)*SerializableComponent\s*<\s*(?:[A-Za-z_][A-Za-z0-9_]*::)*([A-Za-z_][A-Za-z0-9_]*)\s*>)rx");
        std::size_t count = 0;
        for (std::sregex_iterator it(code.begin(), code.end(), declaration), end; it != end; ++it)
        {
            if (++count > 1) return false; // No confondre dos components diferents.
            names.insert((*it)[1].str());
            names.insert((*it)[2].str());
        }
        return true;
    }

    // GetTypeName és la identitat serialitzada: el seu literal ha de ser el
    // nou nom encara que contingui un nom antic desconegut pel manifest.
    // Emmascarem els comentaris i literals per no confondre'ls amb codi real.
    std::string RewriteScriptTypeName(const std::string& text, const std::string& newName,
                                      std::unordered_set<std::string>* oldTypeNames = nullptr)
    {
        std::string code = text;
        for (std::sregex_iterator it(text.begin(), text.end(), ScriptClassTokens()), end; it != end; ++it)
        {
            const std::string token = it->str();
            if (IsScriptClassIdentifier(token)) continue;
            const auto start = static_cast<std::size_t>(it->position());
            const auto length = static_cast<std::size_t>(it->length());
            std::fill_n(code.begin() + start, length, ' ');
            // Conserva nomes els delimitadors dels literals de cadena ordinaris.
            if (length >= 2 && token.front() == '"' && token.back() == '"')
            {
                code[start] = '"';
                code[start + length - 1] = '"';
            }
        }
        // Admet la definicio de la plantilla al .h i una definicio al .cpp.
        static const std::regex getter(
            R"rx(\bGetTypeName\s*\(\s*(?:void\s*)?\)\s*const\b(?:\s*(?:override|final|noexcept)\b)*\s*\{\s*return\s*(" *")\s*;\s*\})rx");
        std::string result;
        std::size_t previous = 0;
        for (std::sregex_iterator it(code.begin(), code.end(), getter), end; it != end; ++it)
        {
            const auto start = static_cast<std::size_t>(it->position(1));
            result.append(text, previous, start - previous);
            if (oldTypeNames != nullptr)
            {
                std::size_t pos = start;
                std::string oldType;
                if (ReadManifestString(text, pos, oldType) &&
                    IsScriptClassIdentifier(oldType) && oldType != newName)
                    oldTypeNames->insert(oldType);
            }
            result += EncodeScriptRenameJson(newName);
            previous = start + static_cast<std::size_t>(it->length(1));
        }
        result.append(text, previous, std::string::npos);
        return result;
    }

    std::string RewriteScriptClass(const std::string& text,
                                   const std::unordered_set<std::string>& names,
                                   const std::string& newName, bool ownScript)
    {
        std::string result;
        std::size_t previous = 0;
        for (std::sregex_iterator it(text.begin(), text.end(), ScriptClassTokens()), end; it != end; ++it)
        {
            const std::string token = it->str();
            std::string replacement;
            if (names.count(token)) replacement = newName;
            // En els fitxers del component, actualitza també els literals exactes
            // del tipus (GetTypeName), però no frases ni comentaris.
            else if (ownScript && token.size() > 2 && token.front() == '"' && token.back() == '"' &&
                     names.count(token.substr(1, token.size() - 2)))
                replacement = '"' + newName + '"';
            if (replacement.empty() || replacement == token) continue;
            const auto start = static_cast<std::size_t>(it->position());
            result.append(text, previous, start - previous);
            result += replacement;
            previous = start + static_cast<std::size_t>(it->length());
        }
        result.append(text, previous, std::string::npos);
        return result;
    }

    // Prepara l'operació sense tocar el disc. La parella es busca primer al manifest
    // i també al mateix directori (scripts encara no registrats).
    bool PrepareScriptRename(const fs::path& root, const fs::path& oldPath,
                             const std::string& newStem, ScriptRenamePaths& moves,
                             std::vector<ScriptRenameEdit>& edits, std::string& error,
                             std::unordered_set<std::string>& oldSceneClassNames)
    {
        oldSceneClassNames.clear();
        const fs::path projectRoot = root.parent_path();
        struct ManifestDocument
        {
            fs::path path;
            std::string original;
            std::vector<ScriptManifestEntry> entries;
        };
        std::vector<ManifestDocument> manifests;
        // No ens quedem amb el primer manifest: pot ser una còpia del build.
        // Examina les ubicacions del projecte i els seus directoris pares.
        std::vector<fs::path> directories{projectRoot, projectRoot.parent_path(),
                                         projectRoot / "GraphicsEngine_GL"};
        for (auto parent = projectRoot.parent_path(); !parent.empty(); )
        {
            directories.push_back(parent);
            directories.push_back(parent / "GraphicsEngine_GL");
            const auto next = parent.parent_path();
            if (next == parent) break;
            parent = next;
        }
        for (const auto& directory : directories)
        {
            std::error_code ec;
            if (!fs::is_directory(directory, ec)) continue;
            fs::directory_iterator it(directory, ec), end;
            for (; !ec && it != end; it.increment(ec))
            {
                if (AssetSearchLower(it->path().filename().string()) != "engine.projectfile") continue;
                if (!it->is_regular_file(ec) || ec) break;
                const auto candidate = fs::canonical(it->path(), ec);
                if (ec) break;
                if (std::any_of(manifests.begin(), manifests.end(), [&](const auto& m) { return m.path == candidate; })) continue;
                ManifestDocument doc;
                doc.path = candidate;
                if (!ReadScriptRenameFile(candidate, doc.original) ||
                    !ReadScriptManifestPaths(doc.original, candidate.parent_path(), root, doc.entries))
                { error = "Could not read component paths in " + candidate.string(); return false; }
                manifests.push_back(std::move(doc));
            }
            if (ec) { error = "Could not inspect manifest directory: " + directory.string() + ": " + ec.message(); return false; }
        }
        if (manifests.empty()) { error = "Engine.projectFile not found. No scripts renamed."; return false; }
        std::vector<ScriptManifestEntry> entries;
        for (const auto& doc : manifests)
            entries.insert(entries.end(), doc.entries.begin(), doc.entries.end());

        auto add = [&](const fs::path& path) -> bool
        {
            if (std::any_of(moves.begin(), moves.end(), [&](const auto& m) { return m.first == path; })) return true;
            std::error_code ec;
            const auto canonical = fs::canonical(path, ec);
            const auto relative = canonical.lexically_relative(root);
            if (ec || canonical != path || relative.empty() || relative == "." ||
                *relative.begin() == ".." || !IsPairedScript(path) ||
                !fs::is_regular_file(fs::symlink_status(path, ec)) || ec)
            { error = "Invalid or missing script: " + path.string(); return false; }
            const auto destination = path.parent_path() / (newStem + path.extension().string());
            if (path != destination && (AssetPathOccupied(destination, ec) || ec))
            { error = "Script destination exists or cannot be checked: " + destination.string(); return false; }
            if (std::any_of(moves.begin(), moves.end(), [&](const auto& m) { return m.second == destination; }))
            { error = "Two scripts would have the same destination."; return false; }
            moves.emplace_back(path, destination);
            return true;
        };
        if (!add(oldPath)) return false;
        fs::path pair = oldPath;
        pair.replace_extension(AssetSearchLower(oldPath.extension().string()) == ".h" ? ".cpp" : ".h");
        std::error_code ec;
        const bool pairExists = AssetPathOccupied(pair, ec);
        if (ec) { error = ec.message(); return false; }
        // Follow registered pairs, including a header in a different directory.
        for (std::size_t i = 0; i < moves.size(); ++i)
        {
            const fs::path source = moves[i].first;
            for (const auto& entry : entries)
            {
                if (!std::any_of(entry.paths.begin(), entry.paths.end(), [&](const auto& p) { return p.path == source; })) continue;
                for (const auto& p : entry.paths)
                    if (!add(p.path)) return false;
            }
        }
        if (pairExists)
        {
            if (moves.size() > 1 && !std::any_of(moves.begin(), moves.end(), [&](const auto& m) { return m.first == pair; }))
            { error = "Ambiguous script pair: the registered counterpart differs from the local file."; return false; }
            if (!add(pair)) return false;
        }
        // If a local counterpart is registered, validate its pair too.
        for (std::size_t i = 0; i < moves.size(); ++i)
        {
            const fs::path source = moves[i].first;
            for (const auto& entry : entries)
                if (std::any_of(entry.paths.begin(), entry.paths.end(), [&](const auto& p) { return p.path == source; }))
                    for (const auto& p : entry.paths) if (!add(p.path)) return false;
        }
        if (moves.size() > 2 || (moves.size() == 2 &&
            AssetSearchLower(moves[0].first.extension().string()) == AssetSearchLower(moves[1].first.extension().string())))
        { error = "Ambiguous registered C++ pair."; return false; }

        auto matchesEntry = [&](const ScriptManifestEntry& entry)
        {
            return std::any_of(entry.paths.begin(), entry.paths.end(), [&](const auto& p) {
                return std::any_of(moves.begin(), moves.end(), [&](const auto& m) { return p.path == m.first; });
            });
        };
        std::unordered_set<std::string> classNames;
        bool registered = false;
        for (const auto& entry : entries)
        {
            if (!matchesEntry(entry)) continue;
            registered = true;
            if (!IsScriptClassIdentifier(entry.className))
            { error = "Invalid or missing class in Engine.projectFile."; return false; }
            classNames.insert(entry.className);
        }
        if (!registered)
        { error = "No matching component registration in Engine.projectFile."; return false; }
        // Detecta la classe declarada i el paràmetre CRTP, inclosos noms antics
        // que hagin quedat dins d'un .h per un reanomenament anterior incomplet.
        for (const auto& move : moves)
        {
            if (AssetSearchLower(move.first.extension().string()) != ".h") continue;
            std::string header;
            if (!ReadScriptRenameFile(move.first, header))
            { error = "Could not read component header: " + move.first.string(); return false; }
            if (!CollectScriptHeaderClasses(header, classNames))
            { error = "More than one SerializableComponent in header: " + move.first.string(); return false; }
        }
        for (const auto& entry : entries)
        {
            if (!matchesEntry(entry) && (entry.className == newStem || classNames.count(entry.className)))
            { error = "Class name conflicts with another registered component: " + entry.className; return false; }
        }
        // Els noms antics registrats i declarats poden existir en escenes desades.
        oldSceneClassNames = classNames;
        oldSceneClassNames.erase(newStem);
        struct ManifestReplacement { std::size_t begin, end; std::string value; };
        std::vector<fs::path> matchingManifestDirs;
        for (const auto& doc : manifests)
        {
            std::vector<ManifestReplacement> replacements;
            for (const auto& entry : doc.entries)
            {
                if (!matchesEntry(entry)) continue;
                bool renameDisplayName = classNames.count(entry.name) != 0;
                if (entry.className != newStem)
                    replacements.push_back({entry.classBegin, entry.classEnd, newStem});
                for (const auto& p : entry.paths)
                    for (const auto& move : moves)
                        if (p.path == move.first && move.first != move.second)
                        {
                            // Conserva la base de la ruta original (absoluta o relativa).
                            auto replacement = p.storedPath;
                            replacement.replace_filename(move.second.filename());
                            replacements.push_back({p.begin, p.end, replacement.generic_string()});
                            if (entry.name == move.first.stem().string()) renameDisplayName = true;
                        }
                if (renameDisplayName && entry.nameBegin != std::string::npos && entry.name != newStem)
                    replacements.push_back({entry.nameBegin, entry.nameEnd, newStem});
            }
            if (std::any_of(doc.entries.begin(), doc.entries.end(), matchesEntry))
                matchingManifestDirs.push_back(doc.path.parent_path());
            if (replacements.empty()) continue;
            std::sort(replacements.begin(), replacements.end(), [](const auto& a, const auto& b) {
                return a.begin > b.begin;
            });
            std::string updated = doc.original;
            for (const auto& replacement : replacements)
                updated.replace(replacement.begin, replacement.end - replacement.begin,
                                EncodeScriptRenameJson(replacement.value));
            if (updated != doc.original)
            {
                edits.push_back({doc.path, doc.path, std::move(updated)});
            }
        }
        // Mai donem un rename registrat per bo si no hem actualitzat cap manifest.
        if (matchingManifestDirs.empty())
        {
            error = "No matching header/source in Engine.projectFile for " + oldPath.string() +
                    ". No scripts renamed. Check the component registration. Manifests checked:";
            for (const auto& doc : manifests) error += " " + doc.path.string();
            return false;
        }

        // Scan project assets for literal includes to the moved header/source.
        // No symlink traversal; unreadable files abort before any change.
        fs::recursive_directory_iterator it(root, ec), end;
        for (; !ec && it != end; it.increment(ec))
        {
            const auto path = it->path();
            const auto status = it->symlink_status(ec);
            if (ec) break;
            if (!fs::is_regular_file(status) || !IsCppAsset(path)) continue;
            std::string content;
            if (!ReadScriptRenameFile(path, content))
            { error = "Could not read C++ file: " + path.string(); return false; }
            auto revised = content;
            for (const auto& manifestDir : matchingManifestDirs)
                revised = RewriteScriptIncludes(revised, path, root, manifestDir, moves);
            auto move = std::find_if(moves.begin(), moves.end(), [&](const auto& m) { return m.first == path; });
            const auto destination = move == moves.end() ? path : move->second;
            const bool ownScript = move != moves.end();
            // Captura GetTypeName abans de substituir els identificadors antics.
            if (ownScript)
                revised = RewriteScriptTypeName(revised, newStem, &oldSceneClassNames);
            revised = RewriteScriptClass(revised, classNames, newStem, ownScript);
            if (destination != path || revised != content) edits.push_back({path, destination, std::move(revised)});
        }
        if (ec) { error = "Could not scan Assets: " + ec.message(); return false; }
        // Un GetTypeName antic no pot identificar un altre component registrat.
        for (const auto& entry : entries)
        {
            if (!matchesEntry(entry) && oldSceneClassNames.count(entry.className))
            { error = "Old scene type conflicts with another registered component: " + entry.className; return false; }
        }
        for (const auto& move : moves)
            if (move.first != move.second && !std::any_of(edits.begin(), edits.end(), [&](const auto& e) { return e.original == move.first; }))
            { error = "Could not stage script: " + move.first.string(); return false; }
        return true;
    }

    // Les referencies d'escena poden ser relatives a Assets, al projecte o al
    // fitxer que les conte. Conservem el prefix original i nomes canviem el nom.
    bool RewriteScenePath(std::string& value, const fs::path& file,
                          const fs::path& root, const fs::path& oldPath,
                          const fs::path& destination, bool uniqueName,
                          std::string& error)
    {
        std::string normalized = value;
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        const fs::path path(normalized);
        if (path.filename() != oldPath.filename()) return false;
        bool matches = false, other = false;
        const std::array<fs::path, 3> bases = {root, root.parent_path(), file.parent_path()};
        for (const auto& base : bases)
        {
            const auto candidate = (base / path).lexically_normal();
            if (candidate == oldPath) { matches = true; continue; }
            std::error_code ec;
            if (AssetPathOccupied(candidate, ec)) other = true;
            if (ec) { error = "Could not resolve scene reference in " + file.string(); return false; }
        }
        if (!matches && !other && path == path.filename())
        {
            if (uniqueName) matches = true;
            else
            {
                error = "Ambiguous scene name '" + value + "' in " + file.string() +
                    ". Use an explicit scene path before renaming.";
                return false;
            }
        }
        if (!matches) return false;
        if (other)
        {
            error = "Ambiguous scene reference '" + value + "' in " + file.string();
            return false;
        }
        value.replace(value.size() - oldPath.filename().string().size(),
                      oldPath.filename().string().size(), destination.filename().string());
        return true;
    }

    bool IsSceneReferenceTextFile(const fs::path& path)
    {
        const auto ext = AssetSearchLower(path.extension().string());
        return IsCppAsset(path) || ext == ".sav" || ext == ".json" ||
            ext == ".xml" || ext == ".rml" || ext == ".rcss" || ext == ".ini" ||
            ext == ".cfg" || ext == ".conf" || ext == ".txt" || ext == ".yaml" ||
            ext == ".yml" || ext == ".lua" || ext == ".py" || ext == ".js" ||
            ext == ".toml" || ext == ".projectfile";
    }

    bool IsSceneReferenceBinary(const std::string& text)
    {
        return std::any_of(text.begin(), text.end(), [](unsigned char ch) {
            return ch < 32 && ch != '\t' && ch != '\n' && ch != '\r';
        });
    }

    // Cadenes literals completes; mai substitucions globals de subcadenes.
    // El lexer salta comentaris C++ i suporta literals raw. Per als altres
    // formats tambe acceptem valors sense cometes en una linia de text.
    std::string RewriteSceneReferences(const std::string& text, const fs::path& file,
                                       const fs::path& root, const fs::path& oldPath,
                                       const fs::path& destination, bool uniqueName,
                                       std::string& error)
    {
        const bool cpp = IsCppAsset(file);
        static const std::regex cppTokens(R"rx(//[^\r\n]*|/\*[\s\S]*?\*/|R"([^\s()\\]{0,16})\(([\s\S]*?)\)\1"|"((?:\\[^\r\n]|[^"\\\r\n])*)"|'(?:\\[^\r\n]|[^'\\\r\n])*')rx");
        static const std::regex textTokens(R"rx("((?:\\[^\r\n]|[^"\\\r\n])*)"|'([^'\r\n]*)')rx");
        const auto& tokens = cpp ? cppTokens : textTokens;
        std::string result;
        std::size_t previous = 0;
        for (std::sregex_iterator it(text.begin(), text.end(), tokens), end; it != end; ++it)
        {
            const auto& m = *it;
            const int group = cpp ? (m[2].matched ? 2 : 3) : (m[1].matched ? 1 : 2);
            if (!m[group].matched) continue;
            std::string value = m[group].str();
            // Les barres escapades (JSON/C++) es normalitzen nomes per comparar.
            // Conservem exactament el prefix original quan escrivim el nou nom.
            std::string decoded;
            for (std::size_t i = 0; i < value.size(); ++i)
            {
                if (value[i] == '\\' && i + 1 < value.size() &&
                    (value[i+1] == '\\' || value[i+1] == '/')) decoded += value[++i];
                else decoded += value[i];
            }
            if (!RewriteScenePath(decoded, file, root, oldPath, destination, uniqueName, error))
            { if (!error.empty()) return text; continue; }
            const auto oldName = oldPath.filename().string();
            if (value.size() < oldName.size() || value.compare(value.size()-oldName.size(), oldName.size(), oldName) != 0)
            { error = "Unsupported escaped scene name in " + file.string(); return text; }
            value.replace(value.size()-oldName.size(), oldName.size(), destination.filename().string());
            const auto start = static_cast<std::size_t>(m.position(group));
            result.append(text, previous, start - previous);
            result += value;
            previous = start + static_cast<std::size_t>(m.length(group));
        }
        result.append(text, previous, std::string::npos);
        if (cpp) return result;

        // Formats de text simples: una ruta per linia o camp key=value/key: value.
        static const std::regex plain(R"rx(^([\t ]*(?:[A-Za-z_][A-Za-z0-9_.-]*[\t ]*[:=][\t ]*)?)([^\r\n"'{}\[\]<>;,]+?)([\t ]*\r?$))rx",
            std::regex_constants::ECMAScript | std::regex_constants::multiline);
        std::string revised;
        previous = 0;
        for (std::sregex_iterator it(result.begin(), result.end(), plain), end; it != end; ++it)
        {
            const auto& m = *it;
            std::string value = m[2].str();
            if (!RewriteScenePath(value, file, root, oldPath, destination, uniqueName, error))
            { if (!error.empty()) return text; continue; }
            const auto start = static_cast<std::size_t>(m.position(2));
            revised.append(result, previous, start - previous);
            revised += value;
            previous = start + static_cast<std::size_t>(m.length(2));
        }
        revised.append(result, previous, std::string::npos);
        return revised;
    }

    bool PrepareSceneRename(const fs::path& root, const fs::path& oldPath,
                            const fs::path& destination, std::vector<ScriptRenameEdit>& edits,
                            bool& codeChanged, std::string& error)
    {
        std::vector<fs::path> files;
        std::error_code ec;
        const auto project = root.parent_path();
        std::size_t sameName = 0;
        fs::recursive_directory_iterator it(project, ec), end;
        for (; !ec && it != end; it.increment(ec))
        {
            const auto path = it->path();
            const auto status = it->symlink_status(ec);
            if (ec) break;
            const auto relative = path.lexically_relative(root);
            const bool inAssets = !relative.empty() && *relative.begin() != "..";
            if (fs::is_directory(status) && !inAssets)
            {
                const auto name = AssetSearchLower(path.filename().string());
                if ((!name.empty() && name[0] == '.') || name == "build" ||
                    name == "cmakefiles" || name == "vendor" || name == "third_party" ||
                    name == "node_modules" || name == "external" || name == "dependencies" ||
                    name == "__pycache__" || name == "out" || name.rfind("cmake-build-", 0) == 0)
                    it.disable_recursion_pending();
            }
            if (!fs::is_regular_file(status)) continue;
            if (inAssets && path.filename() == oldPath.filename()) ++sameName;
            if (IsSceneReferenceTextFile(path)) files.push_back(path);
        }
        if (ec) { error = "Could not scan project references: " + ec.message(); return false; }
        for (const auto& candidate : {project.parent_path() / "Engine.projectFile",
                                      project / "GraphicsEngine_GL" / "Engine.projectFile"})
        {
            ec.clear();
            if (fs::is_regular_file(fs::symlink_status(candidate, ec)) && !ec &&
                std::find(files.begin(), files.end(), candidate) == files.end()) files.push_back(candidate);
        }
        if (std::find(files.begin(), files.end(), oldPath) == files.end())
        { error = "Could not locate scene to rename."; return false; }
        for (const auto& file : files)
        {
            std::string content;
            if (!ReadScriptRenameFile(file, content))
            { error = "Could not read reference file: " + file.string(); return false; }
            std::string revised = content;
            if (IsSceneReferenceBinary(content))
            {
                // No coneixem el format binari del serialitzador: canviar la mida
                // d'una cadena podria corrompre l'escena. Aturem si hi ha indicis.
                if (content.find(oldPath.filename().string()) != std::string::npos)
                { error = "Possible reference in binary file: " + file.string() +
                    ". Rename cancelled; a format-aware scene serializer is required."; return false; }
            }
            else if (content.find(oldPath.filename().string()) != std::string::npos)
            {
                revised = RewriteSceneReferences(content, file, root, oldPath, destination, sameName == 1, error);
                if (!error.empty()) return false;
            }
            if (revised != content && IsCppAsset(file)) codeChanged = true;
            if (file == oldPath || revised != content)
                edits.push_back({file, file == oldPath ? destination : file, std::move(revised)});
        }
        return true;
    }

    // Transacció de fitxers amb còpies de seguretat. Si falla una operació de disc,
    // desfem els canvis previs; si no podem restaurar, conservem els .bak.
    bool CommitScriptRename(const std::vector<ScriptRenameEdit>& edits, std::string& error,
                            const std::function<bool()>& migrateScenes = {})
    {
        struct Stage { fs::path original, destination, temp, backup; bool written = false, backed = false, installed = false; };
        std::vector<Stage> stages;
        std::error_code ec;
        for (const auto& edit : edits)
        {
            Stage s{edit.original, edit.destination, edit.original.string() + ".script_rename.tmp", edit.original.string() + ".script_rename.bak"};
            if (AssetPathOccupied(s.temp, ec) || ec || AssetPathOccupied(s.backup, ec) || ec ||
                (s.original != s.destination && (AssetPathOccupied(s.destination, ec) || ec)))
            { error = "Rename destination or recovery file already exists: " + s.original.string(); return false; }
            stages.push_back(std::move(s));
        }
        auto rollback = [&]()
        {
            for (auto it = stages.rbegin(); it != stages.rend(); ++it)
            {
                std::error_code restoreEc;
                if (it->installed)
                {
                    fs::remove(it->destination, restoreEc);
                    if (restoreEc) { error += " Could not remove: " + it->destination.string(); continue; }
                }
                if (it->backed)
                {
                    fs::rename(it->backup, it->original, restoreEc);
                    if (restoreEc) error += " Recovery backup: " + it->backup.string();
                }
                if (it->written) { restoreEc.clear(); fs::remove(it->temp, restoreEc); }
            }
        };
        for (std::size_t i = 0; i < stages.size(); ++i)
        {
            auto& s = stages[i];
            std::ofstream out(s.temp, std::ios::binary | std::ios::trunc);
            s.written = true;
            out.write(edits[i].content.data(), static_cast<std::streamsize>(edits[i].content.size()));
            out.close();
            if (!out) { error = "Could not stage: " + s.original.string(); rollback(); return false; }
            const auto permissions = fs::status(s.original, ec).permissions();
            if (!ec) fs::permissions(s.temp, permissions, ec);
            if (ec) { error = "Could not preserve file permissions: " + ec.message(); rollback(); return false; }
        }
        for (auto& s : stages)
        {
            fs::rename(s.original, s.backup, ec);
            if (ec) { error = "Could not back up: " + s.original.string() + ": " + ec.message(); rollback(); return false; }
            s.backed = true;
        }
        for (auto& s : stages)
        {
            if (AssetPathOccupied(s.destination, ec) || ec)
            { error = "Rename destination is no longer free: " + s.destination.string(); rollback(); return false; }
            fs::rename(s.temp, s.destination, ec);
            if (ec) { error = "Could not install: " + s.destination.string() + ": " + ec.message(); rollback(); return false; }
            s.installed = true;
            s.written = false;
        }
        // Conservem els backups del codi i manifest fins que acabi la migracio
        // de les escenes. La funcio externa gestiona els seus propis fitxers.
        if (migrateScenes)
        {
            bool migrated = false;
            try { migrated = migrateScenes(); }
            catch (const std::exception& e) { error = e.what(); }
            catch (...) { error = "Unknown scene migration error."; }
            if (!migrated)
            {
                if (error.empty()) error = "Could not migrate scene references.";
                rollback();
                error += " File changes rolled back where possible. Check scene backups before retrying.";
                return false;
            }
        }
        for (auto& s : stages)
        {
            fs::remove(s.backup, ec);
            if (ec) std::cerr << "[Script rename] Recovery file retained: " << s.backup << '\n';
        }
        return true;
    }

    // Snapshot separat del backup de Play i del fitxer .sav original.
    // RefactorEngine el troba perquè està dins d'Assets i acaba en .mapbck.
    struct AssetRenameSceneSnapshot
    {
        fs::path basePath;
        fs::path activeScene;
        std::string original;
    };
    AssetRenameSceneSnapshot g_pendingAssetRenameReload;
    std::string g_assetRenameReloadError;

    fs::path AssetRenameBackupFile(const fs::path& base)
    {
        fs::path path = base;
        path += ".mapbck";
        return path;
    }

    void RemoveAssetRenameSnapshot(AssetRenameSceneSnapshot& snapshot)
    {
        if (snapshot.basePath.empty()) return;
        std::error_code ec;
        fs::remove(AssetRenameBackupFile(snapshot.basePath), ec);
        if (!ec) fs::remove(snapshot.basePath.parent_path(), ec);
        if (ec)
            std::cerr << "[Asset rename] Temporary snapshot retained: "
                      << snapshot.basePath.parent_path() << ": " << ec.message() << '\n';
        snapshot = {};
    }

    bool SaveAssetRenameSnapshot(WorldController* world, const fs::path& root,
                                 const fs::path& activeScene,
                                 AssetRenameSceneSnapshot& snapshot, std::string& error)
    {
        if (world == nullptr || activeScene.empty()) return true;
        // create_directory reserves a unique name without overwriting an older recovery.
        for (unsigned int n = 0; n < 10000; ++n)
        {
            const auto directory = root / (".asset_rename_snapshot_" + std::to_string(n));
            std::error_code ec;
            if (!fs::create_directory(directory, ec))
            {
                if (!ec || ec == std::errc::file_exists) continue;
                error = "Could not create temporary scene directory: " + ec.message();
                return false;
            }
            snapshot.basePath = directory / "scene.sav";
            snapshot.activeScene = activeScene;
            bool saved = false;
            try
            {
                saved = world->SaveWorld(snapshot.basePath.string(), true);
                saved = saved && ReadScriptRenameFile(AssetRenameBackupFile(snapshot.basePath), snapshot.original);
            }
            catch (const std::exception& e) { error = e.what(); }
            catch (...) { error = "Unknown scene snapshot error."; }
            if (saved) return true;
            error = "Could not save open scene before asset rename. " + error;
            RemoveAssetRenameSnapshot(snapshot);
            return false;
        }
        error = "Could not reserve a temporary scene directory.";
        return false;
    }

    // Only reload if the serialized live scene really changed. Unsaved fields
    // are preserved in the temporary backup rather than writing to the .sav.
    void QueueAssetRenameReload(AssetRenameSceneSnapshot& snapshot)
    {
        if (snapshot.basePath.empty()) return;
        std::string revised;
        if (ReadScriptRenameFile(AssetRenameBackupFile(snapshot.basePath), revised) &&
            revised == snapshot.original)
        {
            RemoveAssetRenameSnapshot(snapshot);
            return;
        }
        g_pendingAssetRenameReload = std::move(snapshot);
        snapshot = {};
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
    WorldController* controllerWorld,
    RefactorEngine* refactorEngine)
    : windowController(controller),
      frameBufferController(frameBuffer),
      gameCameraFramebuffer(nullptr),
      worldController(controllerWorld),
      refactorEngineController(refactorEngine),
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

        ImGui::EndMenuBar();
    }

    // Toolbar independent: recompilació a l'esquerra i reproducció centrada.
    const bool canEditSceneFile = worldController != nullptr &&
        worldController->SceneStatus == STOPPED;
    const float toolbarControlsWidth = 4.5f * ImGui::GetFrameHeight() +
        2.0f * ImGui::GetStyle().ItemSpacing.x;
    const float reloadWidth = ImGui::CalcTextSize("Reload C++ Code").x +
        2.0f * ImGui::GetStyle().FramePadding.x;
    const bool wrapToolbar = worldController != nullptr &&
        ImGui::GetContentRegionAvail().x <
            reloadWidth + toolbarControlsWidth + 2.0f * ImGui::GetStyle().WindowPadding.x + 16.0f;
    const float toolbarHeight = ImGui::GetFrameHeight() + 2.0f * ImGui::GetStyle().WindowPadding.y +
        (wrapToolbar ? ImGui::GetFrameHeightWithSpacing() : 0.0f) + 2.0f;
    ImGui::BeginChild("EditorToolbar", ImVec2(0, toolbarHeight), true,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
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
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float centerX = ImGui::GetWindowPos().x +
                (ImGui::GetWindowWidth() - toolbarControlsWidth) * 0.5f;
            const float nextX = wrapToolbar ? ImGui::GetCursorScreenPos().x :
                ImGui::GetItemRectMax().x + gap;
            if (!wrapToolbar) ImGui::SameLine();
            ImGui::SetCursorScreenPos(ImVec2(std::max(centerX, nextX), ImGui::GetCursorScreenPos().y));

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
            ImGui::SameLine();

            // PAUSE: mantenim l'escena actual i el backup original.
            ImGui::BeginDisabled(status != RUNNING);
            if (PlaybackIconButton("##Pause", PlaybackIcon::Pause, "Pause"))
                status = PAUSED;
            ImGui::EndDisabled();
            ImGui::SameLine();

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

            const char* stateLabel = status == RUNNING ? "PLAY MODE" :
                status == PAUSED ? "PAUSED" : "EDIT MODE";
            const ImVec4 stateColor = status == RUNNING ? kEditorSuccess :
                status == PAUSED ? kEditorWarning : kEditorMuted;
            const float stateWidth = ImGui::CalcTextSize(stateLabel).x + 14.0f;
            const float remaining = ImGui::GetWindowPos().x + ImGui::GetWindowWidth()
                - ImGui::GetStyle().WindowPadding.x - ImGui::GetItemRectMax().x;
            if (remaining > stateWidth + gap)
            {
                ImGui::SameLine();
                ImGui::SetCursorPosX(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - stateWidth);
                ImGui::AlignTextToFramePadding();
                const ImVec2 p = ImGui::GetCursorScreenPos();
                ImGui::GetWindowDrawList()->AddCircleFilled(
                    ImVec2(p.x + 4.0f, p.y + ImGui::GetTextLineHeight() * 0.5f +
                        ImGui::GetStyle().FramePadding.y),
                    3.0f, ImGui::GetColorU32(stateColor), 12);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 14.0f);
                ImGui::TextColored(stateColor, "%s", stateLabel);
            }
        }
    }
    ImGui::EndChild();

    ImVec2 available = ImGui::GetContentRegionAvail();
    const float footerHeight = ImGui::GetTextLineHeight() + 10.0f;
    available.y = std::max(12.0f, available.y - footerHeight);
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
    EditorPanelHeader("Hierarchy");
    const std::string sceneCaption = EditorEllipsis(activeSceneName, ImGui::GetContentRegionAvail().x);
    ImGui::TextDisabled("%s", sceneCaption.c_str());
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

        ImGui::TextDisabled("%zu objects", gameObjects.size());
        if (EditorAccentButton("+ Create Empty", ImVec2(-1.0f, 0.0f)))
        {
            selectedGameObject = CreateGameObject(worldController, "GameObject", false);
        }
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
            GameObject* emptyParent = nullptr;
            ImGuiID emptyParentNodeId = 0;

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

                    const char* nodeLabel = "##GameObjectHierarchyNode";
                    const ImGuiID nodeId = ImGui::GetID(nodeLabel);
                    if (selectedGameObject == gameObject)
                        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(.22f,.36f,.56f,1));
                    const bool nodeOpen = ImGui::TreeNodeEx(
                        nodeLabel,
                        flags,
                        "%s",
                        visibleName.c_str());
                    if (selectedGameObject == gameObject)
                        ImGui::PopStyleColor();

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
                        if (ImGui::MenuItem("Create Empty as Child"))
                        {
                            emptyParent = gameObject;
                            emptyParentNodeId = nodeId;
                        }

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

            // Afegim el fill després del recorregut per no invalidar els iteradors.
            if (emptyParent != nullptr && gameObjectToDelete == nullptr)
            {
                if (GameObject* child = CreateGameObject(worldController, "GameObject", false))
                {
                    child->parent = emptyParent;
                    selectedGameObject = child;
                    ImGui::GetStateStorage()->SetInt(emptyParentNodeId, 1);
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

    }

    ImGui::EndChild();

    // Viewport: dues pestanyes independents, com a Unity.
    ImGui::SetCursorScreenPos(ImVec2(origin.x + layout.hierarchy +
        layout.verticalGrip, origin.y));

    const ImGuiWindowFlags viewportFlags =
        ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(.075f,.085f,.105f,1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(5, 5));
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
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    // Inspector
    ImGui::SetCursorScreenPos(ImVec2(origin.x + layout.hierarchy +
        layout.verticalGrip + layout.viewport + layout.verticalGrip, origin.y));
    ImGui::BeginChild("Inspector", ImVec2(layout.inspector, layout.upper), true);

    EditorPanelHeader("Inspector");

    if (selectedGameObject == nullptr)
    {
        ImGui::Spacing();
        ImGui::TextUnformatted("No object selected");
        ImGui::PushStyleColor(ImGuiCol_Text, kEditorMuted);
        ImGui::TextWrapped("Select a GameObject in the Hierarchy to edit its transform and components.");
        ImGui::PopStyleColor();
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

        ImGui::TextDisabled("OBJECT NAME");
        ImGui::SetNextItemWidth(-1.0f);

        ImGui::PushID(selectedGameObject);
        if (ImGui::InputText(
                "##GameObjectName",
                nameBuffer,
                sizeof(nameBuffer),
                ImGuiInputTextFlags_EnterReturnsTrue) ||
            ImGui::IsItemDeactivatedAfterEdit())
        {
            if (worldController != nullptr && currentName != nameBuffer)
            {
                if (IsGameObjectNameTaken(*worldController, nameBuffer, selectedGameObject))
                    ImGui::OpenPopup("Nom duplicat");
                else
                    selectedGameObject->SetName(nameBuffer);
            }
        }

        if (ImGui::BeginPopupModal("Nom duplicat", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("Ja hi ha un GameObject amb aquest nom a l'escena.");
            ImGui::TextUnformatted("Tria un altre nom.");
            if (ImGui::Button("D'acord"))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopID();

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

            if (EditorVector3("Position", position, 0.1f))
            {
                selectedGameObject->position =
                    Vector3D(position[0], position[1], position[2]);
            }

            if (EditorVector3("Rotation", rotation, 0.5f))
            {
                selectedGameObject->rotation =
                    Vector3D(rotation[0], rotation[1], rotation[2]);
            }

            if (EditorVector3(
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

        const auto& components =
            selectedGameObject->GetFullComponentsList();
        ImGui::TextDisabled("COMPONENTS  /  %zu", components.size());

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

                // Paths del component Model: arrossega fitxers des de l'Asset Browser.
                if (Model* modelComponent = dynamic_cast<Model*>(component))
                {
                    ModelEditorState& assetState = GetModelEditorState(modelComponent);
                    // Evita perdre les modificacions mentre s'edita el text.
                    ImGui::TextUnformatted("Model file (drag & drop)");
                    if (!ImGui::IsAnyItemActive())
                        std::snprintf(assetState.modelPath.data(), assetState.modelPath.size(),
                                      "%s", modelComponent->FileName.c_str());
                    ImGui::SetNextItemWidth(-1.0f);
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
                    ImGui::SetNextItemWidth(-1.0f);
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

                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::InputText("##RmlUiAsset", uiPathBuffer.data(), uiPathBuffer.size()))
                        uiComponent->uiFilePath = uiPathBuffer.data();

                    if (AcceptAssetPath(uiComponent->uiFilePath, AssetKind::RmlUi))
                        std::snprintf(uiPathBuffer.data(), uiPathBuffer.size(),
                                      "%s", uiComponent->uiFilePath.c_str());
                }

                ImGui::Spacing();

                if (EditorDangerButton("Remove Component"))
                    componentToDelete = component;

            } // CollapsingHeader: tots els controls pertanyen al component.
            ImGui::PopID();
        }

        // Evita invalidar el contenidor mentre es dibuixen els components.
        if (componentToDelete != nullptr)
        {
            if (Model* model = dynamic_cast<Model*>(componentToDelete))
                RemoveModelEditorState(model);
            if (UIComponent* ui = dynamic_cast<UIComponent*>(componentToDelete))
                g_uiEditorPaths.erase(ui);
            selectedGameObject->RemoveComponent(componentToDelete);
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        static char componentSearch[128] = "";
        if (EditorAccentButton("+ Add Component", ImVec2(-1.0f, 0.0f)))
        {
            componentSearch[0] = '\0';
            ImGui::OpenPopup("AddComponentPopup");
        }

        if (ImGui::BeginPopup("AddComponentPopup"))
        {
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(240.0f);
            ImGui::InputTextWithHint("##ComponentSearch", "Search components...",
                componentSearch, IM_ARRAYSIZE(componentSearch));
            ImGui::Separator();

            std::vector<std::string> names = ComponentRegistry::GetRegisteredComponents();
            std::sort(names.begin(), names.end());
            const std::string filter = AssetSearchLower(componentSearch);
            bool anyMatch = false;

            for (const std::string& comp_name : names)
            {
                if (!filter.empty() && AssetSearchLower(comp_name).find(filter) == std::string::npos)
                    continue;
                anyMatch = true;
                if (ImGui::MenuItem(comp_name.c_str()))
                {
                    AddComponent(comp_name, selectedGameObject);
                }
            }
            if (!anyMatch) ImGui::TextDisabled("No matching components.");

            ImGui::EndPopup();
        }

        ImGui::Spacing();

        if (EditorDangerButton(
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

            if (EditorDangerButton("Delete", ImVec2(120.0f, 0.0f)))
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

    EditorPanelHeader("Asset Browser");

    const float clearWidth = ImGui::CalcTextSize("Clear").x +
        2.0f * ImGui::GetStyle().FramePadding.x + ImGui::GetStyle().ItemSpacing.x;
    const float searchWidth = ImGui::GetContentRegionAvail().x -
        (g_assetSearch[0] != '\0' ? clearWidth : 0.0f);
    ImGui::SetNextItemWidth(std::max(1.0f, std::min(320.0f, searchWidth)));
    ImGui::InputTextWithHint(
        "##AssetSearch",
        "Search files...",
        g_assetSearch,
        IM_ARRAYSIZE(g_assetSearch));
    if (g_assetSearch[0] != '\0')
    {
        ImGui::SameLine();
        if (ImGui::Button("Clear##AssetSearch")) g_assetSearch[0] = '\0';
    }

    ImGui::Spacing();

    // Els drops externs els lliura GLFW a nivell de finestra.
    // No comprovem glfwGetCursorPos(): durant un drag extern (especialment a
    // Linux/Wayland) pot contenir una posicio antiga i descartar el fitxer.
    // Qualsevol drop rebut a la finestra s'importa al directori obert.
    DrawAssetBrowser();
    g_externalFileDrops.clear();

    ImGui::EndChild();

    // Barra d'estat de l'editor: escena activa i rendiment real d'ImGui.
    const ImVec2 footerMin(origin.x, origin.y + layout.height + 2.0f);
    const ImVec2 footerMax(origin.x + layout.width, footerMin.y + footerHeight - 2.0f);
    ImDrawList* footer = ImGui::GetWindowDrawList();
    footer->PushClipRect(footerMin, footerMax, true);
    footer->AddLine(footerMin, ImVec2(footerMax.x, footerMin.y),
        ImGui::GetColorU32(ImGuiCol_Separator));
    char performance[64]{};
    if (io.Framerate > 0.0f)
        std::snprintf(performance, sizeof(performance), "%.0f FPS  |  %.1f ms",
                      io.Framerate, 1000.0f / io.Framerate);
    else
        std::snprintf(performance, sizeof(performance), "FPS --");
    const float perfWidth = ImGui::CalcTextSize(performance).x;
    const float footerY = footerMin.y + 4.0f;
    if (layout.width > perfWidth + 18.0f)
        footer->AddText(ImVec2(footerMax.x - perfWidth - 8.0f, footerY),
            ImGui::GetColorU32(kEditorMuted), performance);
    const std::string footerScene = EditorEllipsis(
        std::string("Scene: ") + (g_activeScenePath.empty() ? "None" : g_activeScenePath.filename().string()),
        layout.width - perfWidth - 28.0f);
    footer->AddText(ImVec2(footerMin.x + 8.0f, footerY),
        ImGui::GetColorU32(kEditorMuted), footerScene.c_str());
    footer->PopClipRect();

    ImGui::End();

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    // LoadWorld may destroy GameObjects, components and framebuffers. Do this
    // only after rendering the current frame, never inside the Asset Browser popup.
    if (!g_pendingAssetRenameReload.basePath.empty() && worldController != nullptr)
    {
        auto snapshot = std::move(g_pendingAssetRenameReload);
        g_pendingAssetRenameReload = {};
        selectedGameObject = nullptr;
        g_modelEditorStates.clear();
        g_uiEditorPaths.clear();
        SetGameCamera(nullptr);
        bool loaded = false;
        std::string detail;
        try { loaded = worldController->LoadWorld(snapshot.basePath.string(), true); }
        catch (const std::exception& e) { detail = e.what(); }
        catch (...) { detail = "Unknown scene reload error."; }

        // The temporary path is never the active scene's real name.
        g_activeScenePath = snapshot.activeScene;
        worldController->SceneToLoad.clear();
        SetGameCamera(worldController->GetGameFrameBufferController());
        if (loaded)
        {
            worldController->SceneStatus = STOPPED;
            RemoveAssetRenameSnapshot(snapshot);
            std::cout << "[Asset rename] Open scene refreshed: " << g_activeScenePath << '\n';
        }
        else
        {
            g_assetRenameReloadError = "Asset renamed, but the open scene could not be refreshed. "
                "Do not save over the original scene until you recover it. Recovery backup: " +
                AssetRenameBackupFile(snapshot.basePath).string() + " " + detail;
            std::cerr << g_assetRenameReloadError << '\n';
            // Retain the backup containing the migrated unsaved changes.
        }
    }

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
    static fs::path copiedAsset;
    static fs::path pendingRename;
    static std::array<char, 1024> renameBuffer{};
    bool pasteRequested = false;
    bool renameRequested = false;

    static char folderName[256] = "";
    static char componentName[256] = "";
    static char sceneName[256] = "";

    static std::string errorMessage;
    static bool initialized = false;
    if (!g_assetRenameReloadError.empty())
    {
        errorMessage = std::move(g_assetRenameReloadError);
        g_assetRenameReloadError.clear();
    }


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

    // La carpeta pot haver desaparegut o haver-se mogut externament.
    std::error_code directoryEc;
    if (!isInsideAssets(currentDir) || !fs::is_directory(currentDir, directoryEc) || directoryEc)
    {
        currentDir = rootDir;
        selectedEntry.clear();
    }

    auto isRegularAsset = [&](const fs::path& path)
    {
        std::error_code ec;
        return !path.empty() && path != rootDir && isInsideAssets(path) &&
            fs::is_regular_file(fs::symlink_status(path, ec)) && !ec;
    };

    auto requestRename = [&](const fs::path& path)
    {
        if (!isRegularAsset(path)) return;
        const std::string name = path.filename().string();
        if (name.size() >= renameBuffer.size())
        {
            errorMessage = "File name is too long.";
            return;
        }
        pendingRename = path;
        std::snprintf(renameBuffer.data(), renameBuffer.size(), "%s", name.c_str());
        renameRequested = true;
    };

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

    // Navigation toolbar
    ImGui::BeginDisabled(currentDir == rootDir);
    if (ImGui::Button("<##AssetParent"))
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

    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Parent folder");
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

    const std::string pathCaption = EditorEllipsis(displayPath, ImGui::GetContentRegionAvail().x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", pathCaption.c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", currentDir.string().c_str());

    // Create folder button
    if (EditorAccentButton("+ Folder", ImVec2(0, 0)))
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

    // El porta-retalls és intern a l'Asset Browser i es manté en navegar.
    if (ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetItemRectMax().x >
        ImGui::CalcTextSize("Paste file").x + 40.0f)
        ImGui::SameLine();
    ImGui::BeginDisabled(!isRegularAsset(copiedAsset));
    if (ImGui::Button("Paste file")) pasteRequested = true;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", copiedAsset.empty() ? "Copy an asset first (Ctrl+C)" :
            copiedAsset.filename().string().c_str());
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

    // Filtra en directe els fitxers i carpetes del directori actual.
    const std::string lowerQuery = AssetSearchLower(g_assetSearch);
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
            isInsideAssets(entry.path()) &&
            AssetMatchesSearch(entry.path(), lowerQuery))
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

    ImGui::TextDisabled("%zu items%s", entries.size(), lowerQuery.empty() ? "" : " matching");
    if (ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetItemRectMax().x >
        ImGui::CalcTextSize("Drop files here to import").x + 24.0f)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("  |  Drop files here to import");
    }

    // Scrollable asset content
    ImGui::BeginChild("AssetContent", ImVec2(0, 0), false);
    if (entries.empty())
        ImGui::TextDisabled("%s", lowerQuery.empty() ? "This folder is empty." : "No matching assets.");
    const auto selectedVisible = [&]()
    {
        return std::any_of(entries.begin(), entries.end(), [&](const fs::directory_entry& entry)
            { return entry.path() == selectedEntry; });
    };

    const float buttonHeight = std::max(90.0f, ImGui::GetFontSize() * 2.0f + 58.0f);
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float availableWidth = ImGui::GetContentRegionAvail().x;
    const int columns = std::max(1, static_cast<int>((availableWidth + spacing) / (124.0f + spacing)));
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
        const float buttonWidth = std::max(1.0f, ImGui::GetColumnWidth() - spacing);
        ImGui::PushStyleColor(ImGuiCol_Button, isSelected ?
            ImVec4(.18f,.28f,.43f,1) : ImVec4(.145f,.162f,.19f,1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(.21f,.27f,.36f,1));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
        ImGui::Button("##AssetTile", ImVec2(buttonWidth,buttonHeight));
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);

        const ImVec2 tileMin = ImGui::GetItemRectMin();
        const ImVec2 tileMax = ImGui::GetItemRectMax();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImU32 border = ImGui::GetColorU32(isSelected ? kEditorAccent :
            ImGui::GetStyleColorVec4(ImGuiCol_Border));
        draw->PushClipRect(tileMin, tileMax, true);
        draw->AddRect(tileMin, tileMax, border, 5.0f, 0, isSelected ? 2.0f : 1.0f);
        if (isSelected && buttonWidth > 10.0f)
            draw->AddRectFilled(ImVec2(tileMin.x + 5.0f, tileMin.y + 3.0f),
                ImVec2(tileMax.x - 5.0f, tileMin.y + 5.0f), border, 1.0f);
        DrawAssetIcon(draw, ImVec2((tileMin.x+tileMax.x)*.5f, tileMin.y+27.0f), 29.0f, path, isDirectory);
        const std::string displayName = EditorEllipsis(filename, buttonWidth - 14.0f);
        const ImVec2 textSize = ImGui::CalcTextSize(displayName.c_str());
        draw->AddText(ImVec2(tileMin.x+(buttonWidth-textSize.x)*.5f,tileMin.y+49.0f),
            ImGui::GetColorU32(ImGuiCol_Text), displayName.c_str());
        std::string typeLabel = isDirectory ? "FOLDER" : path.extension().string();
        if (!isDirectory && !typeLabel.empty()) typeLabel.erase(0, 1);
        if (typeLabel.empty()) typeLabel = "FILE";
        std::transform(typeLabel.begin(), typeLabel.end(), typeLabel.begin(),
            [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
        typeLabel = EditorEllipsis(typeLabel, buttonWidth - 14.0f);
        const float typeWidth = ImGui::CalcTextSize(typeLabel.c_str()).x;
        draw->AddText(ImVec2(tileMin.x+(buttonWidth-typeWidth)*.5f, tileMin.y+51.0f+ImGui::GetTextLineHeight()),
            ImGui::GetColorU32(kEditorMuted), typeLabel.c_str());
        draw->PopClipRect();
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

        // Un clic només selecciona; doble clic obre el fitxer (evita carregar
        // una escena accidentalment quan es vol copiar o reanomenar).
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
            selectedEntry = path;
        if (!isDirectory && ImGui::IsItemHovered() &&
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            if (isInsideAssets(path))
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

        // Clic dret selecciona també l'asset sobre el qual s'actua.
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) selectedEntry = path;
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

            const bool regularFile = !isDirectory && isRegularAsset(path);
            if (ImGui::MenuItem("Copy", "Ctrl+C", false, regularFile))
                copiedAsset = path;
            if (ImGui::MenuItem("Paste", "Ctrl+V", false, isRegularAsset(copiedAsset)))
                pasteRequested = true;
            if (ImGui::MenuItem("Rename", "F2", false, regularFile && canEditSceneFile))
                requestRename(path);
            ImGui::Separator();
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

    if (ImGui::BeginPopupContextWindow("AssetBackgroundContext",
        ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
    {
        if (ImGui::MenuItem("Paste", "Ctrl+V", false, isRegularAsset(copiedAsset)))
            pasteRequested = true;
        ImGui::EndPopup();
    }

    // Les dreceres només actuen amb el focus a la graella, no en un InputText.
#if IMGUI_VERSION_NUM >= 18700
    if (ImGui::IsWindowFocused() && !ImGui::IsAnyItemActive() &&
        !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
    {
        const ImGuiIO& io = ImGui::GetIO();
        if ((io.KeyCtrl || io.KeySuper) && !io.KeyAlt)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_C, false) && selectedVisible() &&
                isRegularAsset(selectedEntry)) copiedAsset = selectedEntry;
            if (ImGui::IsKeyPressed(ImGuiKey_V, false)) pasteRequested = true;
        }
        if (canEditSceneFile && ImGui::IsKeyPressed(ImGuiKey_F2, false) && selectedVisible())
            requestRename(selectedEntry);
    }
#endif
    ImGui::EndChild();

    // Canvis al disc després de recórrer la graella.
    if (pasteRequested)
    {
        if (!isRegularAsset(copiedAsset))
            errorMessage = "The copied file no longer exists.";
        else if (!isInsideAssets(currentDir))
            errorMessage = "Invalid destination folder.";
        else
        {
            std::error_code copyEc;
            const fs::path destination = CopyAssetFile(copiedAsset, currentDir, copyEc);
            if (copyEc || destination.empty())
                errorMessage = "Could not copy file: " + copyEc.message();
            else
            {
                selectedEntry = destination;
                // Mostra la còpia encara que el filtre anterior no hi coincideixi.
                if (!AssetMatchesSearch(destination, lowerQuery)) g_assetSearch[0] = '\0';
            }
        }
    }

    if (renameRequested) ImGui::OpenPopup("RenameAsset");
    if (renameRequested || ImGui::IsPopupOpen("RenameAsset"))
    {
        const float renamePopupWidth = std::max(1.0f, std::min(560.0f, ImGui::GetIO().DisplaySize.x - 32.0f));
        ImGui::SetNextWindowSize(ImVec2(renamePopupWidth, 0.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSizeConstraints(ImVec2(renamePopupWidth, 0.0f), ImVec2(renamePopupWidth, std::max(1.0f, ImGui::GetIO().DisplaySize.y - 32.0f)));
    }
    if (ImGui::BeginPopupModal("RenameAsset", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextWrapped("Rename '%s'", pendingRename.filename().string().c_str());
        const bool scriptRename = IsPairedScript(pendingRename);
        if (scriptRename)
        {
            ImGui::TextWrapped("The .h/.cpp files, C++ class, constructors, destructors, GetTypeName, includes and Engine.projectFile registration will be updated.");
            ImGui::TextWrapped("Saved scene component names will also be migrated by RefactorEngine. Keep a backup before renaming.");
        }
        else if (AssetSearchLower(pendingRename.extension().string()) == ".sav")
        {
            ImGui::TextWrapped("Literal scene references in project text files and saved scenes/backups will be updated.");
            ImGui::TextWrapped("C++ changes require a reload. Binary references cannot be rewritten safely.");
            ImGui::TextWrapped("If the open scene's saved references change, reload it before saving again.");
        }
        else
            ImGui::TextWrapped("References in saved scenes and .mapbck backups will be updated. The open scene is refreshed from a temporary backup if needed, preserving serialized unsaved changes.");
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool submitted = ImGui::InputText("##NewAssetName", renameBuffer.data(),
            renameBuffer.size(), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::BeginDisabled(!canEditSceneFile);
        const bool renameClicked = ImGui::Button("Rename");
        ImGui::EndDisabled();
        if ((submitted || renameClicked) && canEditSceneFile)
        {
            const std::string name = renameBuffer.data();
            const fs::path oldPath = pendingRename;
            const fs::path destination = oldPath.parent_path() / fs::path(name);
            std::error_code renameEc;
            errorMessage.clear();

            // AcceptAssetPath desa rutes relatives a Assets (amb '/').
            // No fem servir nomes filename(): podria modificar un asset homonim.
            bool activeSceneReferencesMigrated = false;
            const auto migrateAssetReferences = [&]() -> bool
            {
                if (oldPath == destination || IsPairedScript(oldPath)) return true;
                if (refactorEngineController == nullptr)
                {
                    errorMessage = "RefactorEngine is not available. No asset renamed.";
                    return false;
                }
                const auto oldName = oldPath.lexically_relative(rootDir).generic_string();
                const auto newName = destination.lexically_relative(rootDir).generic_string();

                // El fitxer ja s'ha reanomenat quan executem la migracio.
                // Detecta si la versio desada de l'escena oberta ha canviat.
                std::error_code activeEc;
                fs::path activeFile;
                if (!g_activeScenePath.empty())
                {
                    activeFile = fs::absolute(g_activeScenePath, activeEc).lexically_normal();
                    if (activeEc) activeFile.clear();
                    else if (activeFile == oldPath) activeFile = destination;
                }
                std::string before, after;
                const bool hadActiveFile = !activeFile.empty() && ReadScriptRenameFile(activeFile, before);
                try
                {
                    if (!refactorEngineController->RenameReferenceFromScenes(oldName, newName))
                    {
                        errorMessage = "Could not rename scene reference '" + oldName + "' to '" + newName + "'.";
                        return false;
                    }
                }
                catch (const std::exception& e)
                {
                    errorMessage = "Scene reference migration failed: " + std::string(e.what());
                    return false;
                }
                catch (...)
                {
                    errorMessage = "Unknown scene reference migration error.";
                    return false;
                }
                if (hadActiveFile)
                    activeSceneReferencesMigrated = !ReadScriptRenameFile(activeFile, after) || before != after;
                return true;
            };

            if (!isRegularAsset(oldPath) || !IsPortableAssetFilename(name) || !isInsideAssets(destination))
                errorMessage = "Invalid file name or path.";
            else if (scriptRename)
            {
                // Accepta DoorLogic2 o DoorLogic2.cpp/.h; cada fitxer conserva la seva extensió.
                const fs::path typedName(name);
                const std::string newStem = IsPairedScript(typedName) ? typedName.stem().string() : name;
                if (!isValidClassName(newStem) || !IsPortableAssetFilename(newStem + ".h"))
                    errorMessage = "Enter a valid C++ script name (with or without .h/.cpp).";
                else
                {
                    errorMessage.clear();
                    ScriptRenamePaths moves;
                    std::vector<ScriptRenameEdit> edits;
                    std::unordered_set<std::string> oldSceneClassNames;
                    if (refactorEngineController == nullptr)
                        errorMessage = "RefactorEngine is not available. No scripts renamed.";
                    else if (g_activeScenePath.empty())
                        errorMessage = "Open or create a scene before renaming a script (reload requires a scene backup).";
                    else if (PrepareScriptRename(rootDir, oldPath, newStem, moves, edits,
                                                 errorMessage, oldSceneClassNames) && !edits.empty())
                    {
                        // No canviem el codi si el backup necessari per al hot reload falla.
                        bool saved = false;
                        try { saved = worldController->SaveWorld(g_activeScenePath.string(), true); }
                        catch (const std::exception& e) { errorMessage = e.what(); }
                        catch (...) { errorMessage = "Unknown scene backup error."; }
                        if (!saved && errorMessage.empty()) errorMessage = "Could not create scene backup. No scripts renamed.";
                        const auto migrateScenes = [&]() -> bool
                        {
                            // Ordre estable; no passem extensions ni noms de fitxer.
                            std::vector<std::string> oldNames(oldSceneClassNames.begin(),
                                                              oldSceneClassNames.end());
                            std::sort(oldNames.begin(), oldNames.end());
                            for (const auto& oldName : oldNames)
                            {
                                if (oldName == newStem) continue;
                                if (!refactorEngineController->RenameAllClassesFromScenes(oldName, newStem))
                                {
                                    errorMessage = "Could not rename scene component '" + oldName +
                                                   "' to '" + newStem + "'.";
                                    return false;
                                }
                            }
                            return true;
                        };
                        if (saved && CommitScriptRename(edits, errorMessage, migrateScenes))
                        {
                            for (const auto& move : moves)
                            {
                                if (copiedAsset == move.first) copiedAsset = move.second;
                                if (oldPath == move.first) selectedEntry = move.second;
                            }
                            if (!AssetMatchesSearch(selectedEntry, lowerQuery)) g_assetSearch[0] = '\0';
                            for (const auto& edit : edits)
                                if (AssetSearchLower(edit.original.filename().string()) == "engine.projectfile")
                                    std::cerr << "[Script rename] Updated manifest: " << edit.original << '\n';
                            CurrentSceneName = g_activeScenePath.string();
                            PerformRestartWithBackup = true;
                        }
                    }
                }
            }
            else if (oldPath != destination && AssetSearchLower(oldPath.extension().string()) == ".sav")
            {
                if (AssetSearchLower(destination.extension().string()) != ".sav")
                    errorMessage = "Scenes must keep the .sav extension.";
                else if (AssetPathOccupied(destination, renameEc) || renameEc)
                    errorMessage = renameEc ? renameEc.message() : "A file with that name already exists.";
                else
                {
                    errorMessage.clear();
                    std::vector<ScriptRenameEdit> edits;
                    bool codeChanged = false;
                    bool prepared = false;
                    try { prepared = PrepareSceneRename(rootDir, oldPath, destination, edits, codeChanged, errorMessage); }
                    catch (const std::exception& e) { errorMessage = e.what(); }
                    if (prepared)
                    {
                        // No generem un backup de l'escena en memoria si la seva
                        // versio desada ha canviat: restauraria les rutes antigues.
                        bool activeReferencesChanged = false;
                        std::error_code activeEc;
                        const auto activeAbsolute = g_activeScenePath.empty() ? fs::path{} :
                            fs::absolute(g_activeScenePath, activeEc).lexically_normal();
                        if (!activeEc && !activeAbsolute.empty())
                        {
                            for (const auto& edit : edits)
                            {
                                if (edit.original != activeAbsolute) continue;
                                std::string before;
                                if (!ReadScriptRenameFile(edit.original, before))
                                { errorMessage = "Could not verify the open scene before rename."; break; }
                                activeReferencesChanged = before != edit.content;
                            }
                        }
                        if (codeChanged && g_activeScenePath.empty())
                            errorMessage = "Open a scene before renaming a scene referenced by C++ (reload needs a backup).";
                        if (errorMessage.empty() && refactorEngineController == nullptr)
                            errorMessage = "RefactorEngine is not available. No scene renamed.";
                        if (errorMessage.empty() && CommitScriptRename(edits, errorMessage, migrateAssetReferences))
                        {
                            const auto updateScenePath = [&](fs::path& value)
                            {
                                if (value.empty()) return;
                                std::error_code ec;
                                const auto absolute = fs::absolute(value, ec).lexically_normal();
                                if (!ec && absolute == oldPath) value = destination;
                            };
                            updateScenePath(g_activeScenePath);
                            updateScenePath(g_playBackupScenePath);
                            fs::path pendingScene(worldController->SceneToLoad);
                            updateScenePath(pendingScene);
                            worldController->SceneToLoad = pendingScene.string();
                            fs::path restartScene(CurrentSceneName);
                            updateScenePath(restartScene);
                            CurrentSceneName = restartScene.string();
                            if (copiedAsset == oldPath) copiedAsset = destination;
                            selectedEntry = destination;
                            if (!AssetMatchesSearch(destination, lowerQuery)) g_assetSearch[0] = '\0';
                            if (activeReferencesChanged || activeSceneReferencesMigrated)
                            {
                                errorMessage = "Scene references updated on disk. Reload the open scene before saving or reloading C++ (unsaved changes may be lost).";
                            }
                            else if (codeChanged)
                            {
                                // Backup amb la ruta NOVA si l'escena oberta era la reanomenada.
                                bool saved = false;
                                try { saved = worldController->SaveWorld(g_activeScenePath.string(), true); }
                                catch (const std::exception& e) { errorMessage = e.what(); }
                                catch (...) { errorMessage = "Unknown scene backup error."; }
                                if (saved)
                                {
                                    CurrentSceneName = g_activeScenePath.string();
                                    PerformRestartWithBackup = true;
                                }
                                else
                                    errorMessage = "Scene renamed, but reload backup failed. Save and reload manually. " + errorMessage;
                            }
                        }
                    }
                }
            }
            else if (oldPath != destination)
            {
                if (AssetPathOccupied(destination, renameEc) || renameEc)
                    errorMessage = renameEc ? renameEc.message() : "A file with that name already exists.";
                else
                {
                    // No es poden reanomenar components C++ registrats com si fossin
                    // assets normals: també caldria modificar la classe i els includes.
                    const std::string ext = AssetSearchLower(oldPath.extension().string());
                    if (ext == ".h" || ext == ".hpp" || ext == ".cpp" || ext == ".c" || ext == ".cc" || ext == ".cxx" || ext == ".hh" || ext == ".hxx")
                    {
                        const fs::path projectRoot = rootDir.parent_path();
                        const std::vector<fs::path> candidates = {
                            projectRoot / "Engine.projectFile",
                            projectRoot.parent_path() / "Engine.projectFile",
                            projectRoot / "GraphicsEngine_GL" / "Engine.projectFile"};
                        fs::path manifest;
                        for (const auto& candidate : candidates)
                        {
                            std::error_code ec;
                            if (fs::is_regular_file(candidate, ec) && !ec)
                            { manifest = candidate; break; }
                        }
                        std::ifstream input(manifest, std::ios::binary);
                        std::string original((std::istreambuf_iterator<char>(input)),
                                              std::istreambuf_iterator<char>()), unused;
                        bool registered = false;
                        if (!input.is_open() || input.bad() || !BuildManifestAfterDeletion(original,
                            manifest.parent_path(), oldPath.lexically_normal(), false, unused, registered))
                            errorMessage = "Could not verify C++ registration in Engine.projectFile.";
                        else if (registered)
                            errorMessage = "Registered C++ components must be renamed in code and Engine.projectFile.";
                    }
                    if (errorMessage.empty())
                    {
                        // Compare before rename: the active scene path may be relative.
                        std::error_code sceneEc;
                        const bool activeScene = !g_activeScenePath.empty() &&
                            fs::weakly_canonical(g_activeScenePath, sceneEc) == oldPath && !sceneEc;
                        if (activeScene && AssetSearchLower(destination.extension().string()) != ".sav")
                            errorMessage = "The active scene must keep its .sav extension.";
                        else if (refactorEngineController == nullptr)
                            errorMessage = "RefactorEngine is not available. No asset renamed.";
                        else
                        {
                            AssetRenameSceneSnapshot snapshot;
                            if (SaveAssetRenameSnapshot(worldController, rootDir, g_activeScenePath,
                                                        snapshot, errorMessage))
                            {
                                fs::rename(oldPath, destination, renameEc);
                                if (renameEc)
                                {
                                    errorMessage = "Could not rename file: " + renameEc.message();
                                    RemoveAssetRenameSnapshot(snapshot);
                                }
                                else if (!migrateAssetReferences())
                                {
                                    // RefactorEngine gestiona el rollback de les escenes.
                                    // Restaurem tambe el nom del fitxer si falla la migracio.
                                    std::error_code rollbackEc;
                                    if (AssetPathOccupied(oldPath, rollbackEc) || rollbackEc)
                                        errorMessage += " Could not restore original name; check: " + destination.string();
                                    else
                                    {
                                        fs::rename(destination, oldPath, rollbackEc);
                                        if (rollbackEc)
                                            errorMessage += " Could not restore original name: " + rollbackEc.message();
                                    }
                                    RemoveAssetRenameSnapshot(snapshot);
                                }
                                else
                                {
                                    if (activeScene) g_activeScenePath = destination;
                                    if (copiedAsset == oldPath) copiedAsset = destination;
                                    selectedEntry = destination;
                                    if (!AssetMatchesSearch(destination, lowerQuery)) g_assetSearch[0] = '\0';

                                    // Actualitza les rutes dels components coneguts de l'escena oberta.
                                    const auto assetRename = MakeAssetReferenceRename(rootDir,
                                        oldPath.lexically_relative(rootDir).generic_string(),
                                        destination.lexically_relative(rootDir).generic_string());
                                    const auto updatePath = [&](std::string& value)
                                    {
                                        std::string updated;
                                        if (RewriteAssetReference(assetRename, value, updated))
                                            value = std::move(updated);
                                    };
                                    if (worldController != nullptr)
                                    {
                                        for (GameObject* object : worldController->GameObjects)
                                        {
                                            if (!object) continue;
                                            for (Component* component : object->GetFullComponentsList())
                                            {
                                                if (auto* model = dynamic_cast<Model*>(component))
                                                {
                                                    updatePath(model->FileName);
                                                    updatePath(model->TextureName);
                                                }
                                                if (auto* ui = dynamic_cast<UIComponent*>(component)) updatePath(ui->uiFilePath);
                                                if (auto* audio = dynamic_cast<AudioSource*>(component)) updatePath(audio->audioPath);
                                            }
                                        }
                                        g_modelEditorStates.clear();
                                        g_uiEditorPaths.clear();
                                    }
                                    // Refresh all serialized component fields, including user scripts.
                                    // The original scene is not saved or replaced by the snapshot.
                                    QueueAssetRenameReload(snapshot);
                                }
                            }
                        }
                    }
                }
            }
            pendingRename.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
        {
            pendingRename.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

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

        if (EditorDangerButton("Delete") && canEditSceneFile)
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
    if (!errorMessage.empty() || ImGui::IsPopupOpen("AssetError"))
    {
        const float errorPopupWidth = std::max(1.0f, std::min(560.0f, ImGui::GetIO().DisplaySize.x - 32.0f));
        ImGui::SetNextWindowSize(ImVec2(errorPopupWidth, 0.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSizeConstraints(ImVec2(errorPopupWidth, 0.0f), ImVec2(errorPopupWidth, std::max(1.0f, ImGui::GetIO().DisplaySize.y - 32.0f)));
    }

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
    g_assetSearch[0] = '\0';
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