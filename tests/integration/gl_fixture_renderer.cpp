#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>
#include <vector>
namespace {
bool nativeScreen = false;
}
extern "C" __declspec(dllexport) void SetFixtureNativeScreen(bool value) {
    nativeScreen = value;
}

// Mimics H2's renderer DLL: GL/GDI imports are here, not in the EXE.
extern "C" __declspec(dllexport) void DrawFixture(unsigned width, unsigned height) {
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_DEPTH_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 1000);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    const float v[] = {-25, -20, -100, 25, -20, -100, 0, 30, -100};
    const unsigned short i[] = {0, 1, 2};
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, v);
    glColor3f(1, 0, 0);
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, i);
    glDisableClientState(GL_VERTEX_ARRAY);
    glColor3f(0, 1, 0);
    glBegin(GL_TRIANGLES);
    glVertex3f(45, 35, -100);
    glVertex3f(65, 35, -100);
    glVertex3f(55, 55, -100);
    glEnd();
    // Native reticle-like sprites retain perspective but disable depth. Keep
    // this closer than the capture world's near plane to test its own range.
    glDisable(GL_DEPTH_TEST);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    const double extent = nativeScreen ? .05 : .1;
    glFrustum(-extent, extent, extent, -extent, .1, 1000);
    glColor3f(0, 0, 1);
    glBegin(GL_TRIANGLES);
    glVertex3f(.075f, -.0725f, -.5f);
    glVertex3f(.105f, -.0725f, -.5f);
    glVertex3f(.09f, -.035f, -.5f);
    glEnd();
    // Flat HUD/fade placement must remain native, even for asymmetric eyes.
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, width, 0, height, -1, 1);
    glColor3f(1, 1, 0);
    glBegin(GL_QUADS);
    glVertex2f(20, 20);
    glVertex2f(40, 20);
    glVertex2f(40, 40);
    glVertex2f(20, 40);
    glEnd();
}
extern "C" __declspec(dllexport) BOOL PresentFixture(HDC dc) {
    glFinish();
    return SwapBuffers(dc);
}
extern "C" __declspec(dllexport) void DrawNativeEyeFixture(unsigned width, unsigned height, unsigned eye) {
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glDrawBuffer(GL_BACK);
    glClearColor(eye == 0, eye == 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 1000);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}
extern "C" __declspec(dllexport) void DrawReducedViewportFixture(unsigned width, unsigned height) {
    // A native shadow/mirror pass keeps its original desktop draw, but its
    // subviewport must not leak into the full-size stereo eye targets.
    glViewport(10, 15, width / 2, height / 2);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(-1, 1, -1, 1, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    const float v[] = {-1, -1, 0, 1, -1, 0, 0, 1, 0};
    const unsigned short i[] = {0, 1, 2};
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, v);
    glColor3f(1, 0, 1);
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, i);
    glDisableClientState(GL_VERTEX_ARRAY);
    glColor3f(0, 1, 1);
    glBegin(GL_TRIANGLES);
    glVertex2f(.7f, .7f);
    glVertex2f(.9f, .7f);
    glVertex2f(.8f, .9f);
    glEnd();
}
extern "C" __declspec(dllexport) void DrawNativePanelFixture(unsigned width, unsigned height,
                                                             unsigned phase) {
    // An authored conversation remains a real 3D camera, including its
    // reduced letterbox viewport, rather than a glDrawPixels movie frame.
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glDrawBuffer(GL_BACK);
    glClearColor(phase ? 0.f : .7f, phase ? .7f : 0.f, .2f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glViewport(0, 20, width, height - 40);
    glEnable(GL_DEPTH_TEST);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -1, 1, 1, 1000);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glColor3f(0, 0, 1);
    glBegin(GL_TRIANGLES);
    glVertex3f(-25, -20, -100);
    glVertex3f(25, -20, -100);
    glVertex3f(0, 30, -100);
    glEnd();
}
extern "C" __declspec(dllexport) void DrawRasterPanelFixture(unsigned width, unsigned height) {
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDrawBuffer(GL_BACK);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, width, 0, height, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glRasterPos2i(0, 0);
    std::vector<unsigned char> image(std::size_t(width) * height * 4, 255);
    glDrawPixels(width, height, GL_RGBA, GL_UNSIGNED_BYTE, image.data());
}
