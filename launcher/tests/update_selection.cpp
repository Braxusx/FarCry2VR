#include "../src/updates.h"
#include <cassert>

using namespace fc2::updates;

int main() {
    const std::string digest(64, 'a');
    const std::string asset = R"({"name":"FarCry2VR-Launcher_1.1.10.exe","size":26000000,"digest":"sha256:)" + digest +
        R"(","browser_download_url":"https://github.com/Braxusx/FarCry2VR/releases/download/v1.1.10/FarCry2VR-Launcher_1.1.10.exe"})";
    const std::string release = R"({"draft":false,"prerelease":false,"body":"The text \"tag_name\" is not a field","tag_name":"v1.1.10","assets":[{"name":"notes.txt"},)" + asset + "]}";
    Release latest;
    assert(ParseRelease(release, latest));
    assert(latest.version == "1.1.10" && latest.digest == digest && latest.size == 26000000);
    assert(Newer("1.1.10", "1.1.9") && Newer("1.0.3.1", "1.0.3"));
    assert(!Newer("1.1.0", "1.1") && !Newer("1.1", "1.1.0"));
    assert(Available("", "1.1.2", latest) == "1.1.10");
    assert(Available("1.1.9", "1.1.2", latest) == "1.1.10");
    assert(Available("1.1.10", "1.1.2", latest) == "1.1.10"); // game current, launcher behind
    assert(Available("1.1.10", "1.1.10", latest).empty());
    assert(Available("1.2", "1.1.2", latest).empty());
    assert(Available("1.1", "1.1.2", {}) == "1.1.2");
    assert(Available("", "1.1.2", {}).empty());
    for (auto value : {"", ".", "v1.2", "1.2.", "1.02", "1.2.0-rc1", "1.2.3.4.5", "1.4294967296", "../2.0"})
        assert(!ValidVersion(value));
    auto reject = [&](const std::string& before, const std::string& after) {
        auto copy = release;
        auto at = copy.find(before);
        assert(at != std::string::npos);
        copy.replace(at, before.size(), after);
        Release result;
        assert(!ParseRelease(copy, result));
    };
    reject(R"("draft":false)", R"("draft":true)");
    reject(R"("prerelease":false)", R"("prerelease":true)");
    reject("v1.1.10\"", "v1.1.10-beta\"");
    reject("https://github.com", "https://example.org");
    reject("FarCry2VR-Launcher_1.1.10.exe", "FarCry2VR-Launcher_1.1.1.exe");
    reject(digest, std::string(64, 'x'));
    reject("26000000", "0");
    reject("26000000", "9999999999");
    reject(asset, asset + "," + asset);
    reject(R"("tag_name":"v1.1.10")", R"("tag_name":"v1.1.10","tag_name":"v1.1.11")");
    reject("]}", "");
}
