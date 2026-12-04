#include "../../launcher/src/updates.h"
#include <cassert>

int main() {
    using namespace fc2::updates;
    const std::string asset=R"("draft":false,"prerelease":false,"tag_name":"v1.2","assets":[{"name":"FarCry2VR-Launcher_1.2.exe","browser_download_url":"https://github.com/Braxusx/FarCry2VR/releases/download/v1.2/FarCry2VR-Launcher_1.2.exe","size":5,"digest":"sha256:0000000000000000000000000000000000000000000000000000000000000000"}])";
    Release release;
    assert(ParseRelease("{"+asset+"}",release) && release.summary.empty());
    assert(ParseRelease("{"+asset+R"(,"body":"## Changes\r\n\r\n- **Hands** fit \u201cboth\u201d controllers.\nMore details."})",release));
    assert(release.summary==u8"Hands fit “both” controllers.");
    assert(ParseRelease("{"+asset+R"(,"body":"\uD83D\uDC4B Controllers"})",release));
    assert(release.summary==u8"👋 Controllers");
    assert(Available("1.1","1.1.4",release)=="1.2");
    assert(ParseRelease("{"+asset+R"json(,"body":"[Download](https://example.invalid)"})json",release) && release.summary.empty());
}
