#pragma once

#include "Controller.h"
#include <glad/glad.h>

class FrameBufferController : public Controller
{
public:
    FrameBufferController(int fbo);
    ~FrameBufferController();

    bool Init() override;
    bool CleanUp() override;

    void Bind();
    void Unbind();

    void Resize(int width, int height);

    GLuint GetFrameBuffer() const { return _fbo; }
    GLuint GetColorTexture() const { return _colorTexture; }

private:
    GLuint _fbo = 0;
    GLuint _colorTexture = 0;
    GLuint _rbo = 0;

    int _width = SCREEN_WIDTH;
    int _height = SCREEN_HEIGHT;
};