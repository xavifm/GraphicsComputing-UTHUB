#include "Model.h"
#include "../Mesh/Mesh.h"
#include <assimp/include/assimp/Importer.hpp>
#include <iostream>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <vector>
#include <cstring>
#include <filesystem>

#include "Object/GameObject/GameObject.h"

Model::Model() : _totalTriangles(0), _totalVertices(0) 
{
}

Model::~Model() 
{
    Destroy(); 
}

bool Model::LoadEmptyModel()
{
    for (Mesh* mesh : _mesh_list)
    {
        delete mesh;
    }

    _mesh_list.clear();

    _totalVertices = 0;
    _totalTriangles = 0;
    _texture_attached = 0;

    return true;
}

bool Model::LoadModel(
    const std::string& fileName,
    const std::string& textureName)
{
    Destroy();

    std::string fullPathModel = "./Assets/" + fileName;

    FileName = fileName;

    _scene = _importer.ReadFile(
        fullPathModel,
        aiProcess_Triangulate |
        aiProcess_GenSmoothNormals |
        aiProcess_LimitBoneWeights |
        aiProcess_FlipUVs
    );

    if (!_scene ||
        !_scene->mRootNode ||
        (_scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE))
    {
        std::cerr << "[Assimp] "
                  << _importer.GetErrorString()
                  << std::endl;

        return false;
    }

    for (unsigned int m = 0; m < _scene->mNumMeshes; m++)
    {
        const aiMesh* source = _scene->mMeshes[m];

        std::cout << "[Model] Mesh: " << m
          << " | Bones: " << source->mNumBones
          << std::endl;

        std::vector<unsigned int> indices;
        std::vector<float> finalVertices;
        std::vector<float> finalTexCoords;

        for (unsigned int i = 0; i < source->mNumVertices; i++)
        {
            finalVertices.push_back(source->mVertices[i].x);
            finalVertices.push_back(source->mVertices[i].y);
            finalVertices.push_back(source->mVertices[i].z);

            if (source->HasTextureCoords(0))
            {
                finalTexCoords.push_back(
                    source->mTextureCoords[0][i].x
                );

                finalTexCoords.push_back(
                    source->mTextureCoords[0][i].y
                );
            }
            else
            {
                finalTexCoords.push_back(0.0f);
                finalTexCoords.push_back(0.0f);
            }
        }

        for (unsigned int i = 0;
             i < source->mNumFaces; i++)
        {
            const aiFace& face = source->mFaces[i];

            if (face.mNumIndices != 3)
                continue;

            for (unsigned int j = 0; j < 3; j++)
            {
                indices.push_back(face.mIndices[j]);
            }
        }

        Mesh* mesh = new Mesh();

        mesh->SetData(
            finalVertices,
            finalTexCoords,
            indices
        );

        _mesh_list.push_back(mesh);
    }

    CalcNumVerticesTriangles();

    _texture_attached = SetupTexture(textureName);

    std::cout << "[Model] Loaded " << fileName
              << " with " << _totalVertices << " vertices and "
              << _totalTriangles << " triangles."
              << std::endl;

    std::cout << "[Model] Animations: "
              << _scene->mNumAnimations
              << std::endl;

    return true;
}

void Model::Draw(unsigned int program) const
{
    if (_texture_attached)
        _texture_attached->Bind();

    Animator* animator =
        GetAttachedGameObject()->GetComponent<Animator>();

    const GLint useAnimationLoc =
        glGetUniformLocation(program, "useAnimation");

    if (animator && _scene && _scene->mRootNode &&
        animator->IsBoundTo(*this))
    {
        glUniform1i(useAnimationLoc, GL_TRUE);

        Mesh::DrawNode(
            _scene->mRootNode,
            animator,
            _mesh_list,
            glGetUniformLocation(program, "nodeTransform")
        );

        glUniform1i(useAnimationLoc, GL_FALSE);
    }
    else
    {
        glUniform1i(useAnimationLoc, GL_FALSE);

        for (auto* mesh : _mesh_list)
            if (mesh)
                mesh->Draw();
    }

    if (_texture_attached)
        _texture_attached->Unbind();
}

void Model::CalcNumVerticesTriangles()
{
    _totalVertices = 0;
    _totalTriangles = 0;

    for (auto* mesh : _mesh_list)
    {
        _totalVertices += (unsigned int)mesh->GetVertexCount();
        _totalTriangles += (unsigned int)mesh->GetIndexCount() / 3;
    }
}

void Model::Destroy()
{
    for (auto* mesh : _mesh_list)
    {
        if (mesh)
        {
            mesh->Destroy();
            delete mesh;
        }
    }
    _mesh_list.clear();

    _totalTriangles = 0;
    _totalVertices = 0;
}

std::unique_ptr<Texture> Model::SetupTexture(const std::string& textureName)
{
    if (textureName.empty())
        return nullptr;

    auto result = std::make_unique<Texture>(textureName);

    if (!result->IsValid())
        return nullptr;

    TextureName = textureName;

    return result;
}

void Model::Update()
{
    Component::Update();

    Draw(program->GetProgramId());
}
