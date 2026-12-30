#include "Model.h"
#include "../Mesh/Mesh.h"
#include "../Animator/Animator.h"
#include "Object/GameObject/GameObject.h"
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <iostream>
#include <memory>
#include <vector>

Model::Model() : _totalTriangles(0), _totalVertices(0) {}
Model::~Model() { Destroy(); }

bool Model::LoadEmptyModel()
{
    Destroy();
    return true;
}

bool Model::LoadModel(const std::string& fileName, const std::string& textureName)
{
    Destroy();
    FileName=fileName;
    _scene = _importer.ReadFile("./Assets/"+fileName,
        aiProcess_Triangulate | aiProcess_GenSmoothNormals |
        aiProcess_LimitBoneWeights | aiProcess_FlipUVs);

    if (!_scene || !_scene->mRootNode || (_scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE))
    {
        std::cerr << "[Assimp] " << fileName << " " << _importer.GetErrorString() << '\n';
        Destroy();
        return false;
    }

    for (unsigned m = 0 ; m < _scene->mNumMeshes; ++m)
    {
        const auto& src=*_scene->mMeshes[m];
        std::cout << "[Model] " << fileName << " mesh " << m << " bones " << src.mNumBones << '\n';

        if (src.mNumBones>Mesh::MaxBones)
        {
            std::cerr << "Mesh exceeds shader limit of " << Mesh::MaxBones << " bones\n";
            Destroy();
            return false;
        }

        std::vector<float> positions,uv;
        std::vector<unsigned> indices;
        for(unsigned i=0;i<src.mNumVertices;++i)
        {
            const auto& v=src.mVertices[i];
            positions.push_back(v.x);
            positions.push_back(v.y);
            positions.push_back(v.z);
            uv.push_back(src.HasTextureCoords(0)?src.mTextureCoords[0][i].x:0.f);
            uv.push_back(src.HasTextureCoords(0)?src.mTextureCoords[0][i].y:0.f);
        }

        for(unsigned f=0;f<src.mNumFaces;++f)
        {
            const auto& face=src.mFaces[f];
            if(face.mNumIndices==3)
                indices.insert(indices.end(),face.mIndices,face.mIndices+3);
        }

        auto mesh = std::make_unique<Mesh>();

        mesh->SetData(positions,uv,indices);
        mesh->SetAttributes(src);
        _mesh_list.push_back(mesh.get());

        mesh.release();
    }

    CalcNumVerticesTriangles();
    _texture_attached=SetupTexture(textureName);

    std::cout << "[Model] " << fileName << " animations " << _scene->mNumAnimations << '\n';
    return true;
}

void Model::Draw(unsigned int program) const
{
    auto* object=GetAttachedGameObject();
    auto* animator=object?object->GetComponent<Animator>():nullptr;
    const bool trace=(_scene && _scene->mNumAnimations) &&
        (skinDrawCounter++ % 17 == 0) && skinDrawCounter<=340;
    GLint active=0;
    glGetIntegerv(GL_CURRENT_PROGRAM,&active);
    if(!active) {
        if(trace) std::cerr<<"[Skin] "<<FileName<<" no active shader\n";
        return;
    }
    const GLint enabled=glGetUniformLocation(active,"useAnimation");
    const GLint node=glGetUniformLocation(active,"nodeTransform");
    const GLint count=glGetUniformLocation(active,"boneCount");
    const GLint bones=glGetUniformLocation(active,"bones[0]");
    const bool ready=animator && _scene && _scene->mRootNode && animator->IsBoundTo(*this);
    const bool gpu=enabled>=0 && node>=0 && count>=0 && bones>=0;
    const bool animated=ready && gpu && !debugCpuSkinning;

    if (_texture_attached) _texture_attached->Bind();
    glUniform1i(enabled,animated?GL_TRUE:GL_FALSE);

    if(animated)
        Mesh::DrawNode(_scene->mRootNode,animator,_mesh_list,*_scene,node,count,bones);
    else if(ready)
        Mesh::DrawCpu(_scene->mRootNode,*animator,_mesh_list,*_scene,trace);
    else
        for(auto* mesh:_mesh_list) if(mesh) mesh->Draw();

    glUniform1i(count,0);
    glUniform1i(enabled,GL_FALSE);
    if (_texture_attached) _texture_attached->Unbind();
}

void Model::CalcNumVerticesTriangles()
{
    _totalTriangles=_totalVertices=0;

    for(auto* mesh:_mesh_list)
    {
        _totalVertices+=static_cast<unsigned>(mesh->GetVertexCount());
        _totalTriangles+=static_cast<unsigned>(mesh->GetIndexCount()/3);
    }
}

void Model::Destroy()
{
    ++sceneRevision;
    _scene=nullptr;
    _importer.FreeScene();

    for(auto* mesh:_mesh_list)
        delete mesh;

    _mesh_list.clear();
    _texture_attached.reset();
    _totalTriangles=_totalVertices=0;
}

std::unique_ptr<Texture> Model::SetupTexture(const std::string& textureName)
{
    if(textureName.empty()) return nullptr;
    auto result=std::make_unique<Texture>(textureName);
    if(!result->IsValid()) return nullptr;
    TextureName=textureName;
    return result;
}

void Model::Update()
{
    Component::Update();
    Draw(program->GetProgramId());
}
