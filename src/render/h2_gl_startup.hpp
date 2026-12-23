#pragma once
namespace H2GLStartup {
// Capture installation verifies pristine renderer code. A native hand rig
// patches that code, so it must run only after capture has succeeded.
template <class Capture, class Hands> bool Finish(Capture capture, Hands hands) {
    if (!capture())
        return false;
    hands();
    return true;
}
} // namespace H2GLStartup
