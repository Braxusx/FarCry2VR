// Included inside arms::weapon_testing. The caller owns game-thread execution,
// loaded-world readiness, cancellation and the allowlist of spawn commands.
// The native export owns both temporary strings; no foreign STL object crosses
// its boundary, and console UI activation is not required.
static bool ExecuteNativeTestCommand(const wchar_t* command) {
    if(!command||!g_base||!gameaddr::Verified())return false;
    const int build=gameaddr::Detect();
    if(build!=gameaddr::GOG&&build!=gameaddr::Steam)return false;
    const bool gog=build==gameaddr::GOG;
    const uintptr_t exportRva=gog?0x7F6920u:0x803660u;
    const uintptr_t singletonRva=gog?0x1555980u:0x1606280u;
    const uintptr_t wrapperRva=gog?0x2955E0u:0x2973C0u;
    if(g_base>UINT32_MAX-singletonRva-sizeof(uint32_t))return false;
    auto read=[](uintptr_t address,void* out,size_t size) {
        return fc2vr::diagnostics::CopyReadable(address,out,size)==size;
    };

    // Bound the C-string read performed inside Dunia and exclude separators or
    // arguments. The menu supplies a verified domino_<weapon> allowlist entry.
    wchar_t bounded[64]{};
    size_t length=0;
    for(;length<sizeof bounded/sizeof bounded[0];++length) {
        if(!read(reinterpret_cast<uintptr_t>(command)+length*sizeof(wchar_t),
                 &bounded[length],sizeof(wchar_t)))return false;
        const wchar_t c=bounded[length];
        if(!c)break;
        if(!((c>=L'A'&&c<=L'Z')||(c>=L'a'&&c<=L'z')||(c>=L'0'&&c<=L'9')||c==L'_'))return false;
    }
    if(length<=7||length==sizeof bounded/sizeof bounded[0]
       ||memcmp(bounded,L"domino_",7*sizeof(wchar_t)))return false;

    const HMODULE module=GetModuleHandleW(L"Dunia.dll");
    if(reinterpret_cast<uintptr_t>(module)!=g_base)return false;
    const auto address=reinterpret_cast<uintptr_t>(GetProcAddress(module,"FCS_Server_ExecuteConsole"));
    if(address!=g_base+exportRva)return false;
    uint8_t bytes[0x96]{};
    constexpr uint8_t head[]={0x83,0xec,0x20,0x56,0x57,0x8d,0x44,0x24,0x08,
                             0x50,0x8d,0x4c,0x24,0x14,0x33,0xff,0x51};
    constexpr uint8_t tail[]={0x83,0xc4,0x08,0x5f,0x5e,0x83,0xc4,0x20,0xc3};
    constexpr uint8_t argument[]={0x8d,0x54,0x24,0x0c,0x52};
    if(!read(address,bytes,sizeof bytes)||memcmp(bytes,head,sizeof head)
       ||memcmp(bytes+0x8d,tail,sizeof tail)||bytes[0x48]!=0x8b||bytes[0x49]!=0x0d
       ||memcmp(bytes+0x4e,argument,sizeof argument)||bytes[0x53]!=0xe8)return false;
    uint32_t singletonOperand=0;
    int32_t wrapperDisplacement=0;
    memcpy(&singletonOperand,bytes+0x4a,sizeof singletonOperand);
    memcpy(&wrapperDisplacement,bytes+0x54,sizeof wrapperDisplacement);
    if(singletonOperand!=g_base+singletonRva
       ||int64_t(address)+0x58+wrapperDisplacement!=int64_t(g_base+wrapperRva))return false;

    uint32_t singleton=0;
    uint8_t instance[0xa8]{};
    uint32_t commandMask=0;
    if(!read(singletonOperand,&singleton,sizeof singleton)||!singleton||(singleton&3)
       ||singleton>UINT32_MAX-sizeof instance||!read(singleton,instance,sizeof instance))return false;
    memcpy(&commandMask,instance+0x64,sizeof commandMask);
    if(!(commandMask&1u)||instance[0x68]>1)return false;

    // Current LLVM-MinGW flags do not enable Microsoft SEH syntax. This guard
    // restores the byte on return/C++ unwinding; a fatal native fault is not
    // intercepted. Do not persistently enable developer mode in configuration.
    struct RestoreDeveloperByte {
        volatile uint8_t* destination;
        uint8_t previous;
        ~RestoreDeveloperByte(){*destination=previous;}
    } restore{reinterpret_cast<volatile uint8_t*>(uintptr_t(singleton)+0x68),instance[0x68]};
    *restore.destination=1;
    using Execute=void (__cdecl*)(const wchar_t*);
    reinterpret_cast<Execute>(address)(bounded);
    // The export returns void: true means dispatched, not that asynchronous
    // SpawnWeapon/AddWeapon has completed. Applying wear is a separate action
    // after the owner draws the requested weapon.
    return true;
}
