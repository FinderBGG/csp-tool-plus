# Local Modifications to Vendored MinHook (`third_party/minhook/`)

- **Upstream Repository**: https://github.com/TsudaKageyu/minhook
- **Upstream Baseline**: tag `v1.3.4`, immutable commit `c3fcafdc10146beb5919319d0683e44e3c30d537`
- **License**: BSD-2-Clause (MinHook by Tsuda Kageyu; HDE 32/64 by Vyacheslav Patkov — full texts retained verbatim in `LICENSE.txt` and `THIRD_PARTY_NOTICES.md`)
- **Maintainer**: xxluer (CSP Tool PLUS)
- **File Diff Status**: 15 of 16 files are byte-identical to upstream `v1.3.4` (`AUTHORS.txt`, `LICENSE.txt`, `README.md`, `include/MinHook.h`, `src/buffer.c`, `src/buffer.h`, `src/trampoline.c`, `src/trampoline.h`, `src/hde/*`).

## Modified File: `src/hook.c`

- **Upstream `v1.3.4` Git blob**: `68a006a768c884372a34ee34043e20db079deba6`
- **Modified Git blob**: `adcb0647a585fb7808391a1926cf05f43cd5c505`
- **Change Summary** (lines 393–413, 429, 453):
  - Added static helper `VirtualProtectCompat(LPVOID, SIZE_T, DWORD, PDWORD)` and replaced the two direct `VirtualProtect(...)` calls inside `EnableHookLL(...)` with `VirtualProtectCompat(...)`.
  - First calls standard `VirtualProtect(...)` (zero overhead on unpacked hosts).
  - On failure, opens a real handle via `OpenProcess(PROCESS_VM_OPERATION, FALSE, GetCurrentProcessId())` and invokes `VirtualProtectEx(...)` before restoring `LastError` and closing the handle.
- **Rationale**: Packed Windows host binaries reject `VirtualProtect()` when invoked via the current-process pseudo-handle (`-1`) on mapped image pages (`ERROR_NOACCESS`), whereas `VirtualProtectEx()` with a real `PROCESS_VM_OPERATION` handle succeeds cleanly using kernel syscalls only (safe while peer threads are frozen by MinHook's `Freeze()`).
- **Regression Verification**:
  - PE import gate (`build/audit_zero_upstream.py` Gate 4 & `installer/build_unified.py`) asserts both `VirtualProtectEx` and `OpenProcess` are imported by `CSPPlusCore.dll` and `CSP_BrushLab.dll`.
  - Unit tests (`core_api_tests` / `CspVirtualProtect` & BrushLab hook tests) exercise MinHook enable/disable round-trips.
