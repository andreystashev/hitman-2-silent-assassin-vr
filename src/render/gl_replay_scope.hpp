#pragma once
#include <windows.h>
#include <GL/gl.h>
#include <cstring>

namespace OpenGLReplayState {
// Replay begins only after the caller has verified the default framebuffer.
// Its draw is either glDrawElements or a list containing one glBegin/glEnd
// primitive, so it cannot change client arrays, pixel stores or renderbuffers.
// Current attributes and material values can change within that primitive.
class Scope {
  public:
    using BindFramebuffer = void(APIENTRY*)(GLenum, GLuint);
    Scope(BindFramebuffer bind, const GLfloat* projection, const GLfloat* modelview) : bind_(bind) {
        std::memcpy(projection_, projection, sizeof projection_);
        std::memcpy(modelview_, modelview, sizeof modelview_);
        glGetIntegerv(GL_MATRIX_MODE, &matrixMode_);
        glPushAttrib(GL_CURRENT_BIT | GL_LIGHTING_BIT | GL_COLOR_BUFFER_BIT | GL_PIXEL_MODE_BIT);
    }
    ~Scope() {
        // Load the saved tops instead of pushing: native matrix stacks may
        // already be full, and replay does not change their depth.
        glMatrixMode(GL_MODELVIEW);
        glLoadMatrixf(modelview_);
        glMatrixMode(GL_PROJECTION);
        glLoadMatrixf(projection_);
        bind_(0x8D40, 0);
        glPopAttrib();
        glMatrixMode(matrixMode_);
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

  private:
    BindFramebuffer bind_;
    GLint matrixMode_ = 0;
    GLfloat projection_[16]{}, modelview_[16]{};
};
} // namespace OpenGLReplayState
