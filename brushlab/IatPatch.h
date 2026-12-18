#pragma once
#include <windows.h>
#include <cstdint>
#include <cstddef>

// Changes only selected import pointers in this process's exact host image.
// Callers must pin their replacement module and initialize originals BEFORE
// Publish. No export detour, input replay, native buffer write or automatic
// destructor unhook is performed. A failed transaction keeps callbacks valid.
namespace BrushLabIat {
constexpr unsigned MaxSlots=32;
struct Spec {uint32_t slotRva;const char* module;const char* name;void* replacement;};
struct Entry {void** slot=nullptr;void* original=nullptr;void* replacement=nullptr;DWORD protection=0;bool published=false;DWORD restoreTo=0;bool protectionDirty=false;};
inline BOOL RealProtect(void* p,SIZE_T n,DWORD protection,DWORD* old) noexcept {
    const DWORD before=GetLastError();
    if(VirtualProtect(p,n,protection,old))return TRUE;
    // Packed hosts (e.g. CSP 5.1.0) reject pseudo-handle VirtualProtect on mapped
    // image pages with ERROR_NOACCESS; fallback to real-handle VirtualProtectEx.
    if(HANDLE process=OpenProcess(PROCESS_VM_OPERATION,FALSE,GetCurrentProcessId())){
        const BOOL ok=VirtualProtectEx(process,p,n,protection,old);
        const DWORD err=GetLastError();
        CloseHandle(process);
        SetLastError(ok?before:err);
        return ok;
    }
    return FALSE;
}
inline void* RealExchange(void* volatile* p,void* value,void* expected) noexcept {return InterlockedCompareExchangePointer(p,value,expected);}
struct Operations {
    BOOL (*protect)(void*,SIZE_T,DWORD,DWORD*) noexcept=RealProtect;
    void* (*exchange)(void* volatile*,void*,void*) noexcept=RealExchange;
};
inline bool Range(uint32_t image,uint64_t rva,uint64_t size) noexcept {return rva<image&&size<=uint64_t(image)-rva;}
inline unsigned Lower(unsigned c) noexcept {return c>='A'&&c<='Z'?c+('a'-'A'):c;}
inline bool TextEqual(uintptr_t base,uint32_t image,uint32_t rva,const char* wanted,bool insensitive) noexcept {
    for(unsigned n=0;n<256;++n){
        if(!Range(image,uint64_t(rva)+n,1))return false;
        const unsigned a=*reinterpret_cast<const unsigned char*>(base+uint64_t(rva)+n),b=static_cast<unsigned char>(wanted[n]);
        if((insensitive?Lower(a):a)!=(insensitive?Lower(b):b))return false;
        if(!a)return true;
    }return false;
}
inline bool ImportMatches(uintptr_t base,uint32_t image,const IMAGE_DATA_DIRECTORY& imports,const Spec& spec) noexcept {
    if(!imports.VirtualAddress||imports.Size<sizeof(IMAGE_IMPORT_DESCRIPTOR)||!Range(image,imports.VirtualAddress,imports.Size))return false;
    const unsigned maximum=imports.Size/sizeof(IMAGE_IMPORT_DESCRIPTOR);
    for(unsigned d=0;d<maximum&&d<4096;++d){
        const auto* descriptor=reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base+imports.VirtualAddress+size_t(d)*sizeof(IMAGE_IMPORT_DESCRIPTOR));
        if(!descriptor->Name)return false;
        if(!TextEqual(base,image,descriptor->Name,spec.module,true))continue;
        if(!descriptor->OriginalFirstThunk||!descriptor->FirstThunk||spec.slotRva<descriptor->FirstThunk||(spec.slotRva-descriptor->FirstThunk)%8)continue;
        const uint32_t index=(spec.slotRva-descriptor->FirstThunk)/8;
        if(index>=65536||!Range(image,uint64_t(descriptor->OriginalFirstThunk)+uint64_t(index)*8,8))continue;
        // Reject an index after a terminator rather than interpreting unrelated
        // bytes following the named import array as another import.
        bool terminated=false;
        for(uint32_t n=0;n<=index;++n){
            const auto rva=uint64_t(descriptor->OriginalFirstThunk)+uint64_t(n)*8;
            if(!Range(image,rva,8)||!*reinterpret_cast<const uint64_t*>(base+rva)){terminated=true;break;}
        }
        if(terminated)continue;
        const auto lookup=*reinterpret_cast<const uint64_t*>(base+descriptor->OriginalFirstThunk+uint64_t(index)*8);
        if(IMAGE_SNAP_BY_ORDINAL64(lookup)||lookup>0xffffffffu||!Range(image,lookup,3))continue;
        if(TextEqual(base,image,uint32_t(lookup)+2,spec.name,false))return true;
    }return false;
}
struct PrepareOptions {
    bool allowPackedRuntimeFallback = false;
    uint32_t rdataBegin = 0;
    uint32_t rdataEnd = 0;
};
inline DWORD WritableProtectFor(DWORD originalProtect) noexcept {
    switch (originalProtect) {
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
        return PAGE_EXECUTE_READWRITE;
    default:
        return PAGE_READWRITE;
    }
}
inline bool ImportPageAllowed(DWORD protect, bool allowPackedRuntimeFallback) noexcept {
    if (protect == PAGE_READONLY || protect == PAGE_READWRITE || protect == PAGE_WRITECOPY) return true;
    if (allowPackedRuntimeFallback &&
        (protect == PAGE_EXECUTE_READ || protect == PAGE_EXECUTE_READWRITE || protect == PAGE_EXECUTE_WRITECOPY)) {
        return true;
    }
    return false;
}
struct Transaction {
    Entry entries[MaxSlots]{};unsigned count=0;const char* error="not_prepared";
    unsigned failedIndex=~0u;uint32_t failedSlotRva=0;
    bool prepared=false,protectionRestored=true,rollbackComplete=true,publicationAttempted=false;
    Operations operations;
    explicit Transaction(Operations ops={}) noexcept:operations(ops){}
    Transaction(const Transaction&)=delete;Transaction& operator=(const Transaction&)=delete;
    bool Prepare(uintptr_t base,const Spec* specs,unsigned n,PrepareOptions opts={}) noexcept {
        failedIndex=~0u;failedSlotRva=0;
        if(prepared||count){error="already_prepared";return false;}
        if(!base||!specs||!n||n>MaxSlots||!operations.protect||!operations.exchange){error="invalid_request";return false;}
        __try {
            const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            if(dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<=0||dos->e_lfanew>0x100000){error="bad_dos";return false;}
            const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
            if(pe->Signature!=IMAGE_NT_SIGNATURE||pe->FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64||pe->FileHeader.SizeOfOptionalHeader<sizeof(IMAGE_OPTIONAL_HEADER64)||pe->OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC||
                pe->OptionalHeader.SizeOfImage<4096||pe->OptionalHeader.SizeOfImage>0x80000000u||pe->OptionalHeader.NumberOfRvaAndSizes<=IMAGE_DIRECTORY_ENTRY_IMPORT){error="bad_pe";return false;}
            const auto image=pe->OptionalHeader.SizeOfImage;
            for(unsigned i=0;i<n;++i){
                const auto& s=specs[i];failedIndex=i;failedSlotRva=s.slotRva;
                if(!s.module||!s.name||!s.replacement||s.slotRva%sizeof(void*)||!Range(image,s.slotRva,sizeof(void*))){error="invalid_slot";return false;}
                for(unsigned j=0;j<i;++j)if(specs[j].slotRva==s.slotRva){error="duplicate_slot";return false;}
                const bool importDirMatched=ImportMatches(base,image,pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT],s);
                if(!importDirMatched){
                    if(!opts.allowPackedRuntimeFallback){error="import_name_mismatch";return false;}
                    // Packed hosts (e.g. CSP 5.1.0) keep only a stub PE Import Directory while the
                    // runtime unpacker resolves the real IAT directly inside verified .rdata bounds.
                    // Require slotRva strictly inside [rdataBegin, rdataEnd) AND exact live pointer
                    // equality against GetProcAddress(s.module, s.name) below.
                    if(opts.rdataBegin>=opts.rdataEnd||s.slotRva<opts.rdataBegin||
                        uint64_t(s.slotRva)+sizeof(void*)>opts.rdataEnd){error="packed_slot_outside_rdata";return false;}
                }
                const auto dependency=GetModuleHandleA(s.module);const auto original=dependency?reinterpret_cast<void*>(GetProcAddress(dependency,s.name)):nullptr;
                auto** slot=reinterpret_cast<void**>(base+s.slotRva);
                if(!original||original==s.replacement||*slot!=original){error="existing_import_override";return false;}
                MEMORY_BASIC_INFORMATION memory{};
                if(VirtualQuery(slot,&memory,sizeof memory)!=sizeof memory||memory.State!=MEM_COMMIT||memory.Type!=MEM_IMAGE||memory.AllocationBase!=reinterpret_cast<void*>(base)||
                    !ImportPageAllowed(memory.Protect,opts.allowPackedRuntimeFallback)||
                    reinterpret_cast<uintptr_t>(slot)+sizeof(void*)>reinterpret_cast<uintptr_t>(memory.BaseAddress)+memory.RegionSize){error="invalid_import_page";return false;}
                MEMORY_BASIC_INFORMATION code{};
                if(VirtualQuery(s.replacement,&code,sizeof code)!=sizeof code||code.State!=MEM_COMMIT||code.Protect&PAGE_GUARD||
                    !(code.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))){error="replacement_not_executable";return false;}
                entries[i]={slot,original,s.replacement,memory.Protect,false};
            }
            failedIndex=~0u;failedSlotRva=0;
            count=n;prepared=true;error="prepared";return true;
        }__except(EXCEPTION_EXECUTE_HANDLER){error="unreadable_metadata";return false;}
    }
    bool RestoreProtection(Entry& e) noexcept {
        if(!e.protectionDirty)return true;
        DWORD ignored=0;
        // Only a bounded retry, on the rare explicit enable/rollback path.
        if(operations.protect(e.slot,sizeof(void*),e.restoreTo,&ignored)||operations.protect(e.slot,sizeof(void*),e.restoreTo,&ignored)){e.protectionDirty=false;return true;}
        protectionRestored=false;return false;
    }
    bool Rollback() noexcept {
        bool ok=true;
        for(unsigned n=count;n>0;--n){auto& e=entries[n-1];if(!e.published&&!e.protectionDirty)continue;
            if(e.published){
                DWORD old=0;
                const DWORD writableProtect=WritableProtectFor(e.protection);
                if(operations.protect(e.slot,sizeof(void*),writableProtect,&old)){
                    if(!e.protectionDirty)e.restoreTo=old;
                    e.protectionDirty=true;
                    const auto previous=operations.exchange(reinterpret_cast<void* volatile*>(e.slot),e.original,e.replacement);
                    if(previous==e.replacement||previous==e.original)e.published=false;else ok=false;
                }else ok=false;
            }
            if(!RestoreProtection(e))ok=false;
        }
        protectionRestored=true;
        for(unsigned n=0;n<count;++n)if(entries[n].protectionDirty)protectionRestored=false;
        rollbackComplete=ok;return ok;
    }
    bool Publish() noexcept {
        if(!prepared){error="not_prepared";return false;}
        if(publicationAttempted){error="publication_already_attempted";return false;}
        publicationAttempted=true;
        for(unsigned n=0;n<count;++n)if(entries[n].published){error="already_published";return false;}
        for(unsigned n=0;n<count;++n){auto& e=entries[n];DWORD old=0;
            const DWORD writableProtect=WritableProtectFor(e.protection);
            if(!operations.protect(e.slot,sizeof(void*),writableProtect,&old)){error="make_writable_failed";Rollback();return false;}
            e.restoreTo=old;e.protectionDirty=true;
            if(old!=e.protection){
                RestoreProtection(e);error="page_protection_changed";Rollback();return false;
            }
            const auto previous=operations.exchange(reinterpret_cast<void* volatile*>(e.slot),e.replacement,e.original);
            e.published=previous==e.original;
            const bool restored=RestoreProtection(e);
            if(!e.published||!restored){error=e.published?"restore_protection_failed":"import_changed_before_publish";Rollback();return false;}
        }
        error="published";return true;
    }
};
}
