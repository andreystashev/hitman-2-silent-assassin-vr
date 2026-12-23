#include "render/h2_nightvision_pass.hpp"
#include "render/gl_stereo_math.hpp"
#include <cassert>
#include <cstdio>
int main() {
    float projection[16]{};
    const float fov[] = {1, 1, 1, 1};
    assert(OpenGLStereoMath::Projection(projection, fov, 5, 1000));
    using Pass = OpenGLStereoMath::Pass;
    bool state = false;
    assert(OpenGLStereoMath::Classify(projection, true, state) == Pass::World);
    {
        H2NightvisionPass::Lease outer(state, true);
        assert(state);
        assert(OpenGLStereoMath::Classify(projection, true, state) == Pass::Screen);
        {
            H2NightvisionPass::Lease inner(state, true);
            assert(state);
        }
        assert(state);
        {
            H2NightvisionPass::Lease inner(state, false);
            assert(!state);
            assert(OpenGLStereoMath::Classify(projection, true, state) == Pass::World);
        }
        assert(state);
    }
    assert(!state);
    assert(OpenGLStereoMath::Classify(projection, true, state) == Pass::World);
    {
        H2NightvisionPass::Lease outer(state, false);
        assert(!state);
        {
            H2NightvisionPass::Lease inner(state, true);
            assert(state);
        }
        assert(!state);
    }
    assert(!state);
    std::puts("night vision render lease: nesting and restoration passed");
}
