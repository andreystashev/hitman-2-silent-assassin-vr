#include "render/gl_capture.hpp"
namespace {
bool screenPass = false;
bool NativeScreen() {
    return screenPass;
}
bool MainCamera() {
    return true;
}
} // namespace
extern "C" __declspec(dllexport) void GLScreenPass(bool value) {
    screenPass = value;
}
extern "C" __declspec(dllexport) bool GLInstall(HMODULE m, OpenGLCapture::Prepare p, OpenGLCapture::Publish s,
                                                OpenGLCapture::Boundary b, OpenGLCapture::Log l) {
    return OpenGLCapture::Install(m, p, s, b, l, NativeScreen);
}
extern "C" __declspec(dllexport) void GLEnable(bool value) {
    OpenGLCapture::SetEnabled(value);
}
extern "C" __declspec(dllexport) void GLStats(OpenGLCapture::Stats* out) {
    *out = OpenGLCapture::Snapshot();
}
extern "C" __declspec(dllexport) bool GLBeginNative(const OpenGLCapture::View* view) {
    OpenGLCapture::SetNativeStereo(MainCamera, 0);
    return OpenGLCapture::BeginNativePair(*view);
}
extern "C" __declspec(dllexport) bool GLBeginNativeRight() {
    if (!OpenGLCapture::NativeLeftReady())
        return false;
    OpenGLCapture::BeginNativeRightEye();
    return true;
}
extern "C" __declspec(dllexport) bool GLEndNative() {
    return OpenGLCapture::EndNativePair();
}
