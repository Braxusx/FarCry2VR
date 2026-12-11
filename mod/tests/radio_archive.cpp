#include "common/radio_archive.h"
#include <array>
#include <fstream>
#include <iostream>
#include <iterator>

using namespace radio::archive;

int main(int argc,char** argv) {
    if(argc!=2)return 2;
    std::ifstream file(argv[1],std::ios::binary);
    Bytes index((std::istreambuf_iterator<char>(file)),{});
    int failed=0;
    const auto check=[&](bool passed,const char* name) {
        if(!passed){std::cerr<<name<<" failed\n";++failed;}
    };
    Entry entry;
    check(FindEntry(ViewOf(index),0x12345678,entry)==Lookup::Found &&
          entry.offset==0x100000003ull && entry.stored==9 && entry.expanded==9 && entry.scheme==0,
          "stored entry, high offset and zero expanded field");
    check(Fits(entry,entry.offset+9) && !Fits(entry,entry.offset+8),"DAT bounds");
    check(FindEntry(ViewOf(index),0x22345678,entry)==Lookup::Found &&
          entry.offset==40 && entry.stored==9 && entry.expanded==10 && entry.scheme==1,
          "LZO entry");
    check(FindEntry(ViewOf(index),0x32345678,entry)==Lookup::Missing,"missing hash");
    check(index.size()>=48,"fixture size");
    if(index.size()>=48){
        index[20]=3;
        check(FindEntry(ViewOf(index),0x12345678,entry)==Lookup::UnsupportedEntry,"unsupported compression");
        index.pop_back();
        check(FindEntry(ViewOf(index),0x12345678,entry)==Lookup::InvalidIndex,"truncated index");
    }
    const std::array<uint8_t,8> pcm={'1','2','3','4','5','6','7','8'};
    const View samples{pcm.data(),pcm.size()};
    const Fingerprint expected{22050,4,0x9ae0daaf};
    check(Matches(expected,22050,4,samples),"PCM fingerprint");
    check(!Matches(expected,32000,4,samples) && !Matches(expected,22050,3,samples) &&
          !Matches({22050,4,0},22050,4,samples),"reject rate, count and CRC mismatches");
    if(!failed)std::cout<<"radio archive parser and fingerprint checks passed\n";
    return failed?1:0;
}
