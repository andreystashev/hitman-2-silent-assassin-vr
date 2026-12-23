#include "game/player/h2_coat_stream.hpp"
#include <cstdio>
struct Buffer {
    int refs = 1;
    void AddRef() { ++refs; }
    void Release() { --refs; }
};
struct Device {
    Buffer* vertex = nullptr;
    Buffer* index = nullptr;
    unsigned stride = 52, base = 11;
    int failStream = 0, failIndices = 0;
    int GetStreamSource(unsigned, Buffer** p, unsigned* s) {
        *p = vertex;
        *s = stride;
        if (*p)
            (*p)->AddRef();
        return 0;
    }
    int GetIndices(Buffer** p, unsigned* b) {
        *p = index;
        *b = base;
        if (*p)
            (*p)->AddRef();
        return 0;
    }
    int SetStreamSource(unsigned, Buffer* p, unsigned s) {
        if (failStream) {
            --failStream;
            return -1;
        }
        vertex = p;
        stride = s;
        return 0;
    }
    int SetIndices(Buffer* p, unsigned b) {
        if (failIndices) {
            --failIndices;
            return -1;
        }
        index = p;
        base = b;
        return 0;
    }
};
int main() {
    using Scope = H2CoatStream::Lease<Device, Buffer, Buffer>;
    Buffer original, replacement, index;
    Device d{&original, &index};
    Scope a;
    if (!a.Begin(&d, &replacement, 52) || d.vertex != &replacement || d.base != 0 || !a.End() ||
        d.vertex != &original || d.base != 11 || original.refs != 1 || index.refs != 1)
        return 1;
    d.failIndices = 1;
    Scope b;
    if (b.Begin(&d, &replacement, 52) || d.vertex != &original || d.base != 11 || original.refs != 1 ||
        index.refs != 1)
        return 2;
    d.failStream = 1;
    Scope c;
    if (c.Begin(&d, &replacement, 52) || d.vertex != &original || d.base != 11)
        return 3;
    Scope e;
    if (e.Begin(&d, &replacement, 36) || d.vertex != &original)
        return 4;
    Scope f;
    if (!f.Begin(&d, &replacement, 52))
        return 5;
    d.failStream = 1;
    if (f.End() || d.vertex != &replacement || d.base != 11)
        return 6;
    if (!f.End() || d.vertex != &original || d.base != 11 || original.refs != 1 || index.refs != 1)
        return 7;
    std::puts("H2 private coat stream lease: restore and failure rollback PASS");
}
