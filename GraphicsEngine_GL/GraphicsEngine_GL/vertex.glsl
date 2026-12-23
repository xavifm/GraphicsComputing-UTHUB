#version 330 core

layout (location = 0) in vec3 aPos;
layout (location = 1) in vec2 aTexCoord;
layout (location = 2) in vec3 aNormal;

out vec2 TexCoords;
out vec3 FragPos;
out vec3 Normal;

uniform mat4 u_MVP;
uniform mat4 model;
uniform mat3 normalMatrix;

uniform mat4 nodeTransform = mat4(1.0);

void main()
{
    vec4 animatedPosition = nodeTransform * vec4(aPos, 1.0);

    FragPos = vec3(model * animatedPosition);

    mat3 nodeNormalMatrix =
        transpose(inverse(mat3(nodeTransform)));

    Normal = normalize(normalMatrix * nodeNormalMatrix * aNormal);

    TexCoords = aTexCoord;

    gl_Position = u_MVP * animatedPosition;
}