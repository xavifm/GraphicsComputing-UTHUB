#pragma once
#include <vector>
#include <glad/glad.h>
#include <iostream>

#include "Animator.h"

class Mesh
{
public:
    Mesh() : VAO(0), VBO(0), EBO(0) {}
    ~Mesh() { Destroy(); }

    void SetData(const std::vector<float>& vertexData, const std::vector<float>& texCoords, const std::vector<unsigned int>& indices);
    void Draw() const;

    static void DrawNode(const aiNode* node, const Animator* animator, const std::vector<Mesh*>& meshes, int nodeTransformLoc);

    void DrawWireframe() const;

    void Destroy();

    size_t GetVertexCount() const { return vertexCount; }
    size_t GetIndexCount()  const { return indexCount; }

private:
    void SetupMesh();

    unsigned int VAO, VBO, EBO, TBO;
    std::vector<float> vertices;
    std::vector<float> texCoords;
    std::vector<unsigned int> inds;

    size_t vertexCount = 0;
    size_t indexCount = 0;
};
