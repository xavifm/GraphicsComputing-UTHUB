#include "RefactorEngine.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <regex>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    enum class RenameKind { ComponentClass, Reference };

    struct SceneToken
    {
        std::size_t begin, end;
        std::string value;
        bool quoted;
    };

    struct Replacement
    {
        std::size_t begin, end;
        std::string value;
    };

    struct SceneEdit
    {
        fs::path path, temp, backup;
        std::string content;
        bool staged = false, backed = false, installed = false;
    };

    bool Fail(const std::string& message)
    {
        std::cerr << "[Scene refactor] " << message << '\n';
        return false;
    }

    bool IsSpace(char c)
    {
        return std::isspace(static_cast<unsigned char>(c)) != 0;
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

    bool IsSceneFile(const fs::path& path)
    {
        auto extension = path.extension().string();
        for (char& c : extension)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return extension == ".sav" || extension == ".mapbck";
    }

    bool IsIdentifier(const std::string& name)
    {
        static const std::regex identifier("[A-Za-z_][A-Za-z_0-9]*");
        return std::regex_match(name, identifier);
    }

    bool ReadScene(const fs::path& path, std::string& content)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        content.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return !in.bad();
    }

    bool ReadRecord(const std::string& text, std::size_t& pos,
                    std::vector<SceneToken>& tokens)
    {
        tokens.clear();
        while (pos < text.size())
        {
            if (text[pos] == '\n') { ++pos; return true; }
            if (IsSpace(text[pos])) { ++pos; continue; }

            SceneToken token{pos, pos, {}, text[pos] == '"'};
            if (token.quoted)
            {
                ++pos;
                bool closed = false;
                while (pos < text.size())
                {
                    const char c = text[pos++];
                    if (c == '"') { closed = true; break; }
                    if (c == '\\')
                    {
                        if (pos == text.size()) return false;
                        token.value += text[pos++];
                    }
                    else token.value += c;
                }
                if (!closed) return false;
                if (pos < text.size() && !IsSpace(text[pos])) return false;
            }
            else
            {
                while (pos < text.size() && !IsSpace(text[pos]))
                    token.value += text[pos++];
            }
            token.end = pos;
            tokens.push_back(std::move(token));
        }
        return true;
    }

    bool IsKey(const SceneToken& token, const char* key)
    {
        return !token.quoted && token.value == key;
    }

    bool EncodeReference(const SceneToken& token, const std::string& name,
                         std::string& encoded)
    {
        if (token.quoted)
        {
            std::ostringstream out;
            out << std::quoted(name);
            encoded = out.str();
            return true;
        }
        if (name.empty() || name.front() == '"') return false;
        for (char c : name)
            if (IsSpace(c)) return false;
        encoded = name;
        return true;
    }

    bool IsReferenceRecord(const std::vector<SceneToken>& tokens, bool inComponent)
    {
        if (tokens.size() < 2) return false;
        const auto& key = tokens.front();
        if (IsKey(key, "PARENT_OBJECT")) return !inComponent && tokens.size() == 2;
        if (!inComponent) return false;
        for (const char* reserved : {"OBJECT", "END_OBJECT", "COMPONENT", "END_COMPONENT"})
            if (IsKey(key, reserved)) return false;

        for (const char* tagged : {"FIELD", "PROPERTY"})
            if (IsKey(key, tagged) && tokens.size() < 3) return false;
        return true;
    }

    bool BuildSceneEdit(const std::string& original, RenameKind kind,
                        const std::string& oldName, const std::string& newName,
                        std::string& updated, std::string& error,
                        const AssetReferenceRename& assetRename)
    {
        if (original.find('\0') != std::string::npos)
        { error = "Binary data in scene"; return false; }

        std::size_t pos = original.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        bool inObject = false, inComponent = false;
        std::vector<SceneToken> tokens;
        std::vector<Replacement> replacements;
        while (pos < original.size())
        {
            if (!ReadRecord(original, pos, tokens))
            { error = "Invalid quoted value"; return false; }
            if (tokens.empty()) continue;
            const auto& key = tokens.front();

            if (IsKey(key, "OBJECT"))
            {
                if (inObject || tokens.size() != 2 || !IsKey(tokens[1], "GAMEOBJECT"))
                { error = "Unsupported or nested OBJECT record"; return false; }
                inObject = true;
                inComponent = false;
            }
            else if (IsKey(key, "END_OBJECT"))
            {
                if (!inObject || tokens.size() != 1)
                { error = "Unexpected END_OBJECT"; return false; }
                inObject = inComponent = false;
            }
            else if (!inObject)
            { error = "Unsupported scene format (expected OBJECT GAMEOBJECT)"; return false; }
            else if (IsKey(key, "COMPONENT"))
            {
                if (tokens.size() != 2 || tokens[1].quoted)
                { error = "Invalid COMPONENT record"; return false; }
                inComponent = true;
                const auto& type = tokens[1];
                if (kind == RenameKind::ComponentClass && type.value == oldName)
                    replacements.push_back({type.begin, type.end, newName});
            }
            else if (IsKey(key, "END_COMPONENT") && tokens.size() == 1)
            {
                inComponent = false;
            }
            else if (kind == RenameKind::Reference && assetRename.enabled)
            {
                // Asset references belong to component properties, not object names.
                if (!inComponent || IsKey(key, "PARENT_OBJECT") || IsKey(key, "END_COMPONENT")) continue;
                // Accept standalone path records, normal fields, and FIELD/PROPERTY
                // records with a field name followed by one or more value tokens.
                const std::size_t first = tokens.size() == 1 ? 0 :
                    (IsKey(key, "FIELD") || IsKey(key, "PROPERTY") ? 2 : 1);
                for (std::size_t i = first; i < tokens.size(); ++i)
                {
                    const auto& value = tokens[i];
                    std::string replacement;
                    bool rawQuotedPath = false;
                    if (!RewriteAssetReference(assetRename, value.value, replacement))
                    {
                        // Some custom writers surround raw Windows paths with quotes
                        // without escaping the backslashes as std::quoted would.
                        if (!value.quoted || !RewriteAssetReference(assetRename,
                            original.substr(value.begin + 1, value.end - value.begin - 2), replacement))
                            continue;
                        rawQuotedPath = true;
                    }
                    std::string encoded;
                    if (rawQuotedPath && replacement.find('"') == std::string::npos)
                        encoded = '"' + replacement + '"';
                    else if (!EncodeReference(value, replacement, encoded))
                    { error = "New reference cannot be represented as an unquoted token"; return false; }
                    replacements.push_back({value.begin, value.end, std::move(encoded)});
                }
            }
            else if (kind == RenameKind::Reference && IsReferenceRecord(tokens, inComponent))
            {
                const auto& value = tokens.back();
                if (value.value != oldName) continue;
                std::string encoded;
                if (!EncodeReference(value, newName, encoded))
                { error = "New reference cannot be represented as an unquoted token"; return false; }
                replacements.push_back({value.begin, value.end, std::move(encoded)});
            }
        }
        if (inObject)
        { error = "Incomplete scene (missing END_OBJECT)"; return false; }

        updated = original;
        for (auto r = replacements.rbegin(); r != replacements.rend(); ++r)
            updated.replace(r->begin, r->end - r->begin, r->value);
        return true;
    }

    bool CollectSceneEdits(RenameKind kind, const std::string& oldName,
                           const std::string& newName, std::vector<SceneEdit>& edits)
    {
        std::error_code ec;
        const auto root = fs::canonical("./Assets", ec);
        if (ec || !fs::is_directory(root, ec) || ec)
            return Fail("Assets directory not found.");

        const auto assetRename = kind == RenameKind::Reference ?
            MakeAssetReferenceRename(root, oldName, newName) : AssetReferenceRename{};
        fs::recursive_directory_iterator it(root, ec), end;
        for (; !ec && it != end; it.increment(ec))
        {
            const auto path = it->path();
            const auto status = it->symlink_status(ec);
            if (ec) break;
            if (!fs::is_regular_file(status) || !IsSceneFile(path)) continue;
            std::string original, updated, error;
            if (!ReadScene(path, original)) return Fail("Cannot read " + path.string());
            if (!BuildSceneEdit(original, kind, oldName, newName, updated, error, assetRename))
                return Fail(error + ": " + path.string());
            if (updated != original)
            {
                auto temp = path;
                temp += ".class_rename.tmp";
                auto backup = path;
                backup += ".class_rename.bak";
                edits.push_back({path, temp, backup, std::move(updated)});
            }
        }
        if (ec) return Fail("Cannot scan Assets: " + ec.message());
        return true;
    }

    bool Occupied(const fs::path& path, std::error_code& ec)
    {
        ec.clear();
        const auto status = fs::symlink_status(path, ec);
        if (ec == std::errc::no_such_file_or_directory)
        { ec.clear(); return false; }
        return ec || status.type() != fs::file_type::not_found;
    }

    void RollbackSceneEdits(std::vector<SceneEdit>& edits)
    {
        for (auto e = edits.rbegin(); e != edits.rend(); ++e)
        {
            std::error_code ec;
            if (e->installed)
            {
                fs::remove(e->path, ec);
                if (ec)
                { std::cerr << "Recovery backup: " << e->backup << '\n'; continue; }
            }
            if (e->backed)
            {
                fs::rename(e->backup, e->path, ec);
                if (ec) std::cerr << "Recovery backup: " << e->backup << '\n';
            }
            if (e->staged)
            {
                ec.clear();
                fs::remove(e->temp, ec);
                if (ec) std::cerr << "Temporary file retained: " << e->temp << '\n';
            }
        }
    }

    bool CommitSceneEdits(std::vector<SceneEdit>& edits)
    {
        std::error_code ec;
        for (const auto& e : edits)
            if (Occupied(e.temp, ec) || Occupied(e.backup, ec))
                return Fail("Temporary or backup file already exists: " + e.path.string());

        auto abort = [&](const std::string& message)
        {
            RollbackSceneEdits(edits);
            return Fail(message);
        };
        for (auto& e : edits)
        {
            std::ofstream out(e.temp, std::ios::binary | std::ios::trunc);
            e.staged = true;
            out.write(e.content.data(), static_cast<std::streamsize>(e.content.size()));
            out.close();
            if (!out) return abort("Cannot stage " + e.path.string());
            const auto permissions = fs::status(e.path, ec).permissions();
            if (!ec) fs::permissions(e.temp, permissions, ec);
            if (ec) return abort("Cannot preserve permissions: " + e.path.string());
        }
        for (auto& e : edits)
        {
            fs::rename(e.path, e.backup, ec);
            if (ec) return abort("Cannot back up " + e.path.string());
            e.backed = true;
        }
        for (auto& e : edits)
        {
            if (Occupied(e.path, ec)) return abort("Destination occupied: " + e.path.string());
            fs::rename(e.temp, e.path, ec);
            if (ec) return abort("Cannot install " + e.path.string());
            e.installed = true;
            e.staged = false;
        }
        for (const auto& e : edits)
        {
            ec.clear();
            fs::remove(e.backup, ec);
            if (ec) std::cerr << "Recovery backup retained: " << e.backup << '\n';
            std::cout << "[Scene refactor] Updated: " << e.path << '\n';
        }
        return true;
    }

    bool RenameInScenes(RenameKind kind, const std::string& oldName, const std::string& newName)
    {
        if (oldName.empty() || oldName.find('\0') != std::string::npos ||
            newName.find('\0') != std::string::npos)
            return Fail("Invalid reference or class name.");
        if (kind == RenameKind::ComponentClass && (!IsIdentifier(oldName) || !IsIdentifier(newName)))
            return Fail("Invalid component class name.");
        if (oldName == newName) return true;
        std::vector<SceneEdit> edits;
        if (!CollectSceneEdits(kind, oldName, newName, edits)) return false;
        if (edits.empty())
            std::cout << "[Scene refactor] No saved references found for: " << oldName << '\n';
        else
            std::cout << "[Scene refactor] Updating " << edits.size() << " scene/backup file(s) for: " << oldName << '\n';
        return CommitSceneEdits(edits);
    }
}

RefactorEngine::RefactorEngine() {}
RefactorEngine::~RefactorEngine() {}

bool RefactorEngine::Init() { return Controller::Init(); }
update_status RefactorEngine::PreUpdate() { return Controller::PreUpdate(); }
update_status RefactorEngine::Update() { return Controller::Update(); }
update_status RefactorEngine::PostUpdate() { return Controller::PostUpdate(); }

bool RefactorEngine::RenameAllClassesFromScenes(std::string _oldName, std::string _newName)
{
    return RenameInScenes(RenameKind::ComponentClass, _oldName, _newName);
}

bool RefactorEngine::RenameReferenceFromScenes(std::string _oldName, std::string _newName)
{
    return RenameInScenes(RenameKind::Reference, _oldName, _newName);
}

bool RefactorEngine::CleanUp()
{
    return Controller::CleanUp();
}
