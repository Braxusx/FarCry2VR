#include "driver_install.h"
#include "reader.h"
#include "../../../mod/src/driver_graph.h"
#include "../../../mod/src/common/dunia_name.h"
#include <algorithm>
#include <fstream>
#include <system_error>

namespace fc2 {
namespace {
namespace fs=std::filesystem;
using assets::Bytes;
using assets::Require;
using Member = driver_graph::ArchiveMember;
using driver_graph::ArchivePair;
constexpr char receipt[]="FarCry2VR driver patch\nschema=1\n";
struct Paths {
    fs::path dir,backup,marker,loose;
    explicit Paths(const Game& game):dir(fs::path(game.root)/L"Data_Win32"),
        backup(fs::path(game.bin)/L"fc2vr_driver_patch"),marker(backup/L"owner.txt"),
        loose(dir/L"scripts/engine/objects/pawn/statemachine/vehicles.gosm.xml") {}
};
// Both sides of an interrupted update have a known DAT size. InspectMember
// checks the full hash of each live archive before the pair can be used.
const ArchivePair& LayoutFor(const Paths& paths) {
    std::error_code error;
    const auto size = fs::file_size(paths.dir / L"patch.dat", error);
    const auto& steam = driver_graph::Steam;
    return !error && (size == steam.data.retailSize || size == steam.data.driverSize)
        ? steam : driver_graph::Gog;
}
enum class Version { Stock, Driver, Legacy, Other };
void WinError(const char* what,DWORD code) {
    throw std::system_error(std::error_code(code,std::system_category()),what);
}
Bytes ReadFileBytes(const fs::path& path,size_t limit) {
    const auto attr=GetFileAttributesW(path.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES) {
        const auto error=GetLastError();
        if(error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND) return {};
        WinError("Could not inspect the driver patch file",error);
    }
    if(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) return {};
    auto length=fs::file_size(path);
    if(!length || length>limit) return {};
    std::ifstream in(path,std::ios::binary);
    Bytes contents(size_t(length),0);
    if(!in.read(reinterpret_cast<char*>(contents.data()),contents.size()))
        throw std::runtime_error("Could not read a driver patch file. Close applications using the game folder and retry.");
    return contents;
}
Version InspectMember(const Member& member,const fs::path& path) {
    const Bytes value=ReadFileBytes(path,member.driverSize);
    if(value.size()==member.retailSize && assets::Sha256(value)==member.retailHash) return Version::Stock;
    if(value.size()==member.driverSize) {
        const auto hash=assets::Sha256(value);
        if(hash==member.driverHash) return Version::Driver;
        if(member.legacyHash && hash==member.legacyHash) return Version::Legacy;
    }
    return Version::Other;
}
bool Owned(const Paths& paths) {
    const auto attributes=GetFileAttributesW(paths.backup.c_str());
    if(attributes==INVALID_FILE_ATTRIBUTES || !(attributes&FILE_ATTRIBUTE_DIRECTORY)
        || (attributes&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    const auto marker=ReadFileBytes(paths.marker,sizeof receipt-1);
    return marker.size()==sizeof receipt-1 && !std::memcmp(marker.data(),receipt,marker.size());
}
void SaveVerified(const fs::path& path,const Bytes& bytes,const std::string& hash) {
    const auto result=WriteAtomic(path.wstring(),bytes.data(),bytes.size());
    if(result!=ERROR_SUCCESS) WinError("Could not stage the driver patch",result);
    const auto written=ReadFileBytes(path,bytes.size());
    Require(written.size()==bytes.size() && assets::Sha256(written)==hash,"Driver patch staging failed verification.");
}
void Claim(const Paths& paths) {
    if(!fs::create_directory(paths.backup)) {
        const auto attributes=GetFileAttributesW(paths.backup.c_str());
        Require(attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_REPARSE_POINT)
            && fs::is_directory(paths.backup) && fs::is_empty(paths.backup),
            "The driver backup folder already contains unrecognized files.");
    }
    const Bytes bytes(receipt,receipt+sizeof receipt-1);
    SaveVerified(paths.marker,bytes,assets::Sha256(bytes));
}
Bytes Stock(const Paths& paths,const Member& member,Version live,bool owned) {
    const auto backup=paths.backup/member.backup;
    if(!owned || !fs::exists(backup)) {
        Require(live==Version::Stock,"The original driver patch backup is missing.");
        auto stock=ReadFileBytes(paths.dir/member.live,member.retailSize);
        Require(assets::Sha256(stock)==member.retailHash,"The retail archive changed before backup.");
        return stock;
    }
    auto stock=ReadFileBytes(backup,member.retailSize);
    Require(assets::Sha256(stock)==member.retailHash,"The driver patch backup differs from the retail archive.");
    return stock;
}
void BuildPair(Bytes& payload,Bytes& index,const Bytes& graph,const ArchivePair& pair) {
    Require(graph.size()==120045 && assets::Sha256(graph)=="301f15103d230e2d3e4403350d0a32c580a208fb24b918a78336ff0d1cce39bf",
        "The generated driver state machine failed verification.");
    const uint32_t count=assets::Read<uint32_t>(index,12);
    constexpr auto key=fc2vr::dunia::Crc("scripts\\engine\\objects\\pawn\\statemachine\\vehicles.gosm.xml");
    Require(count<=(index.size()-16)/16,"Unexpected retail patch directory.");
    size_t at=16;
    while(at<16+count*16 && assets::Read<uint32_t>(index,at)<key) at+=16;
    payload.resize((payload.size()+3)&~size_t(3));
    const uint32_t size=uint32_t(graph.size());
    // The PC reader treats a nonzero unpacked size as a request to decode the
    // member, including codec zero. Raw data uses only the stored-size field.
    const std::array<uint32_t,4> record{key,0,size,uint32_t(payload.size()/4)};
    const auto* row=reinterpret_cast<const uint8_t*>(record.data());
    index.insert(index.begin()+at,row,row+sizeof record);
    const uint32_t updated=count+1;
    std::memcpy(index.data()+12,&updated,sizeof updated);
    payload.insert(payload.end(),graph.begin(),graph.end());
    Require(assets::Sha256(payload)==pair.data.driverHash && assets::Sha256(index)==pair.index.driverHash,
        "The generated driver archive pair failed verification.");
}
// Each move is atomic. The stock directory remains usable with the appended
// data during both activation and removal, including a stopped installer.
void Replace(const Paths& paths,const Member& member,const Bytes& desired,Version from,Version to) {
    if(from==to) return;
    const auto staged=paths.backup/(std::wstring(L"ready-")+member.live);
    const auto live=paths.dir/member.live;
    SaveVerified(staged,desired,to==Version::Stock?member.retailHash:member.driverHash);
    Require(!GameRunning(),"Close Far Cry 2 and retry the driver patch operation.");
    Require(InspectMember(member,live)==from,"The game archive changed during the driver patch operation.");
    if(!MoveFileExW(staged.c_str(),live.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        WinError("Could not replace the driver patch archive",GetLastError());
    Require(InspectMember(member,live)==to,"The installed driver archive failed verification.");
}
void Retire(const Paths& paths,const ArchivePair& pair) {
    for(const auto& member:{pair.data,pair.index}) {
        const auto backup=paths.backup/member.backup;
        if(fs::exists(backup)) {
            Require(InspectMember(member,backup)==Version::Stock,"The driver patch backup has been changed.");
            fs::remove(backup);
        }
        const auto staged=paths.backup/(std::wstring(L"ready-")+member.live);
        if(fs::exists(staged) && InspectMember(member,staged)!=Version::Other) fs::remove(staged);
    }
    fs::remove(paths.marker);
    if(fs::is_empty(paths.backup)) fs::remove(paths.backup);
}
void ReportLine(Report& report,char kind,const std::string& line) {
    report.lines.push_back(std::string(1,kind)+" "+line);
    Log("%c %s",kind,line.c_str());
    if(kind=='x') report.ok=false;
}
}
DriverPatch InspectDriverPatch(const Game& game) {
    try {
        const Paths paths(game);
        const bool owned=Owned(paths);
        const auto& pair = LayoutFor(paths);
        const auto& [data, indexFile] = pair;
        const auto dat=InspectMember(data,paths.dir/data.live);
        const auto fat=InspectMember(indexFile,paths.dir/indexFile.live);
        if(fs::exists(paths.loose)) return owned ? DriverPatch::Overridden : DriverPatch::Unsupported;
        if(owned && dat!=Version::Other && fat!=Version::Other)
            return dat==Version::Driver && fat==Version::Driver ? DriverPatch::Installed : DriverPatch::Recovery;
        if(dat==Version::Stock && fat==Version::Stock) return DriverPatch::Stock;
        if(dat==Version::Driver && fat==Version::Driver) return DriverPatch::External;
    } catch(const std::exception&) {}
    return DriverPatch::Unsupported;
}
bool ChangeDriverPatch(const Game& game,DriverOperation operation,Report& report) {
    const bool uninstall = operation == DriverOperation::ModUninstall;
    const bool automatic = operation == DriverOperation::ModInstall;
    const bool enable = automatic || operation == DriverOperation::Enable;
    try {
        const Paths paths(game);
        const bool owned=Owned(paths);
        if(uninstall && !owned) return true;
        const auto& pair = LayoutFor(paths);
        const auto& [data, indexFile] = pair;
        const auto dat=InspectMember(data,paths.dir/data.live);
        const auto fat=InspectMember(indexFile,paths.dir/indexFile.live);
        if(dat==Version::Other || fat==Version::Other) {
            ReportLine(report,uninstall?'!':'x',"The game uses a different patch archive. Kept the files and any driver backups.");
            return uninstall;
        }
        if(enable) Require(!fs::exists(paths.loose),"A loose vehicle state machine overrides the archive. The driver patch cannot be enabled.");
        if(!owned) {
            Require(fat!=Version::Legacy,
                "The old driver archive has no launcher backup. Restore its original retail files before installing support.");
            if(dat==Version::Driver && fat==Version::Driver) {
                ReportLine(report,enable?'+':'!',"Driver support is provided by an independently installed archive.");
                return true;
            }
            Require(dat==Version::Stock && fat==Version::Stock,"The incomplete driver archive belongs to another installation.");
            if(!enable) { ReportLine(report,'+',"The retail driver archives are already installed."); return true; }
        }
        if(enable && owned && dat==Version::Driver && fat==Version::Driver) {
            ReportLine(report,'+',"Driver sidearm support is installed."); return true;
        }
        if(enable || dat!=Version::Stock || fat!=Version::Stock) {
            auto payload=Stock(paths,data,dat,owned);
            auto index=Stock(paths,indexFile,fat,owned);
            if(enable) {
                auto driverData=payload,driverIndex=index;
                Bytes graph;
                try {
                    graph = assets::MakeDriverGraph(game.root);
                } catch (const std::runtime_error& error) {
                    // A custom worlds archive can coexist with the retail patch.
                    // Skip this optional feature before claiming or writing any files.
                    if (!automatic || owned) throw;
                    ReportLine(report,'!',std::string("Driver sidearm unavailable. ") + error.what());
                    return true;
                }
                BuildPair(driverData,driverIndex,graph,pair);
                if(!owned) Claim(paths);
                if(!fs::exists(paths.backup/data.backup)) SaveVerified(paths.backup/data.backup,payload,data.retailHash);
                if(!fs::exists(paths.backup/indexFile.backup)) SaveVerified(paths.backup/indexFile.backup,index,indexFile.retailHash);
                Require(InspectMember(data,paths.backup/data.backup)==Version::Stock
                    && InspectMember(indexFile,paths.backup/indexFile.backup)==Version::Stock,"Could not verify both retail backups.");
                Replace(paths,data,driverData,dat,Version::Driver);
                Replace(paths,indexFile,driverIndex,fat,Version::Driver);
            } else {
                Replace(paths,indexFile,index,fat,Version::Stock);
                Replace(paths,data,payload,dat,Version::Stock);
            }
        }
        if(!enable) Retire(paths,pair);
        ReportLine(report,'+',enable ? "Support installed. Open Vehicles in the VR notebook to enable Driver sidearm and speed hold." : "Restored the retail vehicle archives.");
        return true;
    } catch(const std::exception& error) {
        if(auto* system=dynamic_cast<const std::system_error*>(&error))
            report.accessDenied=system->code().value()==ERROR_ACCESS_DENIED || system->code()==std::errc::permission_denied;
        ReportLine(report,'x',error.what()); return false;
    }
}
}
