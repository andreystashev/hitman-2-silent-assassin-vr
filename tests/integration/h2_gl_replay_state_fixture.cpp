#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include "render/gl_replay_scope.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
using Gen = void(APIENTRY*)(GLsizei, GLuint*);
using Bind = void(APIENTRY*)(GLenum, GLuint);
using Storage = void(APIENTRY*)(GLenum, GLenum, GLsizei, GLsizei);
using Attach = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint);
using Check = GLenum(APIENTRY*)(GLenum);
Bind bindFbo = nullptr, bindRbo = nullptr;
GLuint framebuffer = 0, renderbuffer = 0, foreignRenderbuffer = 0;
template <class T> T Proc(const char* name) {
    const auto p = wglGetProcAddress(name);
    assert(p);
    return reinterpret_cast<T>(p);
}
struct Snapshot {
    std::vector<unsigned char> bytes;
    template <class T> void Add(const T* value, std::size_t n = 1) {
        const auto* p = reinterpret_cast<const unsigned char*>(value);
        bytes.insert(bytes.end(), p, p + n * sizeof(T));
    }
    void Int(GLenum name, unsigned count = 1) {
        GLint v[16]{};
        glGetIntegerv(name, v);
        Add(v, count);
    }
    void Float(GLenum name, unsigned count = 1) {
        GLfloat v[16]{};
        glGetFloatv(name, v);
        Add(v, count);
    }
    void Pointer(GLenum name) {
        void* p = nullptr;
        glGetPointerv(name, &p);
        Add(&p);
    }
    void Enabled(GLenum name) {
        const auto value = glIsEnabled(name);
        Add(&value);
    }
    Snapshot() {
        for (GLenum name : {GL_MATRIX_MODE,
                            GL_MODELVIEW_STACK_DEPTH,
                            GL_PROJECTION_STACK_DEPTH,
                            GL_TEXTURE_STACK_DEPTH,
                            GL_ATTRIB_STACK_DEPTH,
                            GL_CLIENT_ATTRIB_STACK_DEPTH,
                            GL_DRAW_BUFFER,
                            GL_READ_BUFFER,
                            GL_VIEWPORT,
                            GL_SCISSOR_BOX,
                            GL_PACK_ALIGNMENT,
                            GL_PACK_ROW_LENGTH,
                            GL_PACK_SKIP_ROWS,
                            GL_PACK_SKIP_PIXELS,
                            GL_PACK_SWAP_BYTES,
                            GL_PACK_LSB_FIRST,
                            GL_UNPACK_ALIGNMENT,
                            GL_UNPACK_ROW_LENGTH,
                            GL_UNPACK_SKIP_ROWS,
                            GL_UNPACK_SKIP_PIXELS,
                            GL_UNPACK_SWAP_BYTES,
                            GL_UNPACK_LSB_FIRST,
                            GL_COLOR_MATERIAL_FACE,
                            GL_COLOR_MATERIAL_PARAMETER,
                            GL_DEPTH_FUNC,
                            GL_DEPTH_WRITEMASK,
                            GL_STENCIL_FUNC,
                            GL_STENCIL_REF,
                            GL_STENCIL_VALUE_MASK,
                            GL_STENCIL_WRITEMASK,
                            GL_STENCIL_FAIL,
                            GL_STENCIL_PASS_DEPTH_FAIL,
                            GL_STENCIL_PASS_DEPTH_PASS,
                            GL_STENCIL_CLEAR_VALUE,
                            GL_BLEND_SRC,
                            GL_BLEND_DST,
                            GL_ALPHA_TEST_FUNC,
                            GL_SHADE_MODEL,
                            GL_TEXTURE_BINDING_2D}) {
            Int(name, name == GL_VIEWPORT || name == GL_SCISSOR_BOX ? 4 : 1);
        }
        Int(0x8CA6);
        Int(0x8CA7);
        for (GLenum name : {GL_MODELVIEW_MATRIX, GL_PROJECTION_MATRIX, GL_TEXTURE_MATRIX})
            Float(name, 16);
        for (GLenum name : {GL_CURRENT_COLOR, GL_CURRENT_TEXTURE_COORDS, GL_CURRENT_RASTER_POSITION,
                            GL_CURRENT_RASTER_COLOR, GL_CURRENT_RASTER_TEXTURE_COORDS, GL_COLOR_CLEAR_VALUE,
                            GL_LIGHT_MODEL_AMBIENT})
            Float(name, 4);
        Float(GL_CURRENT_NORMAL, 3);
        Float(GL_CURRENT_INDEX);
        Float(GL_CURRENT_RASTER_INDEX);
        Float(GL_EDGE_FLAG);
        Float(GL_DEPTH_RANGE, 2);
        Float(GL_DEPTH_CLEAR_VALUE);
        Float(GL_ALPHA_TEST_REF);
        Float(GL_ZOOM_X);
        Float(GL_ZOOM_Y);
        Int(GL_COLOR_WRITEMASK, 4);
        Int(GL_CURRENT_RASTER_POSITION_VALID);
        for (GLenum name : {GL_LIGHTING, GL_LIGHT0, GL_COLOR_MATERIAL, GL_BLEND, GL_ALPHA_TEST, GL_DEPTH_TEST,
                            GL_STENCIL_TEST, GL_SCISSOR_TEST, GL_TEXTURE_2D, GL_VERTEX_ARRAY, GL_NORMAL_ARRAY,
                            GL_COLOR_ARRAY, GL_TEXTURE_COORD_ARRAY, GL_EDGE_FLAG_ARRAY, GL_INDEX_ARRAY})
            Enabled(name);
        for (GLenum face : {GL_FRONT, GL_BACK})
            for (GLenum name :
                 {GL_AMBIENT, GL_DIFFUSE, GL_SPECULAR, GL_EMISSION, GL_SHININESS, GL_COLOR_INDEXES}) {
                GLfloat v[4]{};
                glGetMaterialfv(face, name, v);
                Add(v, name == GL_SHININESS ? 1 : name == GL_COLOR_INDEXES ? 3 : 4);
            }
        for (GLenum name :
             {GL_AMBIENT, GL_DIFFUSE, GL_SPECULAR, GL_POSITION, GL_SPOT_DIRECTION, GL_SPOT_EXPONENT,
              GL_SPOT_CUTOFF, GL_CONSTANT_ATTENUATION, GL_LINEAR_ATTENUATION, GL_QUADRATIC_ATTENUATION}) {
            GLfloat v[4]{};
            glGetLightfv(GL_LIGHT0, name, v);
            Add(v, name == GL_SPOT_DIRECTION ? 3 : name <= GL_POSITION ? 4 : 1);
        }
        Int(GL_LIGHT_MODEL_LOCAL_VIEWER);
        Int(GL_LIGHT_MODEL_TWO_SIDE);
        for (GLenum name :
             {GL_VERTEX_ARRAY_SIZE, GL_VERTEX_ARRAY_TYPE, GL_VERTEX_ARRAY_STRIDE, GL_NORMAL_ARRAY_TYPE,
              GL_NORMAL_ARRAY_STRIDE, GL_COLOR_ARRAY_SIZE, GL_COLOR_ARRAY_TYPE, GL_COLOR_ARRAY_STRIDE,
              GL_TEXTURE_COORD_ARRAY_SIZE, GL_TEXTURE_COORD_ARRAY_TYPE, GL_TEXTURE_COORD_ARRAY_STRIDE,
              GL_EDGE_FLAG_ARRAY_STRIDE, GL_INDEX_ARRAY_TYPE, GL_INDEX_ARRAY_STRIDE})
            Int(name);
        for (GLenum name :
             {GL_VERTEX_ARRAY_POINTER, GL_NORMAL_ARRAY_POINTER, GL_COLOR_ARRAY_POINTER,
              GL_TEXTURE_COORD_ARRAY_POINTER, GL_EDGE_FLAG_ARRAY_POINTER, GL_INDEX_ARRAY_POINTER})
            Pointer(name);
        GLint tex = 0;
        glGetTexEnviv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, &tex);
        Add(&tex);
    }
};
void AdversarialState() {
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glEnable(GL_COLOR_MATERIAL);
    glColorMaterial(GL_BACK, GL_DIFFUSE);
    glColor4f(.17f, .29f, .43f, .71f);
    glNormal3f(.13f, .27f, .91f);
    glTexCoord4f(.31f, .37f, .41f, .79f);
    glEdgeFlag(GL_FALSE);
    glIndexf(3);
    const GLfloat a[] = {.11f, .22f, .33f, .44f}, b[] = {.21f, .32f, .43f, .54f}, pos[] = {1, 2, 3, 1},
                  dir[] = {.2f, .3f, .4f};
    for (GLenum face : {GL_FRONT, GL_BACK}) {
        glMaterialfv(face, GL_AMBIENT, a);
        glMaterialfv(face, GL_SPECULAR, b);
        glMaterialfv(face, GL_EMISSION, a);
        glMaterialf(face, GL_SHININESS, 37);
    }
    glLightfv(GL_LIGHT0, GL_AMBIENT, a);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, b);
    glLightfv(GL_LIGHT0, GL_SPECULAR, a);
    glLightfv(GL_LIGHT0, GL_POSITION, pos);
    glLightfv(GL_LIGHT0, GL_SPOT_DIRECTION, dir);
    glLightf(GL_LIGHT0, GL_SPOT_EXPONENT, 13);
    glLightf(GL_LIGHT0, GL_SPOT_CUTOFF, 72);
    glLightf(GL_LIGHT0, GL_CONSTANT_ATTENUATION, .3f);
    glLightf(GL_LIGHT0, GL_LINEAR_ATTENUATION, .7f);
    glLightf(GL_LIGHT0, GL_QUADRATIC_ATTENUATION, .2f);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, b);
    glLightModeli(GL_LIGHT_MODEL_LOCAL_VIEWER, GL_TRUE);
    glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, GL_TRUE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GREATER, .41f);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_FALSE);
    glDepthRange(.23, .87);
    glClearDepth(.47);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_NOTEQUAL, 7, 0x5f);
    glStencilMask(0x63);
    glStencilOp(GL_KEEP, GL_INVERT, GL_REPLACE);
    glClearStencil(5);
    glEnable(GL_SCISSOR_TEST);
    glScissor(3, 4, 91, 97);
    glViewport(7, 9, 140, 121);
    glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE);
    glClearColor(.1f, .2f, .3f, .4f);
    glShadeModel(GL_FLAT);
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    static GLfloat data[128]{};
    static GLboolean flags[16]{};
    glVertexPointer(3, GL_FLOAT, 16, data);
    glNormalPointer(GL_FLOAT, 16, data + 1);
    glColorPointer(4, GL_FLOAT, 20, data + 2);
    glTexCoordPointer(3, GL_FLOAT, 16, data + 3);
    glEdgeFlagPointer(2, flags);
    glIndexPointer(GL_FLOAT, 8, data + 4);
    for (GLenum name : {GL_VERTEX_ARRAY, GL_NORMAL_ARRAY, GL_COLOR_ARRAY, GL_TEXTURE_COORD_ARRAY,
                        GL_EDGE_FLAG_ARRAY, GL_INDEX_ARRAY})
        glEnableClientState(name);
    for (GLenum name : {GL_PACK_ROW_LENGTH, GL_UNPACK_ROW_LENGTH})
        glPixelStorei(name, 103);
    glPixelStorei(GL_PACK_ALIGNMENT, 8);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    glPixelStorei(GL_PACK_SKIP_ROWS, 2);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 4);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 3);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 5);
    for (GLenum name : {GL_PACK_SWAP_BYTES, GL_PACK_LSB_FIRST, GL_UNPACK_SWAP_BYTES, GL_UNPACK_LSB_FIRST})
        glPixelStorei(name, GL_TRUE);
    glPixelZoom(-1.3f, 1.7f);
    bindRbo(0x8D41, foreignRenderbuffer);
    glDrawBuffer(GL_FRONT);
    glReadBuffer(GL_BACK);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-.8, 1.2, -.9, 1.1, 1, 800);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(4, 5, 6);
    glRotatef(17, 1, 2, 3);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glTranslatef(.2f, .3f, .4f);
    assert(glGetError() == GL_NO_ERROR);
}
void Replay(bool earlyReturn) {
    GLfloat p[16]{}, m[16]{};
    glGetFloatv(GL_PROJECTION_MATRIX, p);
    glGetFloatv(GL_MODELVIEW_MATRIX, m);
    OpenGLReplayState::Scope scope(bindFbo, p, m);
    bindFbo(0x8D40, framebuffer);
    glDrawBuffer(0x8CE0);
    glReadBuffer(0x8CE0);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(-1, 1, -1, 1, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(.2f, .3f, .4f);
    if (earlyReturn)
        return;
    const GLfloat material[] = {.7f, .6f, .5f, .4f};
    glBegin(GL_TRIANGLES);
    glColor4f(.9f, .8f, .7f, .6f);
    glNormal3f(1, 0, 0);
    glTexCoord4f(.1f, .2f, .3f, .4f);
    glEdgeFlag(GL_TRUE);
    glMaterialfv(GL_FRONT, GL_AMBIENT, material);
    glMaterialfv(GL_BACK, GL_SPECULAR, material);
    glVertex3f(0, 0, 0);
    glVertex3f(.1f, 0, 0);
    glVertex3f(0, .1f, 0);
    glEnd();
}
} // namespace
int main() {
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"H2ReplayStateHidden";
    wc.style = CS_OWNDC;
    assert(RegisterClassW(&wc));
    const auto w =
        CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 320, 240, nullptr, nullptr, instance, nullptr);
    assert(w);
    const auto dc = GetDC(w);
    PIXELFORMATDESCRIPTOR f{};
    f.nSize = sizeof f;
    f.nVersion = 1;
    f.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    f.iPixelType = PFD_TYPE_RGBA;
    f.cColorBits = 32;
    f.cDepthBits = 24;
    f.cStencilBits = 8;
    const int p = ChoosePixelFormat(dc, &f);
    assert(p && SetPixelFormat(dc, p, &f));
    const auto context = wglCreateContext(dc);
    assert(context && wglMakeCurrent(dc, context));
    bindFbo = Proc<Bind>("glBindFramebuffer");
    bindRbo = Proc<Bind>("glBindRenderbuffer");
    const auto genFbo = Proc<Gen>("glGenFramebuffers"), genRbo = Proc<Gen>("glGenRenderbuffers");
    const auto storage = Proc<Storage>("glRenderbufferStorage");
    const auto attach = Proc<Attach>("glFramebufferRenderbuffer");
    const auto check = Proc<Check>("glCheckFramebufferStatus");
    genFbo(1, &framebuffer);
    genRbo(1, &renderbuffer);
    genRbo(1, &foreignRenderbuffer);
    bindFbo(0x8D40, framebuffer);
    bindRbo(0x8D41, renderbuffer);
    storage(0x8D41, 0x8058, 320, 240);
    attach(0x8D40, 0x8CE0, 0x8D41, renderbuffer);
    glDrawBuffer(0x8CE0);
    glReadBuffer(0x8CE0);
    assert(check(0x8D40) == 0x8CD5);
    bindFbo(0x8D40, 0);
    AdversarialState();
    for (bool fullStack : {false, true}) {
        GLint maxProjection = 1, maxModelview = 1;
        if (fullStack) {
            glGetIntegerv(GL_MAX_PROJECTION_STACK_DEPTH, &maxProjection);
            glGetIntegerv(GL_MAX_MODELVIEW_STACK_DEPTH, &maxModelview);
            glMatrixMode(GL_PROJECTION);
            for (int i = 1; i < maxProjection; ++i)
                glPushMatrix();
            glMatrixMode(GL_MODELVIEW);
            for (int i = 1; i < maxModelview; ++i)
                glPushMatrix();
            glMatrixMode(GL_TEXTURE);
        }
        for (bool early : {false, true}) {
            const Snapshot before;
            assert(glGetError() == GL_NO_ERROR);
            Replay(early);
            assert(glGetError() == GL_NO_ERROR);
            const Snapshot after;
            assert(glGetError() == GL_NO_ERROR);
            assert(before.bytes == after.bytes);
        }
        if (fullStack) {
            glMatrixMode(GL_PROJECTION);
            for (int i = 1; i < maxProjection; ++i)
                glPopMatrix();
            glMatrixMode(GL_MODELVIEW);
            for (int i = 1; i < maxModelview; ++i)
                glPopMatrix();
        }
    }
    // A pre-existing error remains available to the renderer after unwinding.
    glEnable(0);
    Replay(true);
    assert(glGetError() == GL_INVALID_ENUM);
    assert(glGetError() == GL_NO_ERROR);
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(context);
    ReleaseDC(w, dc);
    DestroyWindow(w);
    std::puts("H2 narrow replay state fixture PASS: current/material/lighting, blend/depth/stencil/scissor, "
              "textures/client arrays, pixel stores, RBO, viewport, matrix modes/full stacks, early returns "
              "and pre-existing errors.");
    return 0;
}
