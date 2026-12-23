#include "Mesh.h"

void Mesh::SetData(const std::vector<float>& vertexData, const std::vector<float>& texCoords, const std::vector<unsigned int>& indices)
{
    vertices = vertexData;
    this->texCoords = texCoords;
    inds = indices;
    vertexCount = vertexData.size() / 3;
    indexCount = indices.size();

    SetupMesh();
}

void Mesh::SetupMesh()
{
    if (VAO) glDeleteVertexArrays(1, &VAO);
    if (VBO) glDeleteBuffers(1, &VBO);
    if (EBO) glDeleteBuffers(1, &EBO);
    if (TBO) glDeleteBuffers(1, &TBO);

    glGenVertexArrays(1, &VAO);
    glGenBuffers(1, &VBO);
    glGenBuffers(1, &EBO);
    glGenBuffers(1, &TBO);

    glBindVertexArray(VAO);

    glBindBuffer(GL_ARRAY_BUFFER, VBO);
    glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(float), vertices.data(), GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, EBO);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, inds.size() * sizeof(unsigned int), inds.data(), GL_STATIC_DRAW);

    glVertexAttribPointer(
        0,
        3,
        GL_FLOAT,
        GL_FALSE,
        3 * sizeof(float),
        (void*)0
    );
    glEnableVertexAttribArray(0);

    glBindBuffer(GL_ARRAY_BUFFER, TBO);
    glBufferData(GL_ARRAY_BUFFER, texCoords.size() * sizeof(float), texCoords.data(), GL_STATIC_DRAW);
    glVertexAttribPointer(
        1,
        2,
        GL_FLOAT,
        GL_FALSE,
        2 * sizeof(float),
        (void*)0
    );
    glEnableVertexAttribArray(1);

    glBindVertexArray(0);
}

void Mesh::DrawNode(
    const aiNode* node,
    const Animator* animator,
    const std::vector<Mesh*>& meshes,
    int nodeTransformLoc)
{
    if (!node || !animator)
        return;

    if (node->mNumMeshes > 0)
    {
        const Mat4x4 transform =
            animator->GetNodeTransform(node);

        glUniformMatrix4fv(
            nodeTransformLoc,
            1,
            GL_FALSE,
            &transform.m[0][0]
        );

        for (unsigned int i = 0; i < node->mNumMeshes; ++i)
        {
            const unsigned int index = node->mMeshes[i];

            if (index >= meshes.size())
                continue;

            Mesh* mesh = meshes[index];

            if (mesh)
                mesh->Draw();
        }
    }

    for (unsigned int i = 0; i < node->mNumChildren; ++i)
    {
        DrawNode(
            node->mChildren[i],
            animator,
            meshes,
            nodeTransformLoc
        );
    }
}

void Mesh::Draw() const
{
    glBindVertexArray(VAO);
    glDrawElements(GL_TRIANGLES, (GLsizei)inds.size(), GL_UNSIGNED_INT, 0);
    glBindVertexArray(0);
}

void Mesh::DrawWireframe() const
{
    glBindVertexArray(VAO);
    glDrawElements(GL_LINES, (GLsizei)inds.size(), GL_UNSIGNED_INT, 0);
    glBindVertexArray(0);
}

void Mesh::Destroy()
{
    if (VAO) glDeleteVertexArrays(1, &VAO);
    if (VBO) glDeleteBuffers(1, &VBO);
    if (EBO) glDeleteBuffers(1, &EBO);
    if (TBO) glDeleteBuffers(1, &TBO);

    VAO = 0;
    VBO = 0;
    EBO = 0;
    TBO = 0;

    vertices.clear();
    texCoords.clear();
    inds.clear();
}
