#include "Mesh.h"
#include "../Animator/Animator.h"
#include <assimp/scene.h>
#include <cstddef>
#include <cmath>
#include <stdexcept>

namespace {
struct Attributes {
    GLfloat normal[3] = {0,1,0};
    GLint ids[4] = {};
    GLfloat weights[4] = {};
};
}

void Mesh::SetData(const std::vector<float>& positions,
                   const std::vector<float>& uv,
                   const std::vector<unsigned int>& indices)
{
    vertices = positions;
    texCoords = uv;
    inds = indices;
    vertexCount = vertices.size()/3;
    indexCount = inds.size();
    SetupMesh();
}

void Mesh::SetupMesh()
{
    ReleaseBuffers();
    glGenVertexArrays(1,&VAO);
    glBindVertexArray(VAO);
    glGenBuffers(1,&VBO);
    glBindBuffer(GL_ARRAY_BUFFER,VBO);
    glBufferData(GL_ARRAY_BUFFER,vertices.size()*sizeof(float),vertices.data(),GL_STATIC_DRAW);
    glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,0,nullptr);
    glEnableVertexAttribArray(0);
    glGenBuffers(1,&EBO);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,EBO);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,inds.size()*sizeof(unsigned int),inds.data(),GL_STATIC_DRAW);
    glGenBuffers(1,&TBO);
    glBindBuffer(GL_ARRAY_BUFFER,TBO);
    glBufferData(GL_ARRAY_BUFFER,texCoords.size()*sizeof(float),texCoords.data(),GL_STATIC_DRAW);
    glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,0,nullptr);
    glEnableVertexAttribArray(1);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER,0);
}

void Mesh::SetAttributes(const aiMesh& src)
{
    if (src.mNumBones>MaxBones || src.mNumVertices!=vertices.size()/3)
        throw std::invalid_argument("Mesh: invalid vertex or bone count");
    std::vector<Attributes> data(src.mNumVertices);
    if (src.HasNormals())
        for (unsigned v=0; v<src.mNumVertices; ++v)
        {
            const auto& n=src.mNormals[v];
            data[v].normal[0]=n.x;
            data[v].normal[1]=n.y;
            data[v].normal[2]=n.z;
        }

    for (unsigned b=0;b<src.mNumBones;++b)
    {
        const auto& bone=*src.mBones[b];
        for (unsigned j=0;j<bone.mNumWeights;++j)
        {
            const auto& w=bone.mWeights[j];
            if (w.mVertexId>=data.size() || !std::isfinite(w.mWeight) || w.mWeight<=0) continue;
            auto& a=data[w.mVertexId];
            int slot=0;

            for(int k=1;k<4;++k)
                if(a.weights[k]<a.weights[slot]) slot=k;

            if(w.mWeight>a.weights[slot])
            {
                a.ids[slot]=static_cast<GLint>(b);
                a.weights[slot]=w.mWeight;
            }
        }
    }

    glBindVertexArray(VAO);
    if (!attributeBuffer) glGenBuffers(1,&attributeBuffer);
    glBindBuffer(GL_ARRAY_BUFFER,attributeBuffer);
    glBufferData(GL_ARRAY_BUFFER,data.size()*sizeof(Attributes),data.data(),GL_STATIC_DRAW);
    glVertexAttribPointer(2,3,GL_FLOAT,GL_FALSE,sizeof(Attributes),nullptr);
    glVertexAttribIPointer(3,4,GL_INT,sizeof(Attributes),
                           reinterpret_cast<void*>(offsetof(Attributes,ids)));
    glVertexAttribPointer(4,4,GL_FLOAT,GL_FALSE,sizeof(Attributes),
                          reinterpret_cast<void*>(offsetof(Attributes,weights)));
    for(unsigned i=2;i<=4;++i) glEnableVertexAttribArray(i);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER,0);
}

void Mesh::DrawNode(const aiNode* node, const Animator* animator, const std::vector<Mesh*>& meshes, const aiScene& scene, int nodeLoc, int countLoc, int bonesLoc)
{
    if (!node || !animator) return;

    if (node->mNumMeshes)
    {
        const auto transform=animator->GetNodeTransform(node);
        glUniformMatrix4fv(nodeLoc,1,GL_FALSE,&transform.m[0][0]);
        for(unsigned j=0;j<node->mNumMeshes;++j)
        {
            unsigned i=node->mMeshes[j];
            if (i>=meshes.size() || i>=scene.mNumMeshes || !meshes[i]) continue;
            const auto palette=animator->GetBoneMatrices(scene.mMeshes[i],node);
            if (palette.size()>MaxBones) throw std::length_error("Mesh: too many bones");
            glUniform1i(countLoc,static_cast<GLint>(palette.size()));

            if (!palette.empty())
            {
                GLfloat packed[MaxBones*16];
                unsigned k=0;
                for(const auto& matrix:palette)
                    for(int col=0;col<4;++col)
                        for(int row=0;row<4;++row)
                            packed[k++]=matrix.m[col][row];
                glUniformMatrix4fv(bonesLoc,static_cast<GLsizei>(palette.size()),GL_FALSE,packed);
            }
            meshes[i]->Draw();
        }
    }
    for(unsigned i=0;i<node->mNumChildren;++i)
        DrawNode(node->mChildren[i],animator,meshes,scene,nodeLoc,countLoc,bonesLoc);
}

void Mesh::Draw() const
{
    glBindVertexArray(VAO);
    glDrawElements(GL_TRIANGLES,static_cast<GLsizei>(inds.size()),GL_UNSIGNED_INT,nullptr);
    glBindVertexArray(0);
}

void Mesh::DrawWireframe() const
{
    glBindVertexArray(VAO);
    glDrawElements(GL_LINES,static_cast<GLsizei>(inds.size()),GL_UNSIGNED_INT,nullptr);
    glBindVertexArray(0);
}

void Mesh::ReleaseBuffers()
{
    if(cpuVao) glDeleteVertexArrays(1,&cpuVao);
    if(cpuBuffer) glDeleteBuffers(1,&cpuBuffer);
    cpuVao=cpuBuffer=0;
    if(VAO) glDeleteVertexArrays(1,&VAO);
    if(VBO) glDeleteBuffers(1,&VBO);
    if(EBO) glDeleteBuffers(1,&EBO);
    if(TBO) glDeleteBuffers(1,&TBO);
    if(attributeBuffer) glDeleteBuffers(1,&attributeBuffer);
    VAO=VBO=EBO=TBO=attributeBuffer=0;
}

void Mesh::Destroy()
{
    ReleaseBuffers();
    vertices.clear();
    texCoords.clear();
    inds.clear();
    vertexCount=indexCount=0;
}

#include "CpuSkin.h"
#include <iostream>

void Mesh::DrawCpu(const aiNode* node, const Animator& animator, const std::vector<Mesh*>& meshes, const aiScene& scene, bool trace)
{
    if(!node) return;

    for(unsigned j=0;j<node->mNumMeshes;++j)
    {
        unsigned i=node->mMeshes[j];
        if(i>=scene.mNumMeshes || i>=meshes.size() || !meshes[i]) continue;
        auto& mesh=*meshes[i];
        const auto& src=*scene.mMeshes[i];
        const auto pose=cpu_skin::evaluate(src,animator.GetNodeTransform(node),
                                           animator.GetBoneMatrices(&src,node));
        if(trace)
        {
            double sample=0;
            for(unsigned k=0;k<pose.size();++k)
                sample+=pose[k].p[0]+2.0*pose[k].p[1]+3.0*pose[k].p[2];
            std::cerr<<"[Skin] mesh="<<i<<" bones="<<src.mNumBones
                     <<" vertices="<<pose.size()<<" pose="<<std::to_string(sample)<<'\n';
        }

        if(!mesh.cpuVao)
        {
            glGenVertexArrays(1,&mesh.cpuVao);
            glGenBuffers(1,&mesh.cpuBuffer);
            glBindVertexArray(mesh.cpuVao);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,mesh.EBO);
            glBindBuffer(GL_ARRAY_BUFFER,mesh.TBO);
            glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,0,nullptr);
            glEnableVertexAttribArray(1);
            glBindBuffer(GL_ARRAY_BUFFER,mesh.cpuBuffer);
            glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(cpu_skin::Vertex),nullptr);
            glVertexAttribPointer(2,3,GL_FLOAT,GL_FALSE,sizeof(cpu_skin::Vertex),
                                  reinterpret_cast<void*>(offsetof(cpu_skin::Vertex,n)));
            glEnableVertexAttribArray(0);
            glEnableVertexAttribArray(2);
        }

        glBindVertexArray(mesh.cpuVao);
        glBindBuffer(GL_ARRAY_BUFFER,mesh.cpuBuffer);
        glBufferData(GL_ARRAY_BUFFER,pose.size()*sizeof(cpu_skin::Vertex),pose.data(),GL_STREAM_DRAW);
        glDrawElements(GL_TRIANGLES,static_cast<GLsizei>(mesh.inds.size()),GL_UNSIGNED_INT,nullptr);
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER,0);
    }

    for(unsigned j=0;j<node->mNumChildren;++j)
        DrawCpu(node->mChildren[j],animator,meshes,scene,trace);
}
