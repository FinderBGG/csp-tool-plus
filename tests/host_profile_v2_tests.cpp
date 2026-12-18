#include "HostProfileV2Loader.h"
#include "ChannelBBindings.h"
#include "T1RuntimeScanner.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace CspProfileV2;

static constexpr char kFake520Sha[] = "4363ae9de259378fd1618da93ac90a7da4fcdbf6867b2dc52ded73c321ca33c0";

static std::string MakeSampleProfileJson(
    const char* sha,
    uint32_t rev,
    uint32_t minAbi,
    uint32_t maxAbi,
    bool forceOverride = false) {
    char header[512]{};
    sprintf_s(header,
        R"({
  "schemaVersion": 2,
  "profileRevision": %u,
  "minPluginAbi": %u,
  "maxPluginAbi": %u,
  "forceOverride": %s,
  "generatedAt": "2026-12-03T00:00:00Z",
  "host": {
    "sha256": "%s",
    "codeSectionHash": "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
    "family": "csp_ex",
    "version": "5.2.0.0",
    "displayName": "CLIP STUDIO PAINT 5.2.0",
    "isPacked": false
  },)",
        rev, minAbi, maxAbi, forceOverride ? "true" : "false", sha);

    std::string body = R"(
  "resources": {
    "mainMenuHelpItemId": "0x000d0164",
    "workTimeDurationItemId": "0x007c0040",
    "prefDialogResId": "0x00be0001"
  },
  "vtables": {
    "PWPopupButton": "0x4599400",
    "PWEditBox": "0x4598248"
  },
  "dataRefs": {
    "commandQueryEventGlobal": {
      "dataRva": "0x555f1c8",
      "refInsnRva": "0x1000",
      "refPattern": "48 8d 0d ?? ?? ?? ?? e8",
      "dispOffset": 3
    },
    "nativeWindowHandleGlobal": {
      "dataRva": "0x5560000",
      "refInsnRva": "0x1010",
      "refPattern": "48 8b 05 ?? ?? ?? ??",
      "dispOffset": 3
    }
  },
  "offsets": {
    "PWMenuItem.mnemonic": "0x40",
    "PWMenuItem.ellipsis": "0x78",
    "PWMenuItem.submenu": "0xb0",
    "PWEditBox.textInput": "0x240"
  },
  "modules": {
    "channelB.idleGate": {
      "tier": "T1",
      "verified": true,
      "rvas": {
        "resetTimer": "0x1100",
        "idleCompare": "0x1140"
      },
      "guards": [
        { "rva": "0x1100", "kind": "prologue", "pattern": "48 89 5c 24 08 57 48 83 ec ?? 48 8b d9" },
        { "rva": "0x1140", "kind": "patchSite", "pattern": "48 b9 00 b0 8e f0 1b 00 00 00" }
      ]
    },
    "channelB.workTimeDisplay": {
      "tier": "T1",
      "verified": true,
      "rvas": {
        "formatWorkTime": "0x1200",
        "findChild": "0x1210",
        "staticSetText": "0x1220",
        "pwStringInit": "0x1230",
        "pwStringResize": "0x1240",
        "pwStringDestroy": "0x1250",
        "sharedRelease": "0x1260"
      },
      "guards": [
        { "rva": "0x1200", "kind": "prologue", "pattern": "48 89 5c 24 20 55 56 57 41 54 41 55 41 56" }
      ]
    },
    "channelB.menu": {
      "tier": "T1",
      "verified": true,
      "rvas": {
        "loadMenu": "0x1300",
        "dispatch": "0x1320",
        "execute": "0x1340",
        "buildShortcutCatalog": "0x1360",
        "shortcutTraverse": "0x1380",
        "shortcutAppendRoot": "0x13a0",
        "operatorNew": "0x13b0",
        "menuInit": "0x13c0",
        "sharedCreateControl": "0x13d0",
        "sharedRelease": "0x1260",
        "menuItemCreate": "0x13e0",
        "menuItemSetSubmenu": "0x13f0",
        "menuInsertItem": "0x1400",
        "registerCommand": "0x1410",
        "pwStringInit": "0x1230",
        "pwStringResize": "0x1240",
        "pwStringDestroy": "0x1250",
        "eventGetType": "0x1420",
        "isCommandEventType": "0x1430",
        "cmdParamUnpack": "0x1440",
        "cmdParamDestroy": "0x1450",
        "cmdParamPack": "0x1460",
        "cmdParamSetEnabled": "0x1470",
        "getAtomId": "0x1480",
        "makeSeparator": "0x1490",
        "setChecked": "0x14a0"
      },
      "guards": [
        { "rva": "0x1300", "kind": "prologue", "pattern": "48 89 5c 24 20 55 56 57 41 54 41 55 41 56" },
        { "rva": "0x1320", "kind": "prologue", "pattern": "40 53 55 56 57 41 54 41 56 41 57 48 81 ec ?? ?? 00 00" },
        { "rva": "0x1340", "kind": "prologue", "pattern": "40 55 53 56 57 41 56 48 8d 6c 24 90 48 81 ec 70 01 00 00" },
        { "rva": "0x1360", "kind": "prologue", "pattern": "40 55 53 56 57 41 54 41 55 41 56 41 57" },
        { "rva": "0x1380", "kind": "prologue", "pattern": "48 89 5c 24 08 48 89 54 24 10 55 56 57" },
        { "rva": "0x1490", "kind": "prologue", "pattern": "48 89 4c 24 08 53 48 83 ec 20 48 8b d9 b9 c0 00" },
        { "rva": "0x14a0", "kind": "prologue", "pattern": "89 51 18 c7 41 1c 01 00 00 00 c3" }
      ],
      "constants": {
        "enableOklabCommands": false,
        "enableFlipPivotCommands": false
      }
    },
    "channelB.nativePrefEditBox": {
      "tier": "T1",
      "verified": true,
      "rvas": { "editBoxGetLiveText": "0x1500" },
      "guards": [
        {
          "rva": "0x1500",
          "kind": "offsetInsn",
          "pattern": "48 81 c1 ?? ?? ?? ?? 48 8b 01 48 ff 60 10",
          "offsetCheck": { "insOffset": 3, "expectedDisp": "0x240" }
        },
        {
          "rva": "0x1520",
          "kind": "offsetInsn",
          "pattern": "48 8b 41 ?? c3",
          "offsetCheck": { "insOffset": 3, "expectedDisp": "0x20", "dispSize": 1 }
        }
      ]
    },
    "channelB.vhsv": {
      "tier": "T2",
      "verified": true,
      "rvas": { "drawWheel": "0x1600" },
      "guards": [
        {
          "rva": "0x1600",
          "kind": "callSite",
          "pattern": "e8 ?? ?? ?? ??",
          "dispOffset": 1,
          "expectedTargetRva": "0x2000"
        },
        {
          "rva": "0x1610",
          "kind": "callSite",
          "pattern": "e8 ?? ?? ?? ??",
          "dispOffset": 1,
          "expectedTargetRva": "0x1200"
        }
      ]
    },
    "channelB.nativeSkin": {
      "tier": "T1",
      "verified": true,
      "constants": {
        "palettePanelIdx": 6,
        "paletteTextIdx": 7,
        "paletteControlIdx": 20,
        "infoIconRect": [60, 40, 92, 72],
        "checkIconRect": [0, 180, 15, 195],
        "mixAtoms": ["mix_pick", "mix_zoom"]
      }
    },
    "channelA.core": {
      "tier": "T2",
      "verified": true,
      "rvas": {
        "HSV_SkipTimer": "0x2d93ce6",
        "UDMPluginUnlockAddrVec": ["0x2d1c927", "0x2d1d3e5"]
      },
      "guards": [
        { "rva": "0x1700", "kind": "patchSite", "pattern": "0f 85 ?? ?? ?? ??" }
      ]
    }
  }
})";
    return std::string(header) + body;
}

static void TestJsonParsingAndSchemaValidation() {
    HostProfileV2 p{};
    std::string err;
    const std::string json = MakeSampleProfileJson(kFake520Sha, 3, 2, 2);
    assert(ParseHostProfileV2Json(json, p, &err));
    assert(p.schemaVersion == 2);
    assert(p.profileRevision == 3);
    assert(p.host.sha256 == kFake520Sha);
    assert(p.host.family == HostFamily::CspEx);
    assert(p.host.productVersion == "5.2.0.0");
    assert(p.Resource("mainMenuHelpItemId") == 0x000d0164u);
    assert(p.Resource("workTimeDurationItemId") == 0x007c0040u);
    assert(p.Vtable("PWEditBox") == 0x4598248u);
    assert(p.Offset("PWEditBox.textInput") == 0x240u);

    // Check dataRefs parsed into DataRef guards
    const auto* qRef = p.DataRef("commandQueryEventGlobal");
    assert(qRef != nullptr);
    assert(qRef->dataRva == 0x555f1c8u);
    assert(qRef->guard.kind == GuardKind::DataRef);
    assert(qRef->guard.rva == 0x1000u);
    assert(qRef->guard.dispOffset == 3);
    assert(qRef->guard.expectedTargetRva == 0x555f1c8u);

    // Check module constants & RVA arrays
    const auto* coreMod = p.Module("channelA.core");
    assert(coreMod && coreMod->verified);
    assert(coreMod->Rva("HSV_SkipTimer") == 0x2d93ce6u);
    assert(coreMod->rvaArrays.at("UDMPluginUnlockAddrVec").size() == 2);
    assert(coreMod->rvaArrays.at("UDMPluginUnlockAddrVec")[1] == 0x2d1d3e5u);

    const auto* skinMod = p.Module("channelB.nativeSkin");
    assert(skinMod && skinMod->IntConst("paletteControlIdx") == 20);
    assert(skinMod->intArrayConstants.at("infoIconRect").size() == 4);
    assert(skinMod->intArrayConstants.at("infoIconRect")[2] == 92);
    assert(skinMod->stringArrayConstants.at("mixAtoms").size() == 2);
    assert(skinMod->stringArrayConstants.at("mixAtoms")[1] == "mix_zoom");

    // Extract T1 bindings from external 5.2.0 JSON (without CspHost::Select!)
    IdleGateBinding ig{};
    assert(ExtractIdleGateBinding(p, ig) && ig.present && ig.rvaResetTimer == 0x1100u);
    WorkTimeDisplayBinding wt{};
    assert(ExtractWorkTimeDisplayBinding(p, wt) && wt.present && wt.durationItemId == 0x7c0040u);
    MenuBinding mb{};
    assert(ExtractMenuBinding(p, mb) && mb.present);
    assert(mb.rvaCommandQueryEventGlobal == 0x555f1c8u);
    assert(mb.hasGuardQueryEventGlobal);
    assert(mb.hasGuardMakeSeparator && mb.hasGuardSetChecked);
    assert(!mb.capOklabCommands && !mb.capFlipPivotCommands && !mb.capLayerLabelCommand);

    // Reject malformed schemaVersion, bad sha256, zero revision
    HostProfileV2 bad{};
    assert(!ParseHostProfileV2Json(R"({"schemaVersion":1,"profileRevision":1,"host":{"sha256":"4363ae9de259378fd1618da93ac90a7da4fcdbf6867b2dc52ded73c321ca33c0"}})", bad));
    assert(!ParseHostProfileV2Json(R"({"schemaVersion":2,"profileRevision":0,"host":{"sha256":"4363ae9de259378fd1618da93ac90a7da4fcdbf6867b2dc52ded73c321ca33c0"}})", bad));
    assert(!ParseHostProfileV2Json(R"({"schemaVersion":2,"profileRevision":1,"host":{"sha256":"not_a_sha"}})", bad));
}

static void TestCandidateSelectionAntiShadow() {
    HostProfileV2 appDataOld{}, installNew{}, builtinV1{}, incompatibleAbi{}, wrongSha{}, appDataForce{};
    assert(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2, false), appDataOld));
    appDataOld.source = ProfileSource::AppDataJson;

    assert(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 2, 2, 2, false), installNew));
    installNew.source = ProfileSource::InstallJson;

    assert(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2, false), builtinV1));
    builtinV1.source = ProfileSource::Builtin;

    assert(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 99, 3, 4, false), incompatibleAbi));
    incompatibleAbi.source = ProfileSource::AppDataJson;

    assert(ParseHostProfileV2Json(MakeSampleProfileJson(Csp515::Hash, 50, 2, 2, false), wrongSha));
    wrongSha.source = ProfileSource::AppDataJson;

    // 1. Stale AppData (rev=1) MUST NOT shadow newer official Install (rev=2); ABI=3..4 and wrong SHA ignored!
    {
        std::vector<HostProfileV2> cands = {appDataOld, installNew, builtinV1, incompatibleAbi, wrongSha};
        const auto* best = SelectBestProfileCandidate(cands, kFake520Sha, kPluginAbiVersion);
        assert(best != nullptr);
        assert(best->source == ProfileSource::InstallJson);
        assert(best->profileRevision == 2);
    }

    // 2. Equal revision tie-break: AppData > Install > Builtin
    {
        HostProfileV2 appDataRev2{};
        assert(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 2, 2, 2, false), appDataRev2));
        appDataRev2.source = ProfileSource::AppDataJson;
        std::vector<HostProfileV2> cands = {builtinV1, installNew, appDataRev2};
        const auto* best = SelectBestProfileCandidate(cands, kFake520Sha, kPluginAbiVersion);
        assert(best != nullptr);
        assert(best->source == ProfileSource::AppDataJson);
        assert(best->profileRevision == 2);
    }

    // 3. Explicit dev forceOverride wins over higher normal revision
    {
        assert(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2, true), appDataForce));
        appDataForce.source = ProfileSource::AppDataJson;
        std::vector<HostProfileV2> cands = {installNew, appDataForce};
        const auto* best = SelectBestProfileCandidate(cands, kFake520Sha, kPluginAbiVersion);
        assert(best != nullptr);
        assert(best->forceOverride && best->source == ProfileSource::AppDataJson && best->profileRevision == 1);
    }
}

static void TestAllFiveGuardKinds() {
    HostProfileV2 p{};
    assert(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2), p));

    // Virtual fake host image of 0x3000 bytes
    std::vector<uint8_t> mem(0x3000, 0xCC);
    const uintptr_t fakeBase = 0x10000000ull;
    auto reader = [&](uintptr_t addr, void* out, size_t size) -> bool {
        if (addr < fakeBase || addr - fakeBase + size > mem.size()) return false;
        std::memcpy(out, mem.data() + (addr - fakeBase), size);
        return true;
    };

    // 1. Prologue with wildcard stack size (0x60 instead of 0x50)
    const uint8_t liveReset[13] = {0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x60,0x48,0x8b,0xd9};
    std::memcpy(mem.data() + 0x1100, liveReset, sizeof(liveReset));
    const uint8_t liveCmp[10] = {0x48,0xb9,0x00,0xb0,0x8e,0xf0,0x1b,0,0,0};
    std::memcpy(mem.data() + 0x1140, liveCmp, sizeof(liveCmp));

    IdleGateBinding ig{};
    assert(ExtractIdleGateBinding(p, ig));
    uint8_t captured[32]{};
    assert(VerifyGuardAndRead(fakeBase, ig.guardReset, reader, captured) == ModuleStatus::Ready);
    assert(captured[9] == 0x60); // Live wildcard byte preserved for trampoline!
    assert(VerifyGuardAndRead(fakeBase, ig.guardCompare, reader) == ModuleStatus::Ready);

    // Tamper 1 byte in PatchSite -> GuardMismatch
    mem[0x1140 + 4] ^= 0x01;
    assert(VerifyGuardAndRead(fakeBase, ig.guardCompare, reader) == ModuleStatus::GuardMismatch);

    // 2. OffsetInsn (disp32 = 0x240 and disp8 = 0x20)
    const auto* editMod = p.Module("channelB.nativePrefEditBox");
    assert(editMod && editMod->guards.size() == 2);
    const uint8_t insnDisp32[14] = {0x48,0x81,0xc1,0x40,0x02,0x00,0x00,0x48,0x8b,0x01,0x48,0xff,0x60,0x10};
    const uint8_t insnDisp8[5]   = {0x48,0x8b,0x41,0x20,0xc3};
    std::memcpy(mem.data() + 0x1500, insnDisp32, sizeof(insnDisp32));
    std::memcpy(mem.data() + 0x1520, insnDisp8, sizeof(insnDisp8));
    assert(VerifyGuards(fakeBase, editMod->guards, reader) == ModuleStatus::Ready);

    // Drift struct offset 0x240 -> 0x248 -> OffsetMismatch!
    mem[0x1500 + 3] = 0x48;
    assert(VerifyGuardAndRead(fakeBase, editMod->guards[0], reader) == ModuleStatus::OffsetMismatch);
    mem[0x1500 + 3] = 0x40;
    // Drift disp8 0x20 -> 0x28 -> OffsetMismatch!
    mem[0x1520 + 3] = 0x28;
    assert(VerifyGuardAndRead(fakeBase, editMod->guards[1], reader) == ModuleStatus::OffsetMismatch);

    // 3. CallSite (forward e8 0x1600 -> 0x2000; backward e8 0x1610 -> 0x1200)
    const auto* vhsvMod = p.Module("channelB.vhsv");
    assert(vhsvMod && vhsvMod->guards.size() == 2);
    auto writeCall = [&](uint32_t site, uint32_t target) {
        mem[site] = 0xe8;
        int32_t rel = static_cast<int32_t>(static_cast<int64_t>(target) - static_cast<int64_t>(site + 5));
        std::memcpy(mem.data() + site + 1, &rel, 4);
    };
    writeCall(0x1600, 0x2000);
    writeCall(0x1610, 0x1200);
    assert(VerifyGuards(fakeBase, vhsvMod->guards, reader) == ModuleStatus::Ready);

    // Wrong call target even though opcode is still e8 -> GuardMismatch!
    writeCall(0x1600, 0x2010);
    assert(VerifyGuardAndRead(fakeBase, vhsvMod->guards[0], reader) == ModuleStatus::GuardMismatch);

    // 4. DataRef (48 8d 0d disp32 e8 at 0x1000 pointing to 0x555f1c8; nextIp = 0x1007)
    const auto* qRef = p.DataRef("commandQueryEventGlobal");
    assert(qRef != nullptr);
    mem[0x1000] = 0x48; mem[0x1001] = 0x8d; mem[0x1002] = 0x0d; mem[0x1007] = 0xe8;
    int32_t disp = static_cast<int32_t>(static_cast<int64_t>(0x555f1c8u) - static_cast<int64_t>(0x1000u + 7u));
    std::memcpy(mem.data() + 0x1003, &disp, 4);
    assert(VerifyDataRef(fakeBase, *qRef, reader) == ModuleStatus::Ready);

    // Shift global address by +8 -> GuardMismatch!
    disp += 8;
    std::memcpy(mem.data() + 0x1003, &disp, 4);
    assert(VerifyDataRef(fakeBase, *qRef, reader) == ModuleStatus::GuardMismatch);
}

static void TestBuiltinProfileParity() {
    // Verify all 5 compiled built-in profiles synthesize cleanly without mutating CspHost::selected!
    CspHost::selected.store(CspHost::Kind::Unknown);

    struct Expect {
        const char* sha;
        uint32_t helpId;
        uint32_t durationId;
        uint8_t catGuardLen;
        bool expectFlipCap;
        bool expectSep;
    };
    const Expect cases[] = {
        {Csp515::Hash,                0x000d0164u, 0x7c0040u, 21, true,  true},
        {CspHost::Csp510Hash,         0x000d0164u, 0x7c0040u, 21, false, false},
        {CspHost::Csp510OriginalHash, 0x000d0164u, 0x7c0040u, 21, false, false},
        {Csp501::Hash,                0x000d0164u, 0x7a0040u, 21, false, false},
        {CspHost::Udm405Hash,         0x000d0160u, 0x790040u, 13, false, false},
    };
    for (const auto& tc : cases) {
        HostProfileV2 prof{};
        assert(TryBuildBuiltinProfileV2(tc.sha, prof));
        assert(CspHost::selected.load() == CspHost::Kind::Unknown); // Must stay side-effect-free!
        IdleGateBinding ig{};
        WorkTimeDisplayBinding wt{};
        MenuBinding mb{};
        NativeSkinBinding sb{};
        assert(ExtractIdleGateBinding(prof, ig) && ig.present);
        assert(ExtractWorkTimeDisplayBinding(prof, wt) && wt.present && wt.durationItemId == tc.durationId);
        assert(ExtractMenuBinding(prof, mb) && mb.present);
        assert(mb.helpItemId == tc.helpId);
        assert(mb.guardShortcutCatalog.len == tc.catGuardLen);
        assert(mb.capFlipPivotCommands == tc.expectFlipCap);
        assert((mb.rvaMakeSeparator != 0) == tc.expectSep);
        assert(ExtractNativeSkinBinding(prof, sb) && sb.present);
    }
    // CSP 5.1.5 exact separator & setChecked RVAs
    HostProfileV2 p515{};
    assert(TryBuildBuiltinProfileV2(Csp515::Hash, p515));
    MenuBinding m515{};
    assert(ExtractMenuBinding(p515, m515));
    assert(m515.rvaMakeSeparator == 0x1a75730u && m515.rvaSetChecked == 0x1a3b120u);
    assert(m515.rvaLoadMenu == static_cast<uint32_t>(Csp515::Rva(0x1a3c6c0)));
}

static void TestCrashGuardSentinel(const std::wstring& tempDir) {
    CreateDirectoryW(tempDir.c_str(), nullptr);
    const std::wstring lockPath = tempDir + L"\\init.lock";
    const std::wstring statePath = tempDir + L"\\crash-guard.ini";
    DeleteFileW(lockPath.c_str());
    DeleteFileW(statePath.c_str());

    const uint64_t kCreate1 = 133000000000000001ull;
    const uint64_t kCreate2 = 133000000000000002ull;

    // 1. Healthy startup + MarkHealthy deletes lock, 0 crashes
    {
        CrashGuardSentinel g;
        assert(g.EvaluateOnStartup(lockPath, statePath, 1001, kCreate1, 100, kFake520Sha, 1,
                                   [](uint32_t, uint64_t) { return false; }));
        assert(!g.RecordedCrashOnThisLaunch() && g.TotalCrashes() == 0 && !g.GlobalSafeMode());
        g.UpdateStage("channelB.menu");
        g.MarkHealthy();
        assert(GetFileAttributesW(lockPath.c_str()) == INVALID_FILE_ATTRIBUTES);
    }

    // 2. Simulate crash inside channelB.canvasFlip (lock left behind), then next launch checks live PID+creationTime
    {
        CrashGuardSentinel crash1;
        assert(crash1.EvaluateOnStartup(lockPath, statePath, 2001, kCreate1, 200, kFake520Sha, 1,
                                        [](uint32_t, uint64_t) { return false; }));
        assert(crash1.UpdateStage("channelB.canvasFlip"));
        // Process dies without MarkHealthy()!
    }

    // 2a. If PID 2001 with EXACT same creationTime is still running (multi-instance), do NOT count crash!
    {
        CrashGuardSentinel aliveCheck;
        assert(aliveCheck.EvaluateOnStartup(lockPath, statePath, 2002, kCreate2, 250, kFake520Sha, 1,
                                            [&](uint32_t pid, uint64_t ct) { return pid == 2001 && ct == kCreate1; }));
        assert(!aliveCheck.RecordedCrashOnThisLaunch() && aliveCheck.TotalCrashes() == 0);
        // Rewrite lock back to dead 2001 for next test
        aliveCheck.MarkHealthy();
    }

    // Re-create dead lock for PID 2001 (creationTime = kCreate1)
    {
        CrashGuardSentinel c;
        assert(c.EvaluateOnStartup(lockPath, statePath, 2001, kCreate1, 300, kFake520Sha, 1,
                                   [](uint32_t, uint64_t) { return false; }));
        assert(c.UpdateStage("channelB.canvasFlip"));
    }

    // 2b. PID 2001 was REUSED by another process (creationTime differs -> isAliveFn returns false) => Crash #1 recorded!
    {
        CrashGuardSentinel launchAfter1;
        assert(launchAfter1.EvaluateOnStartup(lockPath, statePath, 3001, kCreate2, 400, kFake520Sha, 1,
                                              [&](uint32_t pid, uint64_t ct) { return pid == 2001 && ct == kCreate2; }));
        assert(launchAfter1.RecordedCrashOnThisLaunch());
        assert(launchAfter1.LastCrashedStage() == "channelB.canvasFlip");
        assert(launchAfter1.TotalCrashes() == 1);
        assert(launchAfter1.StageCrashCount("channelB.canvasFlip") == 1);
        assert(!launchAfter1.IsStageBlocked("channelB.canvasFlip", ModuleTier::T2)); // Threshold is 2
        assert(!launchAfter1.GlobalSafeMode());
        // Simulate 2nd crash in same stage
        assert(launchAfter1.UpdateStage("channelB.canvasFlip"));
    }

    // 3. After 2nd crash on channelB.canvasFlip -> ONLY channelB.canvasFlip is blocked! Other T2 unaffected!
    {
        CrashGuardSentinel launchAfter2;
        assert(launchAfter2.EvaluateOnStartup(lockPath, statePath, 3002, kCreate2, 500, kFake520Sha, 1,
                                              [](uint32_t, uint64_t) { return false; }));
        assert(launchAfter2.TotalCrashes() == 2);
        assert(launchAfter2.IsStageBlocked("channelB.canvasFlip", ModuleTier::T2));
        assert(!launchAfter2.IsStageBlocked("channelB.history", ModuleTier::T2));
        assert(!launchAfter2.GlobalSafeMode());
        // Simulate 3rd crash in another stage -> escalates to globalSafeMode!
        assert(launchAfter2.UpdateStage("channelB.history"));
    }

    // 4. After 3rd total crash -> GlobalSafeMode activates (blocks all T2/T3, keeps T1 unblocked)
    {
        CrashGuardSentinel launchAfter3;
        assert(launchAfter3.EvaluateOnStartup(lockPath, statePath, 3003, kCreate2, 600, kFake520Sha, 1,
                                              [](uint32_t, uint64_t) { return false; }));
        assert(launchAfter3.TotalCrashes() == 3);
        assert(launchAfter3.GlobalSafeMode());
        assert(launchAfter3.IsStageBlocked("channelB.scrollbarHide", ModuleTier::T2));
        assert(launchAfter3.IsStageBlocked("channelA.brushLab", ModuleTier::T3));
        assert(!launchAfter3.IsStageBlocked("channelB.menu", ModuleTier::T1));
        launchAfter3.MarkHealthy();
    }

    // 5. Auto-heal on profileRevision update (1 -> 2): clears safe mode & all crash counters!
    {
        CrashGuardSentinel healedByRev;
        assert(healedByRev.EvaluateOnStartup(lockPath, statePath, 3004, kCreate2, 700, kFake520Sha, 2,
                                             [](uint32_t, uint64_t) { return false; }));
        assert(!healedByRev.GlobalSafeMode());
        assert(healedByRev.TotalCrashes() == 0);
        assert(!healedByRev.IsStageBlocked("channelB.canvasFlip", ModuleTier::T2));
        assert(healedByRev.UpdateStage("channelB.canvasFlip"));
    }

    // 6. Auto-heal on exeSha256 upgrade: clears stale lock & crash counters!
    {
        CrashGuardSentinel healedByExe;
        assert(healedByExe.EvaluateOnStartup(lockPath, statePath, 3005, kCreate2, 800, Csp515::Hash, 2,
                                             [](uint32_t, uint64_t) { return false; }));
        assert(!healedByExe.RecordedCrashOnThisLaunch());
        assert(healedByExe.TotalCrashes() == 0);
        assert(!healedByExe.GlobalSafeMode());
        healedByExe.MarkHealthy();

        // 7. Late stage entry AFTER initial MarkHealthy (e.g., CSP_BrushLab calling CSPPlus_NotifyStageEnter)
        //    re-arms init.lock; normal-exit cleanup (MarkHealthy / DLL_PROCESS_DETACH) clears it so next launch
        //    sees 0 false crashes, whereas an actual crash without MarkHealthy records channelA.brushLab!
        assert(healedByExe.UpdateStage("channelA.brushLab"));
        assert(GetFileAttributesW(lockPath.c_str()) != INVALID_FILE_ATTRIBUTES);
        healedByExe.MarkHealthy(); // simulates DLL_PROCESS_DETACH clean-exit cleanup
        assert(GetFileAttributesW(lockPath.c_str()) == INVALID_FILE_ATTRIBUTES);

        CrashGuardSentinel nextClean;
        assert(nextClean.EvaluateOnStartup(lockPath, statePath, 3006, kCreate2, 900, Csp515::Hash, 2,
                                           [](uint32_t, uint64_t) { return false; }));
        assert(!nextClean.RecordedCrashOnThisLaunch() && nextClean.TotalCrashes() == 0);
        nextClean.MarkHealthy();
    }

    DeleteFileW(lockPath.c_str());
    DeleteFileW(statePath.c_str());
}

static void TestChannelBBindingsAndGuardTamper() {
    // 1. ExtractNativePrefBinding: shell required; popup & editBox optional & independently gated.
    {
        HostProfileV2 p{};
        p.schemaVersion = 2;
        p.profileRevision = 1;
        p.host.sha256 = kFake520Sha;
        p.host.displayName = "CLIP STUDIO PAINT 5.2.0";
        p.resources["prefDialogResId"] = 0x00c00001u;
        p.resources["prefPopupBtnResId"] = 0x00c00003u;
        p.resources["aboutDialogResId"] = 0x000c0001u;
        p.vtables["PWPopupButton"] = 0x4777000u;
        p.vtables["PWEditBox"] = 0x4778000u;

        ModuleProfile pref{};
        pref.name = "channelB.nativePrefHost";
        pref.tier = ModuleTier::T1;
        pref.verified = true;
        const char* prefKeys[] = {
            "releaseControl","stringCtor","stringDtor","stringResize","getPrefResource",
            "viewFactory","windowCreate","windowSetContentView","viewFindChild","viewGetRect",
            "viewConvertRectToWindow","viewSetVisible","viewSetEnabled","windowSetTitle",
            "windowCenter","windowShow","windowRunModal","windowClose","osWindowRunModal",
            "getPropId","listBoxSetItems","listBoxSetSelected","listBoxConfigure","listBoxGetSelected"
        };
        uint32_t r = 0x10000u;
        for (const char* k : prefKeys) { pref.rvas[k] = r; r += 0x20u; }
        p.dataRefs["prefOkPropGlobal"] = DataRefSpec{0x5770000u, GuardSpec{}};
        p.modules[pref.name] = pref;

        // Shell-only succeeds with hasPopup=false, hasEditBox=false
        NativePrefBinding nb{};
        assert(ExtractNativePrefBinding(p, nb) && nb.present && !nb.hasPopup && !nb.hasEditBox);
        assert(nb.prefDialogResId == 0x00c00001u && nb.prefPopupBtnResId == 0x00c00003u);

        // Add verified popup + editBox modules -> both activate independently
        ModuleProfile pop{};
        pop.name = "channelB.nativePrefPopup";
        pop.tier = ModuleTier::T1;
        pop.verified = true;
        for (const char* k : {"viewRemoveFromSuperView","viewAddSubView","popupButtonSetRect",
                              "popupButtonSetItems","popupButtonSetSelected","popupButtonGetSelected"}) {
            pop.rvas[k] = r; r += 0x20u;
        }
        p.modules[pop.name] = pop;

        ModuleProfile ed{};
        ed.name = "channelB.nativePrefEditBox";
        ed.tier = ModuleTier::T1;
        ed.verified = true;
        for (const char* k : {"viewAddSubView","viewSetRect","viewInvalidate","editBoxCreate",
                              "editBoxSetText","editBoxGetLiveText","editBoxSetLiveText","editBoxSetMaxLen"}) {
            ed.rvas[k] = r; r += 0x20u;
        }
        p.modules[ed.name] = ed;

        assert(ExtractNativePrefBinding(p, nb) && nb.present && nb.hasPopup && nb.hasEditBox);
        assert(nb.rvaVtPopupButton == 0x4777000u && nb.rvaVtEditBox == 0x4778000u);

        // Unverified shell MUST be rejected
        p.modules["channelB.nativePrefHost"].verified = false;
        assert(!ExtractNativePrefBinding(p, nb));

        // 2. ExtractNativeAboutBinding
        ModuleProfile abt{};
        abt.name = "channelB.nativeAboutHost";
        abt.tier = ModuleTier::T1;
        abt.verified = true;
        for (const char* k : {"releaseControl","stringCtor","stringDtor","stringResize",
                              "resourceCtor","windowFactory","windowFindChild","staticText",
                              "fontSize","editable","scrollText","viewSetVisible","viewSetEnabled",
                              "windowSetTitle","windowCenter","windowShow","windowRunModal","windowClose"}) {
            abt.rvas[k] = r; r += 0x20u;
        }
        p.modules[abt.name] = abt;
        NativeAboutBinding ab{};
        assert(ExtractNativeAboutBinding(p, ab) && ab.present && ab.aboutDialogResId == 0x000c0001u);
        assert(ab.hostDisplayName == "CLIP STUDIO PAINT 5.2.0");
        p.modules[abt.name].rvas.erase("scrollText");
        assert(!ExtractNativeAboutBinding(p, ab));
    }

    // 3. ExtractVhsvBinding: incomplete rejected; complete extracted; tampered guard rejected by VerifyGuards.
    {
        HostProfileV2 p{};
        p.schemaVersion = 2;
        p.profileRevision = 1;
        p.host.sha256 = kFake520Sha;

        ModuleProfile v{};
        v.name = "channelB.vhsv";
        v.tier = ModuleTier::T2;
        v.verified = true;
        p.modules[v.name] = v;

        VhsvBinding vb{};
        assert(!ExtractVhsvBinding(p, vb)); // missing guards & symbols

        // Populate all 19 DataRefs, 13 vtables, 5 rvaArrays, 23 redirects, 108 functions, and 1 live guard.
        uint32_t drAddr = 0x5800000u;
        for (const char* k : {"colorSingletonGlobal","colorDialogSingletonGlobal",
                              "vhsvAtomMouseEnter","vhsvAtomMouseMove","vhsvAtomMouseLeave",
                              "vhsvAtomMouseDown","vhsvAtomMouseDblClick","vhsvAtomMouseUp",
                              "vhsvAtomPenDown","vhsvAtomPenMove","vhsvAtomPenUp",
                              "vhsvAtomFocusGain","vhsvAtomFocusLoss",
                              "vhsvColorKey0","vhsvColorKey1","vhsvColorKey2",
                              "vhsvColorKey3","vhsvColorKey4","vhsvColorKey5"}) {
            p.dataRefs[k] = DataRefSpec{drAddr, GuardSpec{}};
            drAddr += 8u;
        }
        uint32_t vtAddr = 0x4800000u;
        for (const char* k : {"PWView","PWStaticText","PWEditBox","PWColorSaver",
                              "PWColorSelectionModel","PWColorSlider","PWSpinButton",
                              "PWColorSelectionView","PWColorSlidersView","PWColorSliderSet",
                              "PWColorPickerCtrl","PWColorPickerCircular1dAndRectangular2d","PWColorCircleView"}) {
            p.vtables[k] = vtAddr;
            vtAddr += 0x40u;
        }
        auto& vm = p.modules["channelB.vhsv"];
        vm.rvaArrays["rowConfigTables"] = {0x5b00000u, 0x5b00040u, 0x5b00080u};
        vm.rvaArrays["mainDialogReturnPcs"] = {0x1001u, 0x1002u, 0x1003u, 0x1004u};
        vm.rvaArrays["dialogCommitReturnPcs"] = {0x1010u,0x1011u,0x1012u,0x1013u,0x1014u,0x1015u,0x1016u,0x1017u,0x1018u,0x1019u};
        vm.rvaArrays["eyedropperReturnPcs"] = {0x1020u, 0x1021u};
        vm.rvaArrays["ownWriteReturnPcs"] = {0x1030u, 0x1031u};
        uint32_t fnAddr = 0x20000u;
        for (const char* k : {
            "wheelRedirect0","wheelRedirect1","wheelRedirect2","wheelRedirect3",
            "sliderRedirect0","sliderRedirect1","sliderRedirect2",
            "decRedirect0","decRedirect1","decRedirect2","decRedirect3","decRedirect4",
            "decRedirect5","decRedirect6","decRedirect7","decRedirect8","decRedirect9",
            "decRedirect10","decRedirect11","decRedirect12","decRedirect13","decRedirect14","decRedirect15",
            "getAtomId","eventGetType","viewInvalidate","viewGetScale","viewGetDpiMetric",
            "viewGetRect","viewFindChild","measureText","staticSetText","pwStringInit",
            "pwStringDestroy","pwStringResize","pwStringFromAscii","pwStringCopy","pwStringCharAt",
            "pwRationalCtor","pwRationalAssign","pwRationalParse","editBoxSetMaxLen","editBoxSetText",
            "readColorG","readColorC","readColorD","colorEventConnect","clearConnections",
            "wheelModeDispatch","wheelPaintRing","wheelPaintSquare","wheelPaintTriangle","wheelHitTest",
            "wheelUpdateFromPoint","wheelOnDraw","wheelCalcMetrics","wheelCalcRadius","wheelCalcInnerRadius",
            "colorModelSetHsv","colorModelApplyA","colorModelApplyB","colorModelGetRgb","colorModelNotify",
            "colorModelSelectTarget","imageSurfaceCtor","imageSurfaceDtor","imageSurfaceDraw","imageSurfaceAlloc",
            "imageSurfacePixels","colorCommit","themeGetPalette","mouseEventUnpack","viewGetFlags",
            "mouseEventPos","mouseEventDtor","penEventUnpack","penEventPos","penEventDtor",
            "viewSetTooltip","viewClearTooltip","sliderOnDraw","sliderPaintBar","sliderViewDraw",
            "sliderHelper1","sliderColorSync","sliderGetValue","sliderSetLayout","decSliderGetRange",
            "decSliderSetRange","decSliderSetFormat","decSliderGetVal","decSliderSetVal","decSliderSetScale",
            "decSliderSetStep","decSliderPaint","decSliderOnChange","decSliderSync","decRowUpdate",
            "decRowSync","decRowSetLabel","decRowSetControl","decDialogUpdate","decDialogInit",
            "decDialogSync","decDialogPaintH","decDialogPaintS","decDialogPaintV","decDialogOnEdit",
            "decDialogColorSet","decSpinGetText","decSpinSetText","decSpinSetRange","decSpinFormat",
            "decEditFocusA","decEditFocusB","decEditFocusC","decNumericPaintA","decNumericPaintB",
            "decNumericPaintC","decViewDispatch","decStaticPaint","decStaticGetFont","decPainterInit",
            "decPainterDtor","decPainterGetColor","decColorInit","decViewCheckFlag","senderToShared",
            "keyEventIsKey","keyEventUnpack","keyEventIsCommit","keyEventDtor"}) {
            vm.rvas[k] = fnAddr;
            fnAddr += 0x20u;
        }
        GuardSpec g{};
        g.rva = 0x100u;
        g.kind = GuardKind::CallSite;
        g.len = 5;
        g.dispOffset = 1;
        g.expectedTargetRva = 0x200u;
        g.bytes[0] = 0xe8; g.mask[0] = 0xff;
        vm.guards.push_back(g);

        assert(ExtractVhsvBinding(p, vb) && vb.present);
        assert(vb.rowConfigTables[2] == 0x5b00080u);
        assert(vb.guards.size() == 1);

        // Tampered guard rejected cleanly!
        std::vector<uint8_t> mem(0x400, 0x90);
        mem[0x100] = 0xe8;
        int32_t rel = static_cast<int32_t>(0x200 - 0x105);
        std::memcpy(mem.data() + 0x101, &rel, 4);
        const uintptr_t fakeBase = 0x20000000ull;
        auto reader = [&](uintptr_t addr, void* out, size_t sz) -> bool {
            if (addr < fakeBase || addr - fakeBase + sz > mem.size()) return false;
            std::memcpy(out, mem.data() + (addr - fakeBase), sz);
            return true;
        };
        assert(VerifyGuards(fakeBase, vb.guards, reader) == ModuleStatus::Ready);
        mem[0x101] ^= 0x04; // shift call target
        assert(VerifyGuards(fakeBase, vb.guards, reader) == ModuleStatus::GuardMismatch);

        // UDM 4.0.5 compatibility: optional ICC functions omitted, 8-entry dialogCommitReturnPcs,
        // custom struct offsets & colorRecordSize=0x58.
        vm.rvas.erase("colorCommit");
        vm.rvas.erase("sliderColorSync");
        vm.rvaArrays["dialogCommitReturnPcs"] = {0x1010u,0x1011u,0x1012u,0x1013u,0x1014u,0x1015u,0x1016u,0x1017u};
        vm.intConstants["offSelectionViewModel"] = 0x2c0;
        vm.intConstants["offSelectionViewSliders"] = 0x330;
        vm.intConstants["offSlidersViewVec"] = 0x278;
        vm.intConstants["offSlidersViewFlags"] = 0x290;
        vm.intConstants["offDialogHsv"] = 0x90;
        vm.intConstants["offDialogMode"] = 0x194;
        vm.intConstants["offDialogGuard"] = 0x1e0;
        vm.intConstants["offDialogRoot"] = 0x1e8;
        vm.intConstants["offColorSingletonMarker"] = 0x180;
        vm.intConstants["colorRecordSize"] = 0x58;
        assert(ExtractVhsvBinding(p, vb) && vb.present);
        assert(vb.fnColorCommit == 0 && vb.fnSliderColorSync == 0);
        assert(vb.dialogCommitReturnPcs[7] == 0x1017u && vb.dialogCommitReturnPcs[8] == 0 && vb.dialogCommitReturnPcs[9] == 0);
        assert(vb.offSelectionViewModel == 0x2c0u && vb.offSelectionViewSliders == 0x330u);
        assert(vb.offSlidersViewVec == 0x278u && vb.offSlidersViewFlags == 0x290u);
        assert(vb.offDialogHsv == 0x90u && vb.offDialogMode == 0x194u && vb.offDialogGuard == 0x1e0u && vb.offDialogRoot == 0x1e8u);
        assert(vb.offColorSingletonMarker == 0x180u && vb.colorRecordSize == 0x58u);
        // Invalid colorRecordSize must be rejected.
        vm.intConstants["colorRecordSize"] = 0x50;
        assert(!ExtractVhsvBinding(p, vb));
    }
}

static void TestT1RuntimeScannerAndScanCache(const std::wstring& tempDir) {
    // Build a synthetic .text image mapped at textBaseRva = 0x1000 containing
    // exact cross-version T1 patterns: idleCompare + resetTimer (5.2.0 14B prologue),
    // colorPreview.refreshPreview, and nativeWindowHandleGlobal accessor.
    constexpr uint32_t kTextBase = 0x1000u;
    std::vector<uint8_t> text(0x4000, 0xCC);
    std::vector<T1RuntimeFuncRange> pdata;

    // 1) idleCompare at RVA 0x1200 (offset 0x200)
    const uint8_t idleCmp[10] = {0x48,0xb9,0x00,0xb0,0x8e,0xf0,0x1b,0x00,0x00,0x00};
    std::memcpy(text.data() + 0x200, idleCmp, sizeof(idleCmp));
    pdata.push_back({0x1100u, 0x1300u});

    // 2) resetTimer at RVA 0x1360 (offset 0x360) with 5.2.0 14B prologue + body marker
    const uint8_t resetPro520[14] = {0x40,0x53,0x48,0x83,0xec,0x50,0x48,0x8b,0xd9,0x48,0x8d,0x4c,0x24,0x60};
    std::memcpy(text.data() + 0x360, resetPro520, sizeof(resetPro520));
    const uint8_t resetBody[] = {
        0x83,0x7b,0x38,0x00,0x74,0x0b,
        0x48,0x89,0x4b,0x30,
        0xc7,0x43,0x38,0x00,0x00,0x00,0x00,
        0x90,0x90,0x90,
        0x48,0x8d,0x4b,0x40,0x48,0x8d,0x54,0x24,0x20
    };
    std::memcpy(text.data() + 0x380, resetBody, sizeof(resetBody));
    pdata.push_back({0x1360u, 0x1420u});

    // 3) colorPreview.refreshPreview at RVA 0x2000 (offset 0x1000)
    const uint8_t refreshPro[23] = {
        0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x48,0x89,
        0x4c,0x24,0x08,0x57,0x48,0x83,0xec,0x50,0x48,0x8b,0xf1
    };
    const uint8_t refreshA1[24] = {
        0x0f,0x28,0x44,0x24,0x40,0x66,0x0f,0x7f,0x44,0x24,0x30,
        0x66,0x0f,0x73,0xd8,0x08,0x66,0x48,0x0f,0x7e,0xc0,0x48,0x85,0xc0
    };
    const uint8_t refreshA2[11] = {
        0xba,0x08,0x00,0x00,0x00,0x48,0x8d,0x4c,0x24,0x30,0xe8
    };
    std::memcpy(text.data() + 0x1000, refreshPro, sizeof(refreshPro));
    std::memcpy(text.data() + 0x1040, refreshA1, sizeof(refreshA1));
    std::memcpy(text.data() + 0x1040 + sizeof(refreshA1) + 6, refreshA2, sizeof(refreshA2));
    pdata.push_back({0x2000u, 0x2100u});

    // 4) nativeWindowHandleGlobal accessor at RVA 0x2800 (offset 0x1800) pointing to dataRva 0x5f87f80
    const uint8_t nwPrefix[12] = {0x48,0x83,0xec,0x28,0x4c,0x8b,0xd1,0x83,0xfa,0x07,0x75,0x19};
    std::memcpy(text.data() + 0x1800, nwPrefix, sizeof(nwPrefix));
    text[0x1800 + 12] = 0x48; text[0x1800 + 13] = 0x8b; text[0x1800 + 14] = 0x0d;
    const uint32_t expectedDataRva = 0x5f87f80u;
    const uint32_t refRva = kTextBase + 0x1800u + 12u;
    const int32_t disp = static_cast<int32_t>(static_cast<int64_t>(expectedDataRva) - static_cast<int64_t>(refRva + 7u));
    std::memcpy(text.data() + 0x1800 + 15, &disp, 4);
    text[0x1800 + 19] = 0x48; text[0x1800 + 20] = 0x85; text[0x1800 + 21] = 0xc9; text[0x1800 + 22] = 0x74;
    pdata.push_back({0x2800u, 0x2840u});

    // Case A: Unique hits -> BOTH T1 modules discovered, T2 never emitted, all guards verify!
    {
        HostProfileV2 prof{};
        std::string json;
        T1ScanDiagnostics diag{};
        assert(ScanTextBufferForT1Fallback(text.data(), text.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag));
        assert(!diag.timedOut && diag.foundIdleGate && diag.foundColorPreview);
        assert(diag.idleCompareHits == 1 && diag.resetTimerHits == 1);
        assert(diag.refreshPreviewHits == 1 && diag.nativeHwndHits == 1);
        assert(prof.source == ProfileSource::ScanCache);
        assert(prof.Module("channelB.vhsv") == nullptr); // T2 NEVER emitted!

        IdleGateBinding ig{};
        assert(ExtractIdleGateBinding(prof, ig) && ig.present);
        assert(ig.rvaResetTimer == 0x1360u && ig.rvaIdleCompare == 0x1200u && ig.guardReset.len == 14);

        ColorPreviewDebounceBinding cp{};
        assert(ExtractColorPreviewDebounceBinding(prof, cp) && cp.present);
        assert(cp.rvaRefreshPreview == 0x2000u && cp.rvaNativeWindowHandleGlobal == expectedDataRva);

        // Verify live guard checks pass against our synthetic text buffer!
        const uintptr_t fakeBase = 0x40000000ull;
        auto reader = [&](uintptr_t addr, void* out, size_t sz) -> bool {
            if (addr < fakeBase + kTextBase) return false;
            const size_t off = static_cast<size_t>(addr - (fakeBase + kTextBase));
            if (off + sz > text.size()) return false;
            std::memcpy(out, text.data() + off, sz);
            return true;
        };
        assert(VerifyGuardAndRead(fakeBase, ig.guardReset, reader) == ModuleStatus::Ready);
        assert(VerifyGuardAndRead(fakeBase, ig.guardCompare, reader) == ModuleStatus::Ready);
        assert(VerifyGuardAndRead(fakeBase, cp.guardRefreshPreview, reader) == ModuleStatus::Ready);
        assert(VerifyGuardAndRead(fakeBase, cp.guardNativeWindowHandle, reader) == ModuleStatus::Ready);

        // Case A2: Atomic scan-cache write + reload round-trip
        const std::wstring cacheDir = tempDir + L"\\scan-cache";
        std::wstring savedPath;
        assert(WriteScanCacheJsonAtomic(cacheDir, kFake520Sha, json, &savedPath));
        HANDLE f = CreateFileW(savedPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        assert(f != INVALID_HANDLE_VALUE);
        char buf[8192]{};
        DWORD rd = 0;
        assert(ReadFile(f, buf, sizeof(buf) - 1, &rd, nullptr) && rd == json.size());
        CloseHandle(f);
        HostProfileV2 reloaded{};
        assert(ParseHostProfileV2Json(std::string(buf, rd), reloaded));
        IdleGateBinding ig2{};
        assert(ExtractIdleGateBinding(reloaded, ig2) && ig2.rvaResetTimer == 0x1360u);
        DeleteFileW(savedPath.c_str());
    }

    // Case B: CSP 5.1.5 13-byte resetTimer prologue variant also accepted cleanly!
    {
        std::vector<uint8_t> t515 = text;
        const uint8_t resetPro515[14] = {0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x50,0x48,0x8b,0xd9,0xe8};
        std::memcpy(t515.data() + 0x360, resetPro515, sizeof(resetPro515));
        HostProfileV2 prof{};
        std::string json;
        T1ScanDiagnostics diag{};
        assert(ScanTextBufferForT1Fallback(t515.data(), t515.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag));
        IdleGateBinding ig{};
        assert(ExtractIdleGateBinding(prof, ig) && ig.guardReset.len == 13);
    }

    // Case C: Strict uniqueness gate — duplicate idleCompare (2 hits) MUST reject idleGate!
    {
        std::vector<uint8_t> dup = text;
        std::memcpy(dup.data() + 0x3000, idleCmp, sizeof(idleCmp)); // 2nd occurrence
        HostProfileV2 prof{};
        std::string json;
        T1ScanDiagnostics diag{};
        assert(ScanTextBufferForT1Fallback(dup.data(), dup.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag));
        assert(diag.idleCompareHits == 2 && !diag.foundIdleGate);
        assert(diag.foundColorPreview);
        assert(prof.Module("channelB.idleGate") == nullptr);
        assert(prof.Module("channelB.colorPreviewDebounce") != nullptr);
    }

    // Case D: Budget=0 and simulated mid-scan timeout MUST abort cleanly with timedOut=true!
    {
        HostProfileV2 prof{};
        std::string json;
        T1ScanDiagnostics diag{};
        assert(!ScanTextBufferForT1Fallback(text.data(), text.size(), kTextBase, pdata, kFake520Sha, 0, prof, json, &diag));
        assert(diag.timedOut);

        static uint64_t fakeTick = 1000;
        fakeTick = 1000;
        auto jumpClock = []() -> uint64_t {
            const uint64_t cur = fakeTick;
            fakeTick += 200; // exceeds 150ms budget immediately on first chunk check
            return cur;
        };
        assert(!ScanTextBufferForT1Fallback(text.data(), text.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag, jumpClock));
        assert(diag.timedOut);
    }
}

int wmain(int argc, wchar_t** argv) {
    const std::wstring tempDir = (argc >= 2 && argv[1] && argv[1][0])
        ? std::wstring(argv[1])
        : L"host-profile-v2-test-tmp";
    TestJsonParsingAndSchemaValidation();
    TestCandidateSelectionAntiShadow();
    TestAllFiveGuardKinds();
    TestBuiltinProfileParity();
    TestCrashGuardSentinel(tempDir);
    TestChannelBBindingsAndGuardTamper();
    TestT1RuntimeScannerAndScanCache(tempDir);
    puts("PASS host_profile_v2_tests: JSON schema v2, anti-shadow profileRevision selection, all 5 GuardKinds (Prologue/PatchSite/OffsetInsn/CallSite/DataRef), built-in 5-host parity, CrashGuardSentinel creationTime + stage block + auto-heal, Channel B Batch 2/3 extractors + guard tamper, Phase 4 T1RuntimeScanner strict-unique + timeout + scan-cache");
    return 0;
}
