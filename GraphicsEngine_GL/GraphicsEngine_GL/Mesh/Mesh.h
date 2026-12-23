#pragma once

#include <cstddef>
#include <vector>
#include <glad/glad.h>

struct aiMesh;
struct aiNode;
struct aiScene;
class Animator;

class Mesh
{
public:
    static constexpr unsigned MaxBones = 48;

    Mesh() = default;
    ~Mesh() { Destroy(); }

    void SetData(const std::vector<float>& vertexData,
                 const std::vector<float>& texCoords,
                 const std::vector<unsigned int>& indices);
    void SetAttributes(const aiMesh& src);
    void Draw() const;

    static void DrawNode(const aiNode* node,
                         const Animator* animator,
                         const std::vector<Mesh*>& meshes,
                         const aiScene& scene,
                         int nodeLoc, int countLoc, int bonesLoc);

    static void DrawCpu(const aiNode* node, const Animator& animator,
                        const std::vector<Mesh*>& meshes, const aiScene& scene, bool trace);
    void DrawWireframe() const;
    void Destroy();

    std::size_t GetVertexCount() const { return vertexCount; }
    std::size_t GetIndexCount() const { return indexCount; }

private:
    void SetupMesh();
    void ReleaseBuffers();

    unsigned int VAO = 0, VBO = 0, EBO = 0, TBO = 0;
    unsigned int cpuVao = 0, cpuBuffer = 0;
    unsigned int attributeBuffer = 0;
    std::vector<float> vertices;
    std::vector<float> texCoords;
    std::vector<unsigned int> inds;
    std::size_t vertexCount = 0;
    std::size_t indexCount = 0;
};
