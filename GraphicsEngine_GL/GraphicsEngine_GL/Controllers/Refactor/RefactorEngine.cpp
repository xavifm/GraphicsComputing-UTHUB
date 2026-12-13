#include "RefactorEngine.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <regex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

RefactorEngine::RefactorEngine() {}
RefactorEngine::~RefactorEngine() {}

bool RefactorEngine::Init() { return Controller::Init(); }
update_status RefactorEngine::PreUpdate() { return Controller::PreUpdate(); }
update_status RefactorEngine::Update() { return Controller::Update(); }
update_status RefactorEngine::PostUpdate() { return Controller::PostUpdate(); }

bool RefactorEngine::RenameAllClassesFromScenes(std::string _oldName, std::string _newName)
{
    namespace fs = std::filesystem;
    auto fail = [](const std::string& msg) {
        std::cerr << "[Scene class rename] " << msg << '\n';
        return false;
    };
    static const std::regex identifier("[A-Za-z_][A-Za-z_0-9]*");
    if (!std::regex_match(_oldName, identifier) || !std::regex_match(_newName, identifier))
        return fail("Invalid component class name.");
    if (_oldName == _newName) return true;

    auto lower = [](std::string value) {
        for (char& c : value)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return value;
    };
    auto whitespace = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
    };
    auto trim = [&](std::string_view value) {
        while (!value.empty() && whitespace(value.front())) value.remove_prefix(1);
        while (!value.empty() && whitespace(value.back())) value.remove_suffix(1);
        return value;
    };

    struct Edit {
        fs::path path, temp, backup;
        std::string content;
        bool staged = false, backed = false, installed = false;
    };
    std::vector<Edit> edits;
    std::error_code ec;
    const auto root = fs::canonical("./Assets", ec);
    if (ec || !fs::is_directory(root, ec) || ec) return fail("Assets directory not found.");

    fs::recursive_directory_iterator it(root, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto path = it->path();
        const auto status = it->symlink_status(ec);
        if (ec) break;
        if (!fs::is_regular_file(status)) continue;

        const std::string extension = lower(path.extension().string());
        if (extension != ".sav" && extension != ".mapbck") continue;

        std::ifstream in(path, std::ios::binary);
        if (!in) return fail("Cannot open " + path.string());
        const std::string original((std::istreambuf_iterator<char>(in)), {});
        if (in.bad()) return fail("Cannot read " + path.string());
        in.close();
        const std::size_t bom = original.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        const std::string_view text(original);

        std::size_t first = bom;
        while (first < original.size() && whitespace(original[first])) ++first;
        if (first == original.size()) continue;
        const auto firstEnd = original.find('\n', first);
        if (trim(text.substr(first, firstEnd == std::string::npos ? std::string::npos : firstEnd-first)) != "OBJECT GAMEOBJECT") {
            return fail("Unsupported scene format: " + path.string());
        }
        if (original.find('\0') != std::string::npos)
            return fail("Binary data in scene: " + path.string());

        struct Replacement { std::size_t start, length; };
        std::vector<Replacement> replacements;
        bool insideObject = false;
        bool insideQuoted = false;
        bool escaped = false;
        std::size_t lineStart = bom;
        while (lineStart < original.size()) {
            const auto nl = original.find('\n', lineStart);
            const auto lineEnd = nl == std::string::npos ? original.size() : nl;
            const auto line = text.substr(lineStart, lineEnd-lineStart);
            if (!insideQuoted) {
                const auto record = trim(line);
                if (record == "OBJECT GAMEOBJECT") {
                    if (insideObject) return fail("Nested OBJECT record: " + path.string());
                    insideObject = true;
                } else if (record == "END_OBJECT") {
                    if (!insideObject) return fail("Unexpected END_OBJECT: " + path.string());
                    insideObject = false;
                } else if (insideObject) {
                    std::size_t p = 0;
                    while (p < line.size() && whitespace(line[p])) ++p;
                    const auto keyStart = p;
                    while (p < line.size() && !whitespace(line[p])) ++p;
                    if (line.substr(keyStart, p-keyStart) == "COMPONENT") {
                        while (p < line.size() && whitespace(line[p])) ++p;
                        const auto typeStart = p;
                        while (p < line.size() && !whitespace(line[p])) ++p;
                        const auto type = line.substr(typeStart, p-typeStart);
                        if (trim(line.substr(p)).empty() && type == _oldName)
                            replacements.push_back({lineStart + typeStart, type.size()});
                    }
                }
            }
            bool tokenStart = !insideQuoted;
            for (std::size_t p = lineStart; p < (nl == std::string::npos ? lineEnd : lineEnd+1); ++p) {
                const char c = original[p];
                if (insideQuoted) {
                    if (escaped) escaped = false;
                    else if (c == '\\') escaped = true;
                    else if (c == '"') { insideQuoted = false; tokenStart = false; }
                } else if (c == '"' && tokenStart) {
                    insideQuoted = true;
                    escaped = false;
                } else {
                    tokenStart = whitespace(c);
                }
            }
            lineStart = nl == std::string::npos ? original.size() : nl+1;
        }
        if (insideObject || insideQuoted)
            return fail("Incomplete scene or quoted value: " + path.string());
        if (replacements.empty()) continue;
        std::string updated = original;
        for (auto r = replacements.rbegin(); r != replacements.rend(); ++r)
            updated.replace(r->start, r->length, _newName);
        edits.push_back({path, path.string()+".class_rename.tmp", path.string()+".class_rename.bak", std::move(updated)});
    }
    if (ec) return fail("Cannot scan Assets: " + ec.message());

    auto occupied = [](const fs::path& path, std::error_code& err) {
        const auto s = fs::symlink_status(path, err);
        if (err == std::errc::no_such_file_or_directory) { err.clear(); return false; }
        return err || s.type() != fs::file_type::not_found;
    };
    for (const auto& e : edits)
        if (occupied(e.temp, ec) || occupied(e.backup, ec)) return fail("Temporary or backup file already exists: " + e.path.string());
    auto rollback = [&]() {
        for (auto e = edits.rbegin(); e != edits.rend(); ++e) {
            std::error_code err;
            if (e->installed) {
                fs::remove(e->path, err);
                if (err) { std::cerr << "Recovery backup: " << e->backup << '\n'; continue; }
            }
            if (e->backed) {
                fs::rename(e->backup, e->path, err);
                if (err) std::cerr << "Recovery backup: " << e->backup << '\n';
            }
            if (e->staged) { err.clear(); fs::remove(e->temp, err); }
        }
    };
    for (auto& e : edits) {
        std::ofstream out(e.temp, std::ios::binary | std::ios::trunc);
        e.staged = true;
        out.write(e.content.data(), static_cast<std::streamsize>(e.content.size()));
        out.close();
        if (!out) { rollback(); return fail("Cannot stage " + e.path.string()); }
        const auto permissions = fs::status(e.path, ec).permissions();
        if (!ec) fs::permissions(e.temp, permissions, ec);
        if (ec) { rollback(); return fail("Cannot preserve permissions: " + e.path.string()); }
    }
    for (auto& e : edits) {
        fs::rename(e.path, e.backup, ec);
        if (ec) { rollback(); return fail("Cannot back up " + e.path.string()); }
        e.backed = true;
    }
    for (auto& e : edits) {
        if (occupied(e.path, ec)) { rollback(); return fail("Destination occupied: " + e.path.string()); }
        fs::rename(e.temp, e.path, ec);
        if (ec) { rollback(); return fail("Cannot install " + e.path.string()); }
        e.installed = true;
        e.staged = false;
    }
    for (const auto& e : edits) {
        ec.clear();
        fs::remove(e.backup, ec);
        if (ec) std::cerr << "Recovery backup retained: " << e.backup << '\n';
        std::cout << "[Scene class rename] Updated: " << e.path << '\n';
    }
    return true;
}

bool RefactorEngine::CleanUp()
{
    return Controller::CleanUp();
}
