#pragma once
#include "common/outpost_save_codec.h"

// Native saves are opened read-only. All mutations are restricted to the
// sidecar directory supplied once during initialization and created on first write.
namespace outpost_storage {
using Digest=fc2vr::outposts::savecodec::Digest;
using Snapshot=fc2vr::outposts::Snapshot;
enum class ReadResult {Missing,Loaded,Invalid,Unavailable};
bool Initialize(const char* directory);
bool HashBytes(const uint8_t* bytes,std::size_t size,Digest& out);
// The association key covers save contents, canonical slot path and file generation.
bool HashSave(const char* fullSavePath,Digest& out);
ReadResult Load(const Digest& saveHash,const Digest& catalogHash,std::size_t count,Snapshot& out);
bool Store(const Digest& saveHash,const Digest& catalogHash,std::size_t count,const Snapshot& state);
}
