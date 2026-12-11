#include "reader.h"

namespace fc2::assets {
namespace {
struct Range {
    int offset;
    unsigned count;
};
#include "driver_graph_recipe.inc"
} // namespace

Bytes MakeDriverGraph(const std::filesystem::path& gameRoot) {
    Archive archive(gameRoot);
    const Bytes& stock = archive.Get("vehicles.gosm.xml");
    Bytes result;
    result.reserve(120045);
    for (const Range& range : ranges) {
        const bool fromStock = range.offset >= 0;
        const auto* source = fromStock ? stock.data() : reinterpret_cast<const uint8_t*>(literals);
        const size_t size = fromStock ? stock.size() : sizeof(literals) - 1;
        const size_t offset = fromStock ? range.offset : -1 - range.offset;
        Require(offset <= size && range.count <= size - offset, "Invalid driver graph recipe.");
        result.insert(result.end(), source + offset, source + offset + range.count);
    }
    Require(result.size() == 120045 &&
            Sha256(result) == "301f15103d230e2d3e4403350d0a32c580a208fb24b918a78336ff0d1cce39bf",
            "Could not verify the generated vehicle state graph.");
    return result;
}
} // namespace fc2::assets
