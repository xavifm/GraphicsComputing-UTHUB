#include "Animator.h"
#include "../Model/Model.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>

#include "Object/GameObject/GameObject.h"

namespace
{
    Mat4x4 ToMath(const aiMatrix4x4& a)
    {
        Mat4x4 result;

        result.m[0][0] = a.a1;
        result.m[0][1] = a.b1;
        result.m[0][2] = a.c1;
        result.m[0][3] = a.d1;

        result.m[1][0] = a.a2;
        result.m[1][1] = a.b2;
        result.m[1][2] = a.c2;
        result.m[1][3] = a.d2;

        result.m[2][0] = a.a3;
        result.m[2][1] = a.b3;
        result.m[2][2] = a.c3;
        result.m[2][3] = a.d3;

        result.m[3][0] = a.a4;
        result.m[3][1] = a.b4;
        result.m[3][2] = a.c4;
        result.m[3][3] = a.d4;

        return result;
    }

    Vector3D ToMath(const aiVector3D& v)
    {
        return Vector3D(v.x, v.y, v.z);
    }

    Quaternion Normalize(const Quaternion& q)
    {
        const double magnitude = std::sqrt(
            double(q.w) * q.w +
            double(q.x) * q.x +
            double(q.y) * q.y +
            double(q.z) * q.z
        );

        if (!std::isfinite(magnitude) || magnitude <= 0.0)
            throw std::runtime_error("Animator: invalid quaternion");

        return Quaternion(
            float(q.w / magnitude),
            float(q.x / magnitude),
            float(q.y / magnitude),
            float(q.z / magnitude)
        );
    }

    Quaternion ToMath(const aiQuaternion& q)
    {
        return Normalize(Quaternion(q.w, q.x, q.y, q.z));
    }

    Quaternion Slerp(
        const Quaternion& start,
        const Quaternion& end,
        float t)
    {
        Quaternion a = Normalize(start);
        Quaternion b = Normalize(end);

        t = std::clamp(t, 0.0f, 1.0f);

        float dot = a.w * b.w + a.x * b.x
                  + a.y * b.y + a.z * b.z;

        if (dot < 0.0f)
        {
            b = Quaternion(-b.w, -b.x, -b.y, -b.z);
            dot = -dot;
        }

        dot = std::clamp(dot, -1.0f, 1.0f);

        if (dot > 0.9995f)
        {
            return Normalize(Quaternion(
                Mathx::Lerp(a.w, b.w, t),
                Mathx::Lerp(a.x, b.x, t),
                Mathx::Lerp(a.y, b.y, t),
                Mathx::Lerp(a.z, b.z, t)
            ));
        }

        const float theta = std::acos(dot);
        const float sinTheta = std::sin(theta);
        const float wa = std::sin((1.0f - t) * theta) / sinTheta;
        const float wb = std::sin(t * theta) / sinTheta;

        return Normalize(Quaternion(
            wa * a.w + wb * b.w,
            wa * a.x + wb * b.x,
            wa * a.y + wb * b.y,
            wa * a.z + wb * b.z
        ));
    }

    Mat4x4 RotateQuaternion(const Quaternion& rotation)
    {
        const Quaternion q = Normalize(rotation);
        const float w = q.w, x = q.x, y = q.y, z = q.z;

        Mat4x4 result;

        result.m[0][0] = 1.0f - 2.0f * (y*y + z*z);
        result.m[0][1] = 2.0f * (x*y + w*z);
        result.m[0][2] = 2.0f * (x*z - w*y);

        result.m[1][0] = 2.0f * (x*y - w*z);
        result.m[1][1] = 1.0f - 2.0f * (x*x + z*z);
        result.m[1][2] = 2.0f * (y*z + w*x);

        result.m[2][0] = 2.0f * (x*z + w*y);
        result.m[2][1] = 2.0f * (y*z - w*x);
        result.m[2][2] = 1.0f - 2.0f * (x*x + y*y);

        return result;
    }

    Mat4x4 InverseMatrix(const Mat4x4& matrix)
    {
        double a[4][8] = {};

        for (int r = 0; r < 4; ++r)
        {
            for (int c = 0; c < 4; ++c)
            {
                a[r][c] = matrix.m[c][r];
                a[r][c + 4] = (r == c) ? 1.0 : 0.0;
            }
        }

        for (int i = 0; i < 4; ++i)
        {
            int pivot = i;

            for (int r = i + 1; r < 4; ++r)
            {
                if (std::abs(a[r][i]) > std::abs(a[pivot][i]))
                    pivot = r;
            }

            if (!std::isfinite(a[pivot][i]) || a[pivot][i] == 0.0)
                throw std::runtime_error("Animator: singular mesh transform");

            for (int c = 0; c < 8; ++c)
                std::swap(a[i][c], a[pivot][c]);

            const double divisor = a[i][i];

            for (int c = 0; c < 8; ++c)
                a[i][c] /= divisor;

            for (int r = 0; r < 4; ++r)
            {
                if (r == i)
                    continue;

                const double factor = a[r][i];
                for (int c = 0; c < 8; ++c)
                    a[r][c] -= factor * a[i][c];
            }
        }

        Mat4x4 result;

        for (int r = 0; r < 4; ++r)
        {
            for (int c = 0; c < 4; ++c)
                result.m[c][r] = static_cast<float>(a[r][c + 4]);
        }

        return result;
    }

    template<typename Key, typename T, typename Blend>
    T SampleKeys(
        const Key* keys,
        unsigned int count,
        double time,
        T fallback,
        Blend blend)
    {
        if (!keys || count == 0)
            return fallback;

        if (count == 1 || time <= keys[0].mTime)
            return ToMath(keys[0].mValue);

        if (time >= keys[count - 1].mTime)
            return ToMath(keys[count - 1].mValue);

        const Key* next = std::upper_bound(
            keys,
            keys + count,
            time,
            [](double t, const Key& key)
            {
                return t < key.mTime;
            }
        );

        const Key* previous = next - 1;

        const float factor = static_cast<float>(
            (time - previous->mTime) /
            (next->mTime - previous->mTime)
        );

        return blend(
            ToMath(previous->mValue),
            ToMath(next->mValue),
            factor
        );
    }
}

Animator::Animator() = default;

Animator::~Animator()
{
    Unbind();
}

void Animator::Bind(Model& model)
{
    Unbind();

    scene = model.GetScene();

    if (!scene || !scene->mRootNode)
        return;

    ownerModel = &model;
    boundRevision = model.SceneRevision();
    ReadHierarchy(scene->mRootNode, Mat4x4());

    if (animatorEnabled &&
        playOnStart &&
        animationIndex >= 0 &&
        static_cast<unsigned int>(animationIndex) < GetAnimationCount())
    {
        Play(static_cast<unsigned int>(animationIndex));
    }
}

void Animator::Unbind()
{
    playing = false;
    currentTime = 0.0;

    currentAnimation = nullptr;
    scene = nullptr;
    ownerModel = nullptr;

    channels.clear();
    globalTransforms.clear();
    nodesByName.clear();

    lastUpdate = Clock::now();
}

void Animator::Play(unsigned int index)
{
    if (!scene || !scene->mRootNode || index >= GetAnimationCount())
        return;

    animationIndex = static_cast<int>(index);
    currentAnimation = scene->mAnimations[index];

    currentTime = 0.0;
    playing = true;

    channels.clear();

    if (!currentAnimation)
    {
        playing = false;
        ReadHierarchy(scene->mRootNode, Mat4x4());
        return;
    }

    if (!currentAnimation->mChannels ||
    currentAnimation->mNumChannels == 0)
    {
        std::cerr << "[Animator] Invalid animation channels\n";

        playing = false;
        return;
    }


    for (unsigned int i = 0; i < currentAnimation->mNumChannels; ++i)
    {
        const aiNodeAnim* channel = currentAnimation->mChannels[i];
        channels[channel->mNodeName.C_Str()] = channel;
    }

    ReadHierarchy(scene->mRootNode, Mat4x4());
    lastUpdate = Clock::now();
}

void Animator::Pause()
{
    playing = false;
    lastUpdate = Clock::now();
}

void Animator::Resume()
{
    if (!currentAnimation)
        return;

    playing = true;
    lastUpdate = Clock::now();
}

void Animator::Stop()
{
    playing = false;
    currentTime = 0.0;
    currentAnimation = nullptr;
    channels.clear();

    if (scene && scene->mRootNode)
        ReadHierarchy(scene->mRootNode, Mat4x4());

    lastUpdate = Clock::now();
}

void Animator::SetSpeed(float value)
{
    speed = std::isfinite(value) ? std::max(0.0f, value) : 0.0f;
}

bool Animator::IsBoundTo(const Model& model) const
{
    const auto* live = model.GetScene();
    return ownerModel == &model && boundRevision == model.SceneRevision()
        && live && live == scene && live->mRootNode
        && globalTransforms.count(live->mRootNode) != 0;
}

bool Animator::IsPlaying() const
{
    return animatorEnabled && playing && currentAnimation != nullptr;
}

unsigned int Animator::GetAnimationCount() const
{
    return scene ? scene->mNumAnimations : 0u;
}

void Animator::Update()
{
    const auto now = Clock::now();
    const float deltaTime = std::chrono::duration<float>(now - lastUpdate).count();

    auto* object = GetAttachedGameObject();
    Model* model = object ? object->GetComponent<Model>() : nullptr;
    if (!model || !model->GetScene()) {
        Unbind();
        return;
    }
    if (!IsBoundTo(*model)) {
        Bind(*model);
        return;
    }
    Update(deltaTime);
}

void Animator::Update(float deltaTime)
{
    lastUpdate = Clock::now();

    if (!IsPlaying() || !scene || !scene->mRootNode ||
        !std::isfinite(deltaTime) || deltaTime < 0.0f)
    {
        return;
    }

    double ticks = currentAnimation->mTicksPerSecond;

    if (!std::isfinite(ticks) || ticks <= 0.0)
        ticks = 25.0;

    const float playbackSpeed =
        std::isfinite(speed) ? std::max(0.0f, speed) : 0.0f;

    currentTime += double(deltaTime) * ticks * playbackSpeed;

    const double duration = currentAnimation->mDuration;

    if (!std::isfinite(duration) || duration <= 0.0)
    {
        currentTime = 0.0;
        if (!loop)
            playing = false;
    }
    else if (loop)
    {
        currentTime = std::fmod(currentTime, duration);
    }
    else if (currentTime >= duration)
    {
        currentTime = duration;
        playing = false;
    }

    ReadHierarchy(scene->mRootNode, Mat4x4());
}

Mat4x4 Animator::Interpolate(
    const aiNode* node,
    const aiNodeAnim* channel) const
{
    aiVector3D bindPosition;
    aiVector3D bindScale;
    aiQuaternion bindRotation;

    node->mTransformation.Decompose(
        bindScale,
        bindRotation,
        bindPosition
    );

    const auto lerp = [](const Vector3D& a, const Vector3D& b, float t)
    {
        return Mathx::Lerp(a, b, t);
    };

    const Vector3D position = SampleKeys(
        channel->mPositionKeys,
        channel->mNumPositionKeys,
        currentTime,
        ToMath(bindPosition),
        lerp
    );

    const Quaternion rotation = SampleKeys(
        channel->mRotationKeys,
        channel->mNumRotationKeys,
        currentTime,
        ToMath(bindRotation),
        Slerp
    );

    const Vector3D scale = SampleKeys(
        channel->mScalingKeys,
        channel->mNumScalingKeys,
        currentTime,
        ToMath(bindScale),
        lerp
    );

    return Mat4x4::Translate(position)
         * RotateQuaternion(rotation)
         * Mat4x4::Scale(scale);
}

void Animator::ReadHierarchy(
    const aiNode* node,
    const Mat4x4& parent)
{
    if (!node)
        return;

    const std::string name = node->mName.C_Str();

    Mat4x4 local = ToMath(node->mTransformation);

    const auto it = channels.find(name);

    if (it != channels.end())
        local = Interpolate(node, it->second);

    const Mat4x4 global = parent * local;

    globalTransforms[node] = global;

    nodesByName.try_emplace(name, node);

    if (node->mNumChildren <= 0)
        return;

    for (unsigned int i = 0; i < node->mNumChildren; ++i)
        ReadHierarchy(node->mChildren[i], global);
}

Mat4x4 Animator::GetNodeTransform(const aiNode* node) const
{
    const auto it = globalTransforms.find(node);

    if (it == globalTransforms.end())
        throw std::runtime_error("Animator: unknown scene node");

    return it->second;
}

std::vector<Mat4x4> Animator::GetBoneMatrices(
    const aiMesh* mesh,
    const aiNode* meshNode) const
{
    if (!mesh || !meshNode)
        throw std::invalid_argument("Animator: invalid mesh or node");

    if (mesh->mNumBones == 0)
        return {};

    std::vector<Mat4x4> matrices(mesh->mNumBones);

    const Mat4x4 inverseMesh = InverseMatrix(
        GetNodeTransform(meshNode)
    );

    for (unsigned int i = 0; i < mesh->mNumBones; ++i)
    {
        const aiBone* bone = mesh->mBones[i];

        const auto it = nodesByName.find(bone->mName.C_Str());

        if (it == nodesByName.end())
            throw std::runtime_error("Animator: bone node not found");

        const Mat4x4 global = GetNodeTransform(it->second);
        const Mat4x4 offset = ToMath(bone->mOffsetMatrix);

        matrices[i] = inverseMesh * global * offset;
    }

    return matrices;
}
