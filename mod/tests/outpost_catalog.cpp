#include "../src/common/outpost_catalog.h"
#include "../src/common/outpost_cooldown.h"
#include "../src/outpost_storage.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <vector>
int main() {
    namespace model=fc2vr::outposts;
    namespace cat=model::catalog;
    std::vector<uint8_t> logical;
    auto append=[&](uint64_t value,unsigned bytes){for(unsigned j=0;j<bytes;++j)logical.push_back(uint8_t(value>>(j*8)));};
    append(cat::kOutpostCount,4);
    std::array<std::array<uint64_t,model::MaxGuards>,model::MaxPosts> ids{};
    std::array<model::Roster,model::MaxPosts> rows{};
    size_t expectedBegin=0,north=0,south=0;
    for(size_t i=0;i<cat::kOutpostCount;++i) {
        const auto& post=cat::kOutposts[i];
        assert(post.begin==expectedBegin && post.count && post.count<=model::MaxGuards);
        assert(post.world==1 || post.world==2);
        (post.world==1?north:south)++;
        append(post.world,1);append(post.key,4);append(post.count,4);
        for(size_t j=0;j<post.count;++j) {
            const auto& guard=cat::kGuards[post.begin+j];
            assert(guard.world==post.world && guard.outpost==i && guard.layerHash==0xbf28cd64u);
            ids[i][j]=guard.entityId;append(guard.entityId,8);
        }
        rows[i]={post.world,post.name,ids[i].data(),post.count};
        expectedBegin+=post.count;
    }
    assert(expectedBegin==cat::kGuardCount && north==16 && south==14);
    model::Policy policy;assert(policy.Configure(rows.data(),cat::kOutpostCount));
    outpost_storage::Digest hash{};
    assert(outpost_storage::HashBytes(logical.data(),logical.size(),hash));
    assert(std::equal(hash.begin(),hash.end(),std::begin(cat::kLogicalSha256)));
    for(size_t i=0;i<cat::kOutpostCount;++i) {
        const auto& post=cat::kOutposts[i];
        for(size_t j=0;j<post.count;++j) {
            const auto id=cat::kGuards[post.begin+j].entityId;
            assert(!policy.Suppress(post.world,id));
            assert(policy.Died(post.world,id)==(j+1==post.count));
        }
        for(size_t j=0;j<post.count;++j)assert(policy.Suppress(post.world,cat::kGuards[post.begin+j].entityId));
    }
    assert(policy.Advance(model::FourHoursMs));
    for(const auto& guard:cat::kGuards)assert(!policy.Suppress(guard.world,guard.entityId));
    std::puts("30 isolated main-layer outpost rosters, all 120 guard clear/expiry paths and logical SHA256 verified");
}
