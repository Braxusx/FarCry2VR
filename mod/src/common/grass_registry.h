#pragma once
#include <cstdint>
#include <unordered_map>

namespace fc2vr::grass {
// GPU identities are borrowed. Creation always invalidates pointer reuse.
// Only the reflected provider layout can qualify a correctly sized buffer.
class Registry {
    std::unordered_map<uintptr_t,bool> buffers;
    std::unordered_map<uintptr_t,unsigned> shaders;
    static constexpr size_t Limit=4096;
public:
    void Created(uintptr_t b,bool eligible) {
        buffers.erase(b);
        if (b && eligible && buffers.size()<Limit) buffers.emplace(b,false);
    }
    void Shader(uintptr_t s,unsigned slot) {
        shaders.erase(s);
        if (s && slot<16 && shaders.size()<Limit) shaders.emplace(s,slot);
    }
    void Bound(uintptr_t shader,unsigned start,unsigned count,const uintptr_t* bound) {
        const auto s=shaders.find(shader);
        if (!bound || s==shaders.end() || s->second<start || s->second-start>=count) return;
        const auto b=buffers.find(bound[s->second-start]);
        if (b!=buffers.end()) b->second=true;
    }
    bool Candidate(uintptr_t b) const { return buffers.find(b)!=buffers.end(); }
    bool Qualified(uintptr_t b) const {
        const auto it=buffers.find(b);return it!=buffers.end() && it->second;
    }
};
}
