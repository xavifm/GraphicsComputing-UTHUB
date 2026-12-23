#pragma once

#include "Parameters/Mathx.h"
#include "Component/SerializableComponent.h"

#include <assimp/scene.h>
#include <assimp/anim.h>

#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>

class Model;

class Animator
    : public SerializableComponent<Animator>
{
public:
    Animator();
    ~Animator() override;

    bool animatorEnabled = true;
    bool playOnStart = true;
    bool loop = true;

    int animationIndex = 0;
    float speed = 1.0f;

    void Bind(Model& model);
    void Unbind();

    void Play(unsigned int index);
    void Pause();
    void Resume();
    void Stop();

    void SetSpeed(float value);

    bool IsBoundTo(const Model& model) const;

    [[nodiscard]] bool IsPlaying() const;
    [[nodiscard]] unsigned int GetAnimationCount() const;

    [[nodiscard]] const char* GetTypeName() const override
    {
        return "Animator";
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

    // Use one overload per frame, not both.
    void Update();
    void Update(float deltaTime);

    [[nodiscard]] Mat4x4 GetNodeTransform(
        const aiNode* node
    ) const;

    [[nodiscard]] std::vector<Mat4x4> GetBoneMatrices(
        const aiMesh* mesh,
        const aiNode* meshNode
    ) const;

private:
    using Clock = std::chrono::steady_clock;

    Model* ownerModel = nullptr;

    const aiScene* scene = nullptr;
    const aiAnimation* currentAnimation = nullptr;

    double currentTime = 0.0;
    bool playing = false;

    Clock::time_point lastUpdate = Clock::now();

    std::unordered_map<std::string, const aiNodeAnim*>
        channels;

    std::unordered_map<const aiNode*, Mat4x4>
        globalTransforms;

    std::unordered_map<std::string, const aiNode*>
        nodesByName;

    void ReadHierarchy(
        const aiNode* node,
        const Mat4x4& parent
    );

    Mat4x4 Interpolate(
        const aiNode* node,
        const aiNodeAnim* channel
    ) const;

    template<class Self, class Visitor>
    static void VisitFields(Self& self, Visitor& visitor)
    {
        visitor("Enabled", self.animatorEnabled);
        visitor("Play On Start", self.playOnStart);
        visitor("Loop", self.loop);
        visitor("Animation Index", self.animationIndex);
        visitor("Speed", self.speed);
    }
};
