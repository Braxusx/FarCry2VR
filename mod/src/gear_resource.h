#pragma once
#include <windows.h>
#include <vector>
namespace gear {
inline std::vector<unsigned char> Resource(unsigned id) {
    HMODULE mod=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&Resource),&mod))return {};
    auto res=FindResourceW(mod,MAKEINTRESOURCEW(id),MAKEINTRESOURCEW(10));
    if(!res)return {};
    auto data=static_cast<const unsigned char*>(LockResource(LoadResource(mod,res)));
    if(!data)return {};
    return {data,data+SizeofResource(mod,res)};
}
}
