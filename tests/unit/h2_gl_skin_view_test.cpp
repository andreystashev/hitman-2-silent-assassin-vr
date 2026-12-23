#include "render/h2_gl_skin_view.hpp"
#include <cstdio>
int main() {
    using namespace NativeCameraMath;
    CameraPose eye{}, root{};
    eye.basis = {{0, 0, 1}, {0, 1, 0}, {1, 0, 0}};
    root.basis = eye.basis;
    eye.position = {10, 20, 30};
    root.position = {13, 25, 37};
    float matrix[] = {1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 0, 3, -5, -7, 1};
    if (!H2GLSkinView::MainView(matrix, eye, root))
        return 1;
    matrix[12] += 1;
    if (H2GLSkinView::MainView(matrix, eye, root))
        return 2;
    matrix[12] -= 1;
    matrix[0] = -1;
    if (H2GLSkinView::MainView(matrix, eye, root))
        return 3;
    matrix[0] = 1;
    matrix[10] = 1;
    if (H2GLSkinView::MainView(matrix, eye, root))
        return 4;
    std::puts("H2 GL candidate main view gate: transform mismatches rejected PASS");
    return 0;
}
