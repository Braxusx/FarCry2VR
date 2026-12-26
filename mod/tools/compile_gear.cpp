// Run from mod/ on Windows. Use the same compiler, flags and profiles as the game.
#include <windows.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

int main() {
    std::ifstream source("src/gear.hlsl");
    std::ostringstream input;
    input << source.rdbuf();
    const auto code=input.str();
    if(code.empty())return 1;
    struct Job {const char *name,*entry,*profile;};
    const Job jobs[]={{"reload prop","VS","vs_4_0"},{"reload prop","PS","ps_4_0"},
                      {"ratchet lighting","ProbeVS","vs_4_0"},{"ratchet lighting","ProbePS","ps_4_0"}};
    std::ostringstream header;
    header<<"// Generated from gear.hlsl by tools/compile_gear.cpp. Do not edit.\n#pragma once\nnamespace gear_bytecode {\n";
    for(auto job:jobs){
        ID3DBlob *blob=nullptr,*messages=nullptr;
        HRESULT hr=D3DCompile(code.data(),code.size(),job.name,nullptr,nullptr,job.entry,job.profile,0,0,&blob,&messages);
        if(messages){
            fwrite(messages->GetBufferPointer(),1,messages->GetBufferSize(),stderr);
            messages->Release();
        }
        if(FAILED(hr)||!blob)return 2;
        auto data=static_cast<const unsigned char*>(blob->GetBufferPointer());
        size_t size=blob->GetBufferSize();
        printf("%s %s %zu bytes\n",job.entry,job.profile,size);
        header<<"alignas(4) inline constexpr unsigned char "<<job.entry<<"[]={";
        for(size_t i=0;i<size;i++){
            if(i%24==0)header<<"\n    ";
            header<<unsigned(data[i])<<',';
        }
        header<<"\n};\n";
        blob->Release();
    }
    std::ofstream out("src/gear_bytecode.h",std::ios::binary);
    out<<header.str()<<"}\n";
    out.close();
    return out.fail()?3:0;
}
