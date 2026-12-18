#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <stdint.h>
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>
#include <HostProfile.h>
extern "C" BOOL WINAPI CspVirtualProtect(LPVOID,SIZE_T,DWORD,PDWORD);
struct NativeShared {void* object;void* control;};
template<class T> inline T CspNative(void* base,uintptr_t rva){return reinterpret_cast<T>(static_cast<unsigned char*>(base)+CspHost::Rva(rva));}
inline NativeShared RetainNative(NativeShared p){if(p.control)InterlockedIncrement(reinterpret_cast<LONG*>(static_cast<unsigned char*>(p.control)+8));return p;}
inline void NativeWideString(void* base,void* buffer,const wchar_t* value){
    CspNative<void*(*)(void*)>(base,0x20e6180)(buffer);
    if(!value)return;
    int n=static_cast<int>(wcslen(value));
    if(n<=0)return;
    auto out=CspNative<wchar_t*(*)(void*,int)>(base,0x20e7050)(buffer,n);
    if(out)memcpy(out,value,static_cast<size_t>(n)*sizeof(wchar_t));
}
inline bool NativeReadable(const void* address,size_t size){
    if(!address||!size)return false;
    uintptr_t at=reinterpret_cast<uintptr_t>(address);
    if(size>UINTPTR_MAX-at)return false;
    uintptr_t end=at+size;
    while(at<end){
        MEMORY_BASIC_INFORMATION m{};
        if(!VirtualQuery(reinterpret_cast<void*>(at),&m,sizeof(m))||m.State!=MEM_COMMIT||(m.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
        DWORD p=m.Protect&0xff;
        if(p!=PAGE_READONLY&&p!=PAGE_READWRITE&&p!=PAGE_WRITECOPY&&p!=PAGE_EXECUTE_READ&&p!=PAGE_EXECUTE_READWRITE&&p!=PAGE_EXECUTE_WRITECOPY)return false;
        uintptr_t base=reinterpret_cast<uintptr_t>(m.BaseAddress);
        if(m.RegionSize>UINTPTR_MAX-base)return false;
        uintptr_t next=base+m.RegionSize;
        if(next<=at)return false;
        at=next<end?next:end;
    }
    return true;
}
inline bool NativeBytesMatch(const void* address,const void* expected,size_t size){
    if(!expected||!NativeReadable(address,size))return false;
    unsigned char buf[64]{};
    if(size<=sizeof(buf)){
        SIZE_T read=0;
        return ReadProcessMemory(GetCurrentProcess(),address,buf,size,&read)&&read==size&&memcmp(buf,expected,size)==0;
    }
    std::vector<unsigned char> heap(size);
    SIZE_T read=0;
    return ReadProcessMemory(GetCurrentProcess(),address,heap.data(),size,&read)&&read==size&&memcmp(heap.data(),expected,size)==0;
}
// Lock-free, allocation-free thread freeze around live .text writes so no other
// thread can fetch partially-overwritten instructions or deadlock on heap/log locks.
inline std::atomic<uint64_t> nativeThreadFreezeCount{0};
struct NativeThreadFreeze {
    HANDLE threads[256]{};
    size_t count=0;
    NativeThreadFreeze() noexcept {
        nativeThreadFreezeCount.fetch_add(1,std::memory_order_relaxed);
        const DWORD pid=GetCurrentProcessId(),tid=GetCurrentThreadId();
        HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
        if(snap==INVALID_HANDLE_VALUE)return;
        THREADENTRY32 te{};te.dwSize=sizeof(te);
        if(Thread32First(snap,&te)){
            do{
                if(te.dwSize>=FIELD_OFFSET(THREADENTRY32,th32OwnerProcessID)+sizeof(te.th32OwnerProcessID)&&
                   te.th32OwnerProcessID==pid&&te.th32ThreadID!=tid){
                    if(count>=256)break;
                    HANDLE h=OpenThread(THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_SET_CONTEXT,FALSE,te.th32ThreadID);
                    if(!h)h=OpenThread(THREAD_SUSPEND_RESUME,FALSE,te.th32ThreadID);
                    if(h){
                        if(SuspendThread(h)!=static_cast<DWORD>(-1))threads[count++]=h;
                        else CloseHandle(h);
                    }
                }
                te.dwSize=sizeof(te);
            }while(Thread32Next(snap,&te));
        }
        CloseHandle(snap);
    }
    void RelocateIp(uintptr_t fromBase,uintptr_t toBase,size_t size) noexcept {
        for(size_t i=0;i<count;++i){
            CONTEXT ctx{};ctx.ContextFlags=CONTEXT_CONTROL;
            if(GetThreadContext(threads[i],&ctx)&&ctx.Rip>=fromBase&&ctx.Rip<fromBase+size){
                ctx.Rip=toBase+(ctx.Rip-fromBase);
                SetThreadContext(threads[i],&ctx);
            }
        }
    }
    ~NativeThreadFreeze() noexcept {
        for(size_t i=0;i<count;++i){
            ResumeThread(threads[i]);
            CloseHandle(threads[i]);
        }
    }
    NativeThreadFreeze(const NativeThreadFreeze&)=delete;
    NativeThreadFreeze& operator=(const NativeThreadFreeze&)=delete;
};
// Initialization is serialized by the companion loader and nativeHookMutex.
// Keep original bytes so a later initialization failure restores every hook.
struct NativeHookPage {void* address;SIZE_T size;DWORD protection;};
struct NativeHookRecord {
    void* target;void* trampoline;unsigned char original[32],patch[32];size_t size;
    NativeHookPage pages[2];size_t pageCount;bool applied;
};
inline std::recursive_mutex nativeHookMutex;
inline constexpr size_t kMaxNativeHooks=128;
inline NativeHookRecord nativeHooks[kMaxNativeHooks]{};
inline size_t nativeHookCount;
inline int nativeHookBatchDepth=0;
inline std::atomic<bool> nativeCallbacksActive{false};
inline std::atomic<bool> nativeHookRollbackFailed{false};
inline bool VerifyNativeHooksIntact(uintptr_t hostBase,uintptr_t* conflictRva=nullptr){
    std::lock_guard<std::recursive_mutex> lock(nativeHookMutex);
    for(size_t i=0;i<nativeHookCount;++i){
        const auto& entry=nativeHooks[i];
        const unsigned char* expected=entry.applied?entry.patch:entry.original;
        if(!NativeBytesMatch(entry.target,expected,entry.size)){
            if(conflictRva){
                const uintptr_t addr=reinterpret_cast<uintptr_t>(entry.target);
                *conflictRva=(hostBase&&addr>=hostBase)?(addr-hostBase):addr;
            }
            return false;
        }
    }
    return true;
}
inline bool RollbackNativeHooks(){
    std::lock_guard<std::recursive_mutex> lock(nativeHookMutex);
    nativeCallbacksActive.store(false);
    bool ok=!nativeHookRollbackFailed.load();
    for(size_t i=nativeHookCount;i>0;--i){auto& entry=nativeHooks[i-1];
        if(!entry.applied)continue;
        bool bytesOK=NativeBytesMatch(entry.target,entry.original,entry.size);
        if(!bytesOK&&NativeBytesMatch(entry.target,entry.patch,entry.size)){
            bool writable=true;DWORD ignored=0;
            for(size_t j=0;j<entry.pageCount;++j)
                if(!CspVirtualProtect(entry.pages[j].address,entry.pages[j].size,PAGE_EXECUTE_READWRITE,&ignored))writable=false;
            if(writable){
                NativeThreadFreeze freeze;
                memcpy(entry.target,entry.original,entry.size);
                if(!FlushInstructionCache(GetCurrentProcess(),entry.target,entry.size))ok=false;
                bytesOK=true;
            }
        } else if(bytesOK){
            if(!FlushInstructionCache(GetCurrentProcess(),entry.target,entry.size))ok=false;
        }
        if(!bytesOK)ok=false;
        // Never re-query an already widened RWX page as the original policy.
        for(size_t j=0;j<entry.pageCount;++j){auto& page=entry.pages[j];DWORD ignored=0;
            if(!CspVirtualProtect(page.address,page.size,page.protection,&ignored))ok=false;
            MEMORY_BASIC_INFORMATION info{};
            if(!VirtualQuery(page.address,&info,sizeof(info))||info.Protect!=page.protection)ok=false;
        }
    }
    // A concurrent callback may still be returning through its trampoline.
    // Leave the few small allocations alive until process exit.
    // Consuming the records must not erase evidence that some entry could not
    // be restored. An outer abort call must keep reporting that failure.
    if(!ok)nativeHookRollbackFailed.store(true);
    nativeHookCount=0;
    return !nativeHookRollbackFailed.load();
}
inline void BeginNativeHookBatch(){
    std::lock_guard<std::recursive_mutex> lock(nativeHookMutex);
    ++nativeHookBatchDepth;
}
inline void DiscardUnappliedNativeHooks(){
    std::lock_guard<std::recursive_mutex> lock(nativeHookMutex);
    if(nativeHookBatchDepth>0)--nativeHookBatchDepth;
    if(nativeHookBatchDepth==0){
        while(nativeHookCount>0&&!nativeHooks[nativeHookCount-1].applied){
            --nativeHookCount;
        }
    }
}
inline bool CommitNativeHookBatch(){
    std::lock_guard<std::recursive_mutex> lock(nativeHookMutex);
    if(nativeHookBatchDepth<=0)return !nativeHookRollbackFailed.load();
    --nativeHookBatchDepth;
    if(nativeHookBatchDepth>0)return true;
    if(nativeHookRollbackFailed.load())return false;
    size_t firstPending=nativeHookCount;
    for(size_t i=0;i<nativeHookCount;++i){
        if(!nativeHooks[i].applied){firstPending=i;break;}
    }
    if(firstPending==nativeHookCount)return true;

    SYSTEM_INFO system{};GetSystemInfo(&system);
    const uintptr_t pageSize=system.dwPageSize?static_cast<uintptr_t>(system.dwPageSize):4096u;
    struct UniquePage { uintptr_t base; void* address; SIZE_T size; DWORD protection; };
    UniquePage uniquePages[kMaxNativeHooks*2]{};
    size_t uniquePageCount=0;
    for(size_t i=firstPending;i<nativeHookCount;++i){
        auto& entry=nativeHooks[i];
        if(entry.applied)continue;
        for(size_t j=0;j<entry.pageCount;++j){
            const uintptr_t addr=reinterpret_cast<uintptr_t>(entry.pages[j].address);
            const uintptr_t pBase=addr-(addr%pageSize);
            bool found=false;
            for(size_t k=0;k<uniquePageCount;++k){
                if(uniquePages[k].base==pBase){found=true;break;}
            }
            if(!found){
                uniquePages[uniquePageCount++]={pBase,entry.pages[j].address,entry.pages[j].size,entry.pages[j].protection};
            }
        }
    }

    size_t widenedCount=0;
    bool protectOk=true;
    for(size_t k=0;k<uniquePageCount;++k){
        DWORD old=0;
        if(!CspVirtualProtect(uniquePages[k].address,uniquePages[k].size,PAGE_EXECUTE_READWRITE,&old)){
            protectOk=false;
            break;
        }
        ++widenedCount;
    }

    bool ok=protectOk;
    if(ok){
        NativeThreadFreeze freeze;
        for(size_t i=firstPending;i<nativeHookCount;++i){
            auto& entry=nativeHooks[i];
            if(entry.applied)continue;
            if(memcmp(entry.target,entry.original,entry.size)!=0){
                ok=false;
                break;
            }
        }
        if(ok){
            for(size_t i=firstPending;i<nativeHookCount;++i){
                auto& entry=nativeHooks[i];
                if(entry.applied)continue;
                memcpy(entry.target,entry.patch,entry.size);
                if(!FlushInstructionCache(GetCurrentProcess(),entry.target,entry.size))ok=false;
                freeze.RelocateIp(reinterpret_cast<uintptr_t>(entry.target),reinterpret_cast<uintptr_t>(entry.trampoline),entry.size);
                entry.applied=true;
            }
        }
    }

    for(size_t k=0;k<widenedCount;++k){
        DWORD ignored=0;
        if(!CspVirtualProtect(uniquePages[k].address,uniquePages[k].size,uniquePages[k].protection,&ignored))ok=false;
    }

    if(!ok){
        RollbackNativeHooks();
        return false;
    }
    return true;
}
struct NativeHookBatchScope {
    bool active=true;
    NativeHookBatchScope(){ BeginNativeHookBatch(); }
    bool Commit(){
        if(!active)return true;
        active=false;
        return CommitNativeHookBatch();
    }
    ~NativeHookBatchScope(){
        if(active){
            active=false;
            DiscardUnappliedNativeHooks();
        }
    }
    NativeHookBatchScope(const NativeHookBatchScope&)=delete;
    NativeHookBatchScope& operator=(const NativeHookBatchScope&)=delete;
};
// All callers provide complete instructions, without RIP-relative operands.
inline void* InstallNativeHook(void* target,void* hook,const unsigned char* expected,size_t n,void* originalStorage=nullptr){
    std::lock_guard<std::recursive_mutex> lock(nativeHookMutex);
    if(!target||!hook||!expected||n<12||n>32||nativeHookCount>=kMaxNativeHooks||nativeHookRollbackFailed.load()||!NativeBytesMatch(target,expected,n))return nullptr;
    const uintptr_t reqStart=reinterpret_cast<uintptr_t>(target);
    const uintptr_t reqEnd=reqStart+n;
    for(size_t i=0;i<nativeHookCount;++i){
        const uintptr_t curStart=reinterpret_cast<uintptr_t>(nativeHooks[i].target);
        const uintptr_t curEnd=curStart+nativeHooks[i].size;
        if(reqStart<curEnd&&curStart<reqEnd)return nullptr;
    }
    NativeHookRecord record{};record.target=target;record.size=n;record.applied=false;
    SYSTEM_INFO system{};GetSystemInfo(&system);
    for(uintptr_t at=reqStart,end=reqEnd;at<end;){
        MEMORY_BASIC_INFORMATION info{};
        if(record.pageCount>=2||!VirtualQuery(reinterpret_cast<void*>(at),&info,sizeof(info))||info.State!=MEM_COMMIT)return nullptr;
        uintptr_t pageEnd=at-(at%system.dwPageSize)+system.dwPageSize;
        SIZE_T length=(end<pageEnd?end:pageEnd)-at;
        record.pages[record.pageCount++]={reinterpret_cast<void*>(at),length,info.Protect};at+=length;
    }
    auto code=static_cast<unsigned char*>(VirtualAlloc(nullptr,64,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
    if(!code)return nullptr;
    auto jump=[](unsigned char* p,void* dest){p[0]=0x48;p[1]=0xb8;memcpy(p+2,&dest,8);p[10]=0xff;p[11]=0xe0;};
    memcpy(code,expected,n);
    // Returning from the copied prologue must preserve registers it just set.
    // JMP [RIP+0] carries its destination inline without clobbering RAX.
    auto resume=static_cast<unsigned char*>(target)+n;
    code[n]=0xff;code[n+1]=0x25;memset(code+n+2,0,4);memcpy(code+n+6,&resume,8);
    DWORD old;if(!VirtualProtect(code,64,PAGE_EXECUTE_READ,&old)){VirtualFree(code,0,MEM_RELEASE);return nullptr;}
    if(!FlushInstructionCache(GetCurrentProcess(),code,64)){VirtualFree(code,0,MEM_RELEASE);return nullptr;}
    unsigned char patch[32];memset(patch,0x90,n);jump(patch,hook);
    record.trampoline=code;
    memcpy(record.original,expected,n);memcpy(record.patch,patch,n);
    auto& entry=nativeHooks[nativeHookCount++];entry=record;
    if(nativeHookBatchDepth>0){
        if(originalStorage){memcpy(originalStorage,&code,sizeof(code));MemoryBarrier();}
        return code;
    }
    for(size_t i=0;i<entry.pageCount;++i){auto& page=entry.pages[i];
        if(!CspVirtualProtect(page.address,page.size,PAGE_EXECUTE_READWRITE,&old)){
            RollbackNativeHooks();VirtualFree(code,0,MEM_RELEASE);return nullptr;
        }
    }
    // Publish the callable original before another thread can reach the hook.
    // Callers retain this pointer after rollback because an in-flight callback
    // may still need it; trampoline storage is intentionally not reclaimed.
    if(originalStorage){memcpy(originalStorage,&code,sizeof(code));MemoryBarrier();}
    bool ok=true;
    {
        NativeThreadFreeze freeze;
        memcpy(target,patch,n);
        ok=FlushInstructionCache(GetCurrentProcess(),target,n)!=FALSE;
        freeze.RelocateIp(reinterpret_cast<uintptr_t>(target),reinterpret_cast<uintptr_t>(code),n);
        entry.applied=true;
    }
    DWORD ignored;
    for(size_t i=0;i<entry.pageCount;++i){auto& page=entry.pages[i];
        if(!CspVirtualProtect(page.address,page.size,page.protection,&ignored))ok=false;
    }
    if(!ok){RollbackNativeHooks();return nullptr;}
    return code;
}
