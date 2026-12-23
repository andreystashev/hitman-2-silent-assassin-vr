#include "render/h2_gl_startup.hpp"
#include <cassert>
#include <string>
int main() {
    std::string order;
    assert(H2GLStartup::Finish(
        [&] {
            order += 'C';
            return true;
        },
        [&] { order += 'H'; }));
    assert(order == "CH");
    order.clear();
    assert(!H2GLStartup::Finish(
        [&] {
            order += 'C';
            return false;
        },
        [&] { order += 'H'; }));
    assert(order == "C");
}
