// Dedicated storage for the manually mapped ORIGINAL R67 machine code in a
// private oracle process. This is never loaded or written into CSP.
#include <windows.h>
#include <cstdint>
#include <intrin.h>
extern "C" unsigned long _tls_index;
__declspec(thread) __declspec(align(64)) unsigned char privateStorage[2*1024*1024];
extern "C" __declspec(dllexport) unsigned long Index(){return _tls_index;}
extern "C" __declspec(dllexport) void* Storage(){return privateStorage;}
extern "C" __declspec(dllexport) void* TlsBase(){return reinterpret_cast<void**>(__readgsqword(0x58))[_tls_index];}
