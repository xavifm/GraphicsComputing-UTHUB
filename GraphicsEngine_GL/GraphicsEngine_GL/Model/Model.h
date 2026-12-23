#pragma once
#include <memory>
#include <string>
#include <vector>
#include "../Mesh/Mesh.h"
#include "../Parameters/Globals.h"
#include "../Texture/Texture.h"
#include "Component/SerializableComponent.h"
#include <assimp/include/assimp/scene.h>
#include <assimp/include/assimp/anim.h>
#include <assimp/include/assimp/postprocess.h>
#include <assimp/include/assimp/mesh.h>

#include "Animator.h"
#include "assimp/Importer.hpp"

class Mesh;

namespace model {
    class Model;
}

class Model : public SerializableComponent<Model>
{
public:
    Model();
    ~Model();

    [[nodiscard]] const char* GetTypeName() const override
    {
        return "Model";
    }

    template<class Visitor>
    void Fields(Visitor& visitor)
    {
        VisitFields(*this, visitor);
    }

    template<class Visitor>
    void Fields(Visitor& visitor) const
    {
        VisitFields(*this, visitor);
    }

    bool LoadEmptyModel();
    bool LoadModel(const std::string& fileName, const std::string& textureName = "");
    void Draw(unsigned int program) const;

    bool ModelIsLoaded = false;

    void CalcNumVerticesTriangles();
    unsigned int GetTotalTriangles() const { return _totalTriangles; }
    unsigned int GetTotalVertices() const { return _totalVertices; }

    void Destroy() override;

    std::unique_ptr<Texture> SetupTexture(const std::string &textureName);

    void SetPosition(const Vector3D& newPos);
    Vector3D GetPosition() const;

    void SetScale(const Vector3D& newScale);
    Vector3D GetScale() const;
    const aiScene* GetScene() { return _scene; };

    std::vector<Mesh*> _mesh_list;

    std::unique_ptr<Texture> _texture_attached;

    void Update() override;

    std::string FileName;
    std::string TextureName;

private:
    std::vector<unsigned int> _textures;
    unsigned int _totalTriangles, _totalVertices;
    const aiScene* _scene = nullptr;
    Assimp::Importer _importer;

    template<class Self, class Visitor>
    static void VisitFields(Self& self, Visitor& visitor)
    {
        visitor("FileName", self.FileName);
        visitor("TextureName", self.TextureName);
    }
};
