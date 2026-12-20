#include "HostProfileV2Loader.h"
#include "ChannelBBindings.h"
#include "T1RuntimeScanner.h"
#include "TestAssert.h"
#include <cmath>
#include <clocale>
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
    { const bool _csp_ok = static_cast<bool>(ParseHostProfileV2Json(json, p, &err)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ParseHostProfileV2Json(json, p, &err)"); }
    CSPPLUS_REQUIRE(p.schemaVersion == 2);
    CSPPLUS_REQUIRE(p.profileRevision == 3);
    CSPPLUS_REQUIRE(p.host.sha256 == kFake520Sha);
    CSPPLUS_REQUIRE(p.host.family == HostFamily::CspEx);
    CSPPLUS_REQUIRE(p.host.productVersion == "5.2.0.0");
    CSPPLUS_REQUIRE(p.Resource("mainMenuHelpItemId") == 0x000d0164u);
    CSPPLUS_REQUIRE(p.Resource("workTimeDurationItemId") == 0x007c0040u);
    CSPPLUS_REQUIRE(p.Vtable("PWEditBox") == 0x4598248u);
    CSPPLUS_REQUIRE(p.Offset("PWEditBox.textInput") == 0x240u);

    // Check dataRefs parsed into DataRef guards
    const auto* qRef = p.DataRef("commandQueryEventGlobal");
    CSPPLUS_REQUIRE(qRef != nullptr);
    CSPPLUS_REQUIRE(qRef->dataRva == 0x555f1c8u);
    CSPPLUS_REQUIRE(qRef->guard.kind == GuardKind::DataRef);
    CSPPLUS_REQUIRE(qRef->guard.rva == 0x1000u);
    CSPPLUS_REQUIRE(qRef->guard.dispOffset == 3);
    CSPPLUS_REQUIRE(qRef->guard.expectedTargetRva == 0x555f1c8u);

    // Check module constants & RVA arrays
    const auto* coreMod = p.Module("channelA.core");
    CSPPLUS_REQUIRE(coreMod && coreMod->verified);
    CSPPLUS_REQUIRE(coreMod->Rva("HSV_SkipTimer") == 0x2d93ce6u);
    CSPPLUS_REQUIRE(coreMod->rvaArrays.at("UDMPluginUnlockAddrVec").size() == 2);
    CSPPLUS_REQUIRE(coreMod->rvaArrays.at("UDMPluginUnlockAddrVec")[1] == 0x2d1d3e5u);

    const auto* skinMod = p.Module("channelB.nativeSkin");
    CSPPLUS_REQUIRE(skinMod && skinMod->IntConst("paletteControlIdx") == 20);
    CSPPLUS_REQUIRE(skinMod->intArrayConstants.at("infoIconRect").size() == 4);
    CSPPLUS_REQUIRE(skinMod->intArrayConstants.at("infoIconRect")[2] == 92);
    CSPPLUS_REQUIRE(skinMod->stringArrayConstants.at("mixAtoms").size() == 2);
    CSPPLUS_REQUIRE(skinMod->stringArrayConstants.at("mixAtoms")[1] == "mix_zoom");

    // Extract T1 bindings from external 5.2.0 JSON (without CspHost::Select!)
    IdleGateBinding ig{};
    { const bool _csp_ok = static_cast<bool>(ExtractIdleGateBinding(p, ig) && ig.present && ig.rvaResetTimer == 0x1100u); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractIdleGateBinding(p, ig) && ig.present && ig.rvaResetTimer == 0x1100u"); }
    WorkTimeDisplayBinding wt{};
    { const bool _csp_ok = static_cast<bool>(ExtractWorkTimeDisplayBinding(p, wt) && wt.present && wt.durationItemId == 0x7c0040u); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractWorkTimeDisplayBinding(p, wt) && wt.present && wt.durationItemId == 0x7c0040u"); }
    MenuBinding mb{};
    { const bool _csp_ok = static_cast<bool>(ExtractMenuBinding(p, mb) && mb.present); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractMenuBinding(p, mb) && mb.present"); }
    CSPPLUS_REQUIRE(mb.rvaCommandQueryEventGlobal == 0x555f1c8u);
    CSPPLUS_REQUIRE(mb.hasGuardQueryEventGlobal);
    CSPPLUS_REQUIRE(mb.hasGuardMakeSeparator && mb.hasGuardSetChecked);
    CSPPLUS_REQUIRE(!mb.capOklabCommands && !mb.capFlipPivotCommands && !mb.capLayerLabelCommand);

    // Reject malformed schemaVersion, bad sha256, zero revision
    HostProfileV2 bad{};
    { const bool _csp_ok = static_cast<bool>(!ParseHostProfileV2Json(R"({"schemaVersion":1,"profileRevision":1,"host":{"sha256":"4363ae9de259378fd1618da93ac90a7da4fcdbf6867b2dc52ded73c321ca33c0"}})", bad)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!ParseHostProfileV2Json(R\"({\"schemaVersion\":1,\"profileRevision\":1,\"host\":{\"sha256\":\"4363ae9de259378fd1618da93ac90a7da4fcdbf6867b2dc52ded73c321ca33c0\"}})\", bad)"); }
    { const bool _csp_ok = static_cast<bool>(!ParseHostProfileV2Json(R"({"schemaVersion":2,"profileRevision":0,"host":{"sha256":"4363ae9de259378fd1618da93ac90a7da4fcdbf6867b2dc52ded73c321ca33c0"}})", bad)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!ParseHostProfileV2Json(R\"({\"schemaVersion\":2,\"profileRevision\":0,\"host\":{\"sha256\":\"4363ae9de259378fd1618da93ac90a7da4fcdbf6867b2dc52ded73c321ca33c0\"}})\", bad)"); }
    { const bool _csp_ok = static_cast<bool>(!ParseHostProfileV2Json(R"({"schemaVersion":2,"profileRevision":1,"host":{"sha256":"not_a_sha"}})", bad)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!ParseHostProfileV2Json(R\"({\"schemaVersion\":2,\"profileRevision\":1,\"host\":{\"sha256\":\"not_a_sha\"}})\", bad)"); }
}

static void TestCandidateSelectionAntiShadow() {
    HostProfileV2 appDataOld{}, installNew{}, builtinV1{}, incompatibleAbi{}, wrongSha{}, appDataForce{};
    { const bool _csp_ok = static_cast<bool>(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2, false), appDataOld)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2, false), appDataOld)"); }
    appDataOld.source = ProfileSource::AppDataJson;

    { const bool _csp_ok = static_cast<bool>(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 2, 2, 2, false), installNew)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 2, 2, 2, false), installNew)"); }
    installNew.source = ProfileSource::InstallJson;

    { const bool _csp_ok = static_cast<bool>(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2, false), builtinV1)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2, false), builtinV1)"); }
    builtinV1.source = ProfileSource::Builtin;

    { const bool _csp_ok = static_cast<bool>(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 99, 3, 4, false), incompatibleAbi)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 99, 3, 4, false), incompatibleAbi)"); }
    incompatibleAbi.source = ProfileSource::AppDataJson;

    { const bool _csp_ok = static_cast<bool>(ParseHostProfileV2Json(MakeSampleProfileJson(Csp515::Hash, 50, 2, 2, false), wrongSha)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ParseHostProfileV2Json(MakeSampleProfileJson(Csp515::Hash, 50, 2, 2, false), wrongSha)"); }
    wrongSha.source = ProfileSource::AppDataJson;

    // 1. S02 Production mode (allowDevOverride=false): local AppData (even with higher rev or forceOverride) MUST NOT participate!
    {
        HostProfileV2 appDataHighRev{};
        { const bool _csp_ok = static_cast<bool>(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 99, 2, 2, true), appDataHighRev)); CSPPLUS_REQUIRE_MSG(_csp_ok, "parse appDataHighRev"); }
        appDataHighRev.source = ProfileSource::AppDataJson;
        std::vector<HostProfileV2> cands = {appDataOld, appDataHighRev, installNew, builtinV1, incompatibleAbi, wrongSha};
        const auto* best = SelectBestProfileCandidate(cands, kFake520Sha, kPluginAbiVersion, false);
        CSPPLUS_REQUIRE(best != nullptr);
        CSPPLUS_REQUIRE(best->source == ProfileSource::InstallJson);
        CSPPLUS_REQUIRE(best->profileRevision == 2);
    }

    // 2. S02 Explicit dev mode (allowDevOverride=true): equal revision tie-break AppData > Install > Builtin
    {
        HostProfileV2 appDataRev2{};
        { const bool _csp_ok = static_cast<bool>(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 2, 2, 2, false), appDataRev2)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 2, 2, 2, false), appDataRev2)"); }
        appDataRev2.source = ProfileSource::AppDataJson;
        std::vector<HostProfileV2> cands = {builtinV1, installNew, appDataRev2};
        const auto* bestProd = SelectBestProfileCandidate(cands, kFake520Sha, kPluginAbiVersion, false);
        CSPPLUS_REQUIRE(bestProd != nullptr && bestProd->source == ProfileSource::InstallJson);
        const auto* bestDev = SelectBestProfileCandidate(cands, kFake520Sha, kPluginAbiVersion, true);
        CSPPLUS_REQUIRE(bestDev != nullptr);
        CSPPLUS_REQUIRE(bestDev->source == ProfileSource::AppDataJson);
        CSPPLUS_REQUIRE(bestDev->profileRevision == 2);
    }

    // 3. Explicit dev forceOverride wins ONLY when allowDevOverride=true
    {
        { const bool _csp_ok = static_cast<bool>(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2, true), appDataForce)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2, true), appDataForce)"); }
        appDataForce.source = ProfileSource::AppDataJson;
        std::vector<HostProfileV2> cands = {installNew, appDataForce};
        const auto* prod = SelectBestProfileCandidate(cands, kFake520Sha, kPluginAbiVersion, false);
        CSPPLUS_REQUIRE(prod != nullptr && prod->source == ProfileSource::InstallJson && !prod->forceOverride);
        const auto* dev = SelectBestProfileCandidate(cands, kFake520Sha, kPluginAbiVersion, true);
        CSPPLUS_REQUIRE(dev != nullptr);
        CSPPLUS_REQUIRE(dev->forceOverride && dev->source == ProfileSource::AppDataJson && dev->profileRevision == 1);
    }
}

static void TestS02ProfileIndexAndThreeStateCodeHash() {
    // 1. Official index.json verification: unmodified / tampered / size-changed / revision-expired / missing
    const std::string validFileSha = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const std::string tamperedFileSha = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    const std::string indexJson = std::string(R"({
        "schemaVersion": 2,
        "pluginAbiVersion": 2,
        "profiles": [{
            "sha256": ")") + kFake520Sha + R"(",
            "file": "4363.json",
            "fileSize": 12345,
            "fileSha256": ")" + validFileSha + R"(",
            "profileRevision": 5,
            "minPluginAbi": 2,
            "maxPluginAbi": 2
        }]
    })";

    std::vector<ProfileIndexEntry> entries;
    std::string err;
    const bool parsedIdx = ParseProfileIndexJson(indexJson, entries, &err);
    CSPPLUS_REQUIRE(parsedIdx && entries.size() == 1);

    HostProfileV2 prof{};
    const bool parsedProf = ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 5, 2, 2, false), prof);
    CSPPLUS_REQUIRE(parsedProf);

    std::string reason;
    const bool okUnmodified = VerifyProfileAgainstIndex(prof, 12345, validFileSha, entries, &reason);
    CSPPLUS_REQUIRE(okUnmodified && reason == "index_verified");

    const bool okTampered = VerifyProfileAgainstIndex(prof, 12345, tamperedFileSha, entries, &reason);
    CSPPLUS_REQUIRE(!okTampered && reason == "index_digest_mismatch");

    const bool okSizeBad = VerifyProfileAgainstIndex(prof, 12346, validFileSha, entries, &reason);
    CSPPLUS_REQUIRE(!okSizeBad && reason == "index_size_mismatch");

    prof.profileRevision = 4; // expired / stale revision vs index
    const bool okRevBad = VerifyProfileAgainstIndex(prof, 12345, validFileSha, entries, &reason);
    CSPPLUS_REQUIRE(!okRevBad && reason == "index_revision_mismatch");

    prof.host.sha256 = Csp515::Hash;
    prof.profileRevision = 5;
    const bool okMissing = VerifyProfileAgainstIndex(prof, 12345, validFileSha, entries, &reason);
    CSPPLUS_REQUIRE(!okMissing && reason == "index_entry_missing");

    // 2. Stage B 3-state codeSectionHash verification (NEVER report NotConfigured as Verified!)
    std::string actualOut;
    const auto stUnconf = EvaluateCodeSectionHashState(
        "", [](std::string&) { return true; }, &actualOut);
    CSPPLUS_REQUIRE(stUnconf == CodeHashState::NotConfigured);
    CSPPLUS_REQUIRE(std::strcmp(CodeHashStateName(stUnconf), "not_configured") == 0);

    const auto stVerified = EvaluateCodeSectionHashState(
        validFileSha, [&](std::string& out) { out = validFileSha; return true; }, &actualOut);
    CSPPLUS_REQUIRE(stVerified == CodeHashState::Verified && actualOut == validFileSha);
    CSPPLUS_REQUIRE(std::strcmp(CodeHashStateName(stVerified), "verified") == 0);

    const auto stMismatch = EvaluateCodeSectionHashState(
        validFileSha, [&](std::string& out) { out = tamperedFileSha; return true; }, &actualOut);
    CSPPLUS_REQUIRE(stMismatch == CodeHashState::Mismatch && actualOut == tamperedFileSha);
    CSPPLUS_REQUIRE(std::strcmp(CodeHashStateName(stMismatch), "mismatch") == 0);

    const auto stBadHex = EvaluateCodeSectionHashState(
        "not_valid_hex", [](std::string&) { return true; }, &actualOut);
    CSPPLUS_REQUIRE(stBadHex == CodeHashState::Mismatch);

    const auto stReadFail = EvaluateCodeSectionHashState(
        validFileSha, [](std::string&) { return false; }, &actualOut);
    CSPPLUS_REQUIRE(stReadFail == CodeHashState::ReadFailed);

    // 3. S02 Round-2 Unified HostProfileV2View Trust / Purpose / Scope & Scan-Cache T1-Only Matrix
    {
        const std::string empty;
        HostProfileV2View view{};
        ProfileTrustState trust = ProfileTrustState::Untrusted;
        ProfilePurpose purpose = ProfilePurpose::None;
        bool devActive = false;

        // 3a. Verified InstallJson (production, NotConfigured codeHash -> all official scopes allowed, codeHash=NotConfigured)
        HostProfileV2 installProf{};
        CSPPLUS_REQUIRE(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 5, 2, 2, false), installProf));
        installProf.source = ProfileSource::InstallJson;
        PopulateHostProfileV2View(view, true, installProf, false, CodeHashState::NotConfigured, false,
                                  kFake520Sha, "", empty, &trust, &purpose, &devActive);
        CSPPLUS_REQUIRE(trust == ProfileTrustState::VerifiedInstall);
        CSPPLUS_REQUIRE(purpose == ProfilePurpose::ProductionOfficial);
        CSPPLUS_REQUIRE(!devActive);
        CSPPLUS_REQUIRE(view.trustState == static_cast<uint32_t>(ProfileTrustState::VerifiedInstall));
        CSPPLUS_REQUIRE(view.purpose == static_cast<uint32_t>(ProfilePurpose::ProductionOfficial));
        CSPPLUS_REQUIRE(view.codeHashState == static_cast<uint32_t>(ProfileCodeHashState::NotConfigured));
        CSPPLUS_REQUIRE(view.allowedModuleScopeMask == kProfileScopeAllOfficial);
        CSPPLUS_REQUIRE(HostProfileViewAllowsScope(&view, kProfileScopeChannelACore));
        CSPPLUS_REQUIRE(HostProfileViewAllowsScope(&view, kProfileScopeBrushLab));
        CSPPLUS_REQUIRE(HostProfileViewAllowsScope(&view, kProfileScopeChannelBAll));
        CSPPLUS_REQUIRE(HostProfileViewAllowsScope(&view, kProfileScopeChannelBT1));
        CSPPLUS_REQUIRE(view.rawJsonUtf8 != nullptr && view.rawJsonLength > 0u);

        // 3b. Verified InstallJson with Stage B Mismatch / ReadFailed -> ALL scopes revoked!
        PopulateHostProfileV2View(view, true, installProf, false, CodeHashState::Mismatch, false,
                                  kFake520Sha, tamperedFileSha, empty, &trust, &purpose, &devActive);
        CSPPLUS_REQUIRE(view.codeHashState == static_cast<uint32_t>(ProfileCodeHashState::Mismatch));
        CSPPLUS_REQUIRE(view.allowedModuleScopeMask == kProfileScopeNone);
        CSPPLUS_REQUIRE(!HostProfileViewAllowsScope(&view, kProfileScopeChannelBT1));
        CSPPLUS_REQUIRE(!HostProfileViewAllowsScope(&view, kProfileScopeBrushLab));

        PopulateHostProfileV2View(view, true, installProf, false, CodeHashState::ReadFailed, false,
                                  kFake520Sha, "", empty, &trust, &purpose, &devActive);
        CSPPLUS_REQUIRE(view.allowedModuleScopeMask == kProfileScopeNone);
        CSPPLUS_REQUIRE(!HostProfileViewAllowsScope(&view, kProfileScopeChannelBT1));

        // 3c. Compiled Builtin -> ProductionOfficial + CompiledBuiltin + all official scopes
        HostProfileV2 builtinProf{};
        CSPPLUS_REQUIRE(TryBuildBuiltinProfileV2(Csp515::Hash, builtinProf));
        PopulateHostProfileV2View(view, true, builtinProf, false, CodeHashState::Verified, false,
                                  Csp515::Hash, validFileSha, empty, &trust, &purpose, &devActive);
        CSPPLUS_REQUIRE(trust == ProfileTrustState::CompiledBuiltin);
        CSPPLUS_REQUIRE(purpose == ProfilePurpose::ProductionOfficial);
        CSPPLUS_REQUIRE(!devActive);
        CSPPLUS_REQUIRE(view.allowedModuleScopeMask == kProfileScopeAllOfficial);
        CSPPLUS_REQUIRE(HostProfileViewAllowsScope(&view, kProfileScopeBrushLab));

        // 3d. AppDataJson WITHOUT explicit dev override -> Untrusted, hasProfile=0, scope=None, rawJson=null!
        HostProfileV2 appDataProf = installProf;
        appDataProf.source = ProfileSource::AppDataJson;
        PopulateHostProfileV2View(view, true, appDataProf, /*allowDevOverride=*/false, CodeHashState::NotConfigured, false,
                                  kFake520Sha, "", empty, &trust, &purpose, &devActive);
        CSPPLUS_REQUIRE(trust == ProfileTrustState::Untrusted);
        CSPPLUS_REQUIRE(purpose == ProfilePurpose::None);
        CSPPLUS_REQUIRE(!devActive);
        CSPPLUS_REQUIRE(view.hasProfile == 0u);
        CSPPLUS_REQUIRE(view.allowedModuleScopeMask == kProfileScopeNone);
        CSPPLUS_REQUIRE(view.rawJsonUtf8 == nullptr && view.rawJsonLength == 0u);
        CSPPLUS_REQUIRE(!HostProfileViewAllowsScope(&view, kProfileScopeChannelBT1));

        // 3e. AppDataJson WITH explicit dev override -> DevOverride + explicit marker + scopes allowed
        PopulateHostProfileV2View(view, true, appDataProf, /*allowDevOverride=*/true, CodeHashState::NotConfigured, false,
                                  kFake520Sha, "", empty, &trust, &purpose, &devActive);
        CSPPLUS_REQUIRE(trust == ProfileTrustState::DevOverride);
        CSPPLUS_REQUIRE(purpose == ProfilePurpose::DevOverride);
        CSPPLUS_REQUIRE(devActive);
        CSPPLUS_REQUIRE(view.hasProfile == 1u);
        CSPPLUS_REQUIRE(view.allowedModuleScopeMask == kProfileScopeAllOfficial);

        // 3f. Tampered scan-cache containing unauthorized non-T1 modules (channelA.core, brushLab, channelB.menu)
        //     alongside a valid T1 fallback module (channelB.idleGate):
        //     MUST strip all non-T1 modules, clear rawJsonUtf8, and restrict scope strictly to kProfileScopeChannelBT1!
        HostProfileV2 scanProf = installProf;
        scanProf.source = ProfileSource::ScanCache;
        scanProf.forceOverride = true;
        {
            ModuleProfile mIdle{}; mIdle.name = "channelB.idleGate"; mIdle.tier = ModuleTier::T1; mIdle.verified = true;
            ModuleProfile mBrush{}; mBrush.name = "brushLab"; mBrush.tier = ModuleTier::T2; mBrush.verified = true;
            ModuleProfile mChanA{}; mChanA.name = "channelA.core"; mChanA.tier = ModuleTier::T1; mChanA.verified = true;
            ModuleProfile mMenu{}; mMenu.name = "channelB.menu"; mMenu.tier = ModuleTier::T1; mMenu.verified = true;
            ModuleProfile mFakeTier{}; mFakeTier.name = "channelB.idleGate"; mFakeTier.tier = ModuleTier::T1; mFakeTier.verified = true;
            scanProf.modules["channelB.idleGate"] = mIdle;
            scanProf.modules["brushLab"] = mBrush;
            scanProf.modules["channelA.core"] = mChanA;
            scanProf.modules["channelB.menu"] = mMenu;
        }
        std::vector<std::string> stripped;
        const bool scanSanOk = SanitizeScanCacheProfile(scanProf, &stripped);
        CSPPLUS_REQUIRE(scanSanOk);
        CSPPLUS_REQUIRE(scanProf.modules.size() == 1u && scanProf.Module("channelB.idleGate") != nullptr);
        CSPPLUS_REQUIRE(scanProf.Module("brushLab") == nullptr);
        CSPPLUS_REQUIRE(scanProf.Module("channelA.core") == nullptr);
        CSPPLUS_REQUIRE(scanProf.Module("channelB.menu") == nullptr);
        CSPPLUS_REQUIRE(stripped.size() >= 3u);
        CSPPLUS_REQUIRE(scanProf.rawJsonUtf8.empty());
        CSPPLUS_REQUIRE(scanProf.resources.empty() && scanProf.vtables.empty() && scanProf.offsets.empty());
        CSPPLUS_REQUIRE(!scanProf.forceOverride);

        // Even with allowDevOverride=true, ScanCache stays strictly T1-only and exposes ZERO rawJsonUtf8!
        for (bool devFlag : { false, true }) {
            PopulateHostProfileV2View(view, true, scanProf, devFlag, CodeHashState::NotConfigured, false,
                                      kFake520Sha, "", empty, &trust, &purpose, &devActive);
            CSPPLUS_REQUIRE(trust == ProfileTrustState::ScanCacheT1Only);
            CSPPLUS_REQUIRE(purpose == ProfilePurpose::RuntimeScanT1Only);
            CSPPLUS_REQUIRE(!devActive);
            CSPPLUS_REQUIRE(view.allowedModuleScopeMask == kProfileScopeChannelBT1);
            CSPPLUS_REQUIRE(view.rawJsonUtf8 == nullptr && view.rawJsonLength == 0u);
            CSPPLUS_REQUIRE(HostProfileViewAllowsScope(&view, kProfileScopeChannelBT1));
            CSPPLUS_REQUIRE(!HostProfileViewAllowsScope(&view, kProfileScopeChannelBAll));
            CSPPLUS_REQUIRE(!HostProfileViewAllowsScope(&view, kProfileScopeChannelACore));
            CSPPLUS_REQUIRE(!HostProfileViewAllowsScope(&view, kProfileScopeBrushLab));
        }

        // 3g. Tampered scan-cache with ONLY unauthorized non-T1 modules -> rejected completely!
        HostProfileV2 badScanProf = installProf;
        badScanProf.source = ProfileSource::ScanCache;
        badScanProf.modules.clear();
        {
            ModuleProfile mBrush{}; mBrush.name = "brushLab"; mBrush.tier = ModuleTier::T2; mBrush.verified = true;
            ModuleProfile mChanA{}; mChanA.name = "channelA.core"; mChanA.tier = ModuleTier::T1; mChanA.verified = true;
            badScanProf.modules["brushLab"] = mBrush;
            badScanProf.modules["channelA.core"] = mChanA;
        }
        CSPPLUS_REQUIRE(!SanitizeScanCacheProfile(badScanProf, &stripped));
        CSPPLUS_REQUIRE(badScanProf.modules.empty() && stripped.size() == 2u);

        // 3h. Corrupted JSON rejected cleanly, and ScanCache never competes inside SelectBestProfileCandidate!
        HostProfileV2 corrupt{};
        CSPPLUS_REQUIRE(!ParseHostProfileV2Json("{corrupted_json", corrupt));
        std::vector<HostProfileV2> scanOnlyCands = { scanProf };
        CSPPLUS_REQUIRE(SelectBestProfileCandidate(scanOnlyCands, kFake520Sha, kPluginAbiVersion, true) == nullptr);
    }
}

static void TestAllFiveGuardKinds() {
    HostProfileV2 p{};
    { const bool _csp_ok = static_cast<bool>(ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2), p)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ParseHostProfileV2Json(MakeSampleProfileJson(kFake520Sha, 1, 2, 2), p)"); }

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
    { const bool _csp_ok = static_cast<bool>(ExtractIdleGateBinding(p, ig)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractIdleGateBinding(p, ig)"); }
    uint8_t captured[32]{};
    { const bool _csp_ok = static_cast<bool>(VerifyGuardAndRead(fakeBase, ig.guardReset, reader, captured) == ModuleStatus::Ready); CSPPLUS_REQUIRE_MSG(_csp_ok, "VerifyGuardAndRead(fakeBase, ig.guardReset, reader, captured) == ModuleStatus::Ready"); }
    CSPPLUS_REQUIRE(captured[9] == 0x60); // Live wildcard byte preserved for trampoline!
    { const bool _csp_ok = static_cast<bool>(VerifyGuardAndRead(fakeBase, ig.guardCompare, reader) == ModuleStatus::Ready); CSPPLUS_REQUIRE_MSG(_csp_ok, "VerifyGuardAndRead(fakeBase, ig.guardCompare, reader) == ModuleStatus::Ready"); }

    // Tamper 1 byte in PatchSite -> GuardMismatch
    mem[0x1140 + 4] ^= 0x01;
    { const bool _csp_ok = static_cast<bool>(VerifyGuardAndRead(fakeBase, ig.guardCompare, reader) == ModuleStatus::GuardMismatch); CSPPLUS_REQUIRE_MSG(_csp_ok, "VerifyGuardAndRead(fakeBase, ig.guardCompare, reader) == ModuleStatus::GuardMismatch"); }

    // 2. OffsetInsn (disp32 = 0x240 and disp8 = 0x20)
    const auto* editMod = p.Module("channelB.nativePrefEditBox");
    CSPPLUS_REQUIRE(editMod && editMod->guards.size() == 2);
    const uint8_t insnDisp32[14] = {0x48,0x81,0xc1,0x40,0x02,0x00,0x00,0x48,0x8b,0x01,0x48,0xff,0x60,0x10};
    const uint8_t insnDisp8[5]   = {0x48,0x8b,0x41,0x20,0xc3};
    std::memcpy(mem.data() + 0x1500, insnDisp32, sizeof(insnDisp32));
    std::memcpy(mem.data() + 0x1520, insnDisp8, sizeof(insnDisp8));
    CSPPLUS_REQUIRE(VerifyGuards(fakeBase, editMod->guards, reader) == ModuleStatus::Ready);

    // Drift struct offset 0x240 -> 0x248 -> OffsetMismatch!
    mem[0x1500 + 3] = 0x48;
    { const bool _csp_ok = static_cast<bool>(VerifyGuardAndRead(fakeBase, editMod->guards[0], reader) == ModuleStatus::OffsetMismatch); CSPPLUS_REQUIRE_MSG(_csp_ok, "VerifyGuardAndRead(fakeBase, editMod->guards[0], reader) == ModuleStatus::OffsetMismatch"); }
    mem[0x1500 + 3] = 0x40;
    // Drift disp8 0x20 -> 0x28 -> OffsetMismatch!
    mem[0x1520 + 3] = 0x28;
    { const bool _csp_ok = static_cast<bool>(VerifyGuardAndRead(fakeBase, editMod->guards[1], reader) == ModuleStatus::OffsetMismatch); CSPPLUS_REQUIRE_MSG(_csp_ok, "VerifyGuardAndRead(fakeBase, editMod->guards[1], reader) == ModuleStatus::OffsetMismatch"); }

    // 3. CallSite (forward e8 0x1600 -> 0x2000; backward e8 0x1610 -> 0x1200)
    const auto* vhsvMod = p.Module("channelB.vhsv");
    CSPPLUS_REQUIRE(vhsvMod && vhsvMod->guards.size() == 2);
    auto writeCall = [&](uint32_t site, uint32_t target) {
        mem[site] = 0xe8;
        int32_t rel = static_cast<int32_t>(static_cast<int64_t>(target) - static_cast<int64_t>(site + 5));
        std::memcpy(mem.data() + site + 1, &rel, 4);
    };
    writeCall(0x1600, 0x2000);
    writeCall(0x1610, 0x1200);
    CSPPLUS_REQUIRE(VerifyGuards(fakeBase, vhsvMod->guards, reader) == ModuleStatus::Ready);

    // Wrong call target even though opcode is still e8 -> GuardMismatch!
    writeCall(0x1600, 0x2010);
    { const bool _csp_ok = static_cast<bool>(VerifyGuardAndRead(fakeBase, vhsvMod->guards[0], reader) == ModuleStatus::GuardMismatch); CSPPLUS_REQUIRE_MSG(_csp_ok, "VerifyGuardAndRead(fakeBase, vhsvMod->guards[0], reader) == ModuleStatus::GuardMismatch"); }

    // 4. DataRef (48 8d 0d disp32 e8 at 0x1000 pointing to 0x555f1c8; nextIp = 0x1007)
    const auto* qRef = p.DataRef("commandQueryEventGlobal");
    CSPPLUS_REQUIRE(qRef != nullptr);
    mem[0x1000] = 0x48; mem[0x1001] = 0x8d; mem[0x1002] = 0x0d; mem[0x1007] = 0xe8;
    int32_t disp = static_cast<int32_t>(static_cast<int64_t>(0x555f1c8u) - static_cast<int64_t>(0x1000u + 7u));
    std::memcpy(mem.data() + 0x1003, &disp, 4);
    CSPPLUS_REQUIRE(VerifyDataRef(fakeBase, *qRef, reader) == ModuleStatus::Ready);

    // Shift global address by +8 -> GuardMismatch!
    disp += 8;
    std::memcpy(mem.data() + 0x1003, &disp, 4);
    CSPPLUS_REQUIRE(VerifyDataRef(fakeBase, *qRef, reader) == ModuleStatus::GuardMismatch);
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
        { const bool _csp_ok = static_cast<bool>(TryBuildBuiltinProfileV2(tc.sha, prof)); CSPPLUS_REQUIRE_MSG(_csp_ok, "TryBuildBuiltinProfileV2(tc.sha, prof)"); }
        CSPPLUS_REQUIRE(CspHost::selected.load() == CspHost::Kind::Unknown); // Must stay side-effect-free!
        IdleGateBinding ig{};
        WorkTimeDisplayBinding wt{};
        MenuBinding mb{};
        NativeSkinBinding sb{};
        { const bool _csp_ok = static_cast<bool>(ExtractIdleGateBinding(prof, ig) && ig.present); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractIdleGateBinding(prof, ig) && ig.present"); }
        { const bool _csp_ok = static_cast<bool>(ExtractWorkTimeDisplayBinding(prof, wt) && wt.present && wt.durationItemId == tc.durationId); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractWorkTimeDisplayBinding(prof, wt) && wt.present && wt.durationItemId == tc.durationId"); }
        { const bool _csp_ok = static_cast<bool>(ExtractMenuBinding(prof, mb) && mb.present); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractMenuBinding(prof, mb) && mb.present"); }
        CSPPLUS_REQUIRE(mb.helpItemId == tc.helpId);
        CSPPLUS_REQUIRE(mb.guardShortcutCatalog.len == tc.catGuardLen);
        CSPPLUS_REQUIRE(mb.capFlipPivotCommands == tc.expectFlipCap);
        CSPPLUS_REQUIRE((mb.rvaMakeSeparator != 0) == tc.expectSep);
        { const bool _csp_ok = static_cast<bool>(ExtractNativeSkinBinding(prof, sb) && sb.present); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractNativeSkinBinding(prof, sb) && sb.present"); }
    }
    // CSP 5.1.5 exact separator & setChecked RVAs
    HostProfileV2 p515{};
    { const bool _csp_ok = static_cast<bool>(TryBuildBuiltinProfileV2(Csp515::Hash, p515)); CSPPLUS_REQUIRE_MSG(_csp_ok, "TryBuildBuiltinProfileV2(Csp515::Hash, p515)"); }
    MenuBinding m515{};
    { const bool _csp_ok = static_cast<bool>(ExtractMenuBinding(p515, m515)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractMenuBinding(p515, m515)"); }
    CSPPLUS_REQUIRE(m515.rvaMakeSeparator == 0x1a75730u && m515.rvaSetChecked == 0x1a3b120u);
    CSPPLUS_REQUIRE(m515.rvaLoadMenu == static_cast<uint32_t>(Csp515::Rva(0x1a3c6c0)));
}

static void CleanDirFiles(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

static void TestCrashGuardSentinel(const std::wstring& tempDir) {
    CreateDirectoryW(tempDir.c_str(), nullptr);
    CleanDirFiles(tempDir);
    const std::wstring lockPath = tempDir + L"\\init.lock";
    const std::wstring statePath = tempDir + L"\\crash-guard.ini";

    const uint64_t kCreate1 = 133000000000000001ull;
    const uint64_t kCreate2 = 133000000000000002ull;

    // 1. Clean first startup -> creates per-instance lock; MarkHealthy removes ONLY own lock.
    {
        CrashGuardSentinel g;
        { const bool _csp_ok = static_cast<bool>(g.EvaluateOnStartup(lockPath, statePath, 1001, kCreate1, 100, kFake520Sha, 1,
                                   [](uint32_t, uint64_t) { return false; })); CSPPLUS_REQUIRE_MSG(_csp_ok, "g.EvaluateOnStartup(1001)"); }
        CSPPLUS_REQUIRE(!g.RecordedCrashOnThisLaunch() && g.TotalCrashes() == 0 && !g.GlobalSafeMode());
        const std::wstring ownLock = g.OwnLockPath();
        CSPPLUS_REQUIRE(!ownLock.empty() && GetFileAttributesW(ownLock.c_str()) != INVALID_FILE_ATTRIBUTES);
        { const bool _csp_ok = g.UpdateStage("channelB.menu"); CSPPLUS_REQUIRE_MSG(_csp_ok, "UpdateStage(menu)"); }
        g.MarkHealthy();
        CSPPLUS_REQUIRE(GetFileAttributesW(ownLock.c_str()) == INVALID_FILE_ATTRIBUTES);
    }

    // 2. Simulate crash inside channelB.canvasFlip (lock left behind), then next launch checks live PID+creationTime
    {
        CrashGuardSentinel crash1;
        { const bool _csp_ok = static_cast<bool>(crash1.EvaluateOnStartup(lockPath, statePath, 2001, kCreate1, 200, kFake520Sha, 1,
                                        [](uint32_t, uint64_t) { return false; })); CSPPLUS_REQUIRE_MSG(_csp_ok, "crash1.EvaluateOnStartup"); }
        { const bool _csp_ok = static_cast<bool>(crash1.UpdateStage("channelB.canvasFlip")); CSPPLUS_REQUIRE_MSG(_csp_ok, "crash1.UpdateStage"); }
        // Process dies without MarkHealthy()!
    }

    // 2a. If PID 2001 with EXACT same creationTime is still running (multi-instance), do NOT count crash
    //     and MarkHealthy() of instance 2002 MUST NOT delete instance 2001's lock! (R02)
    {
        CrashGuardSentinel aliveCheck;
        { const bool _csp_ok = static_cast<bool>(aliveCheck.EvaluateOnStartup(lockPath, statePath, 2002, kCreate2, 250, kFake520Sha, 1,
                                            [&](uint32_t pid, uint64_t ct) { return pid == 2001 && ct == kCreate1; })); CSPPLUS_REQUIRE_MSG(_csp_ok, "aliveCheck.EvaluateOnStartup"); }
        CSPPLUS_REQUIRE(!aliveCheck.RecordedCrashOnThisLaunch() && aliveCheck.TotalCrashes() == 0);
        aliveCheck.MarkHealthy();
    }

    // 2b. PID 2001 was REUSED by another process (creationTime differs -> isAliveFn returns false) => Crash #1 recorded!
    {
        CrashGuardSentinel launchAfter1;
        { const bool _csp_ok = static_cast<bool>(launchAfter1.EvaluateOnStartup(lockPath, statePath, 3001, kCreate2, 400, kFake520Sha, 1,
                                              [&](uint32_t pid, uint64_t ct) { return pid == 2001 && ct == kCreate2; })); CSPPLUS_REQUIRE_MSG(_csp_ok, "launchAfter1.EvaluateOnStartup"); }
        CSPPLUS_REQUIRE(launchAfter1.RecordedCrashOnThisLaunch());
        CSPPLUS_REQUIRE(launchAfter1.LastCrashedStage() == "channelB.canvasFlip");
        CSPPLUS_REQUIRE(launchAfter1.TotalCrashes() == 1);
        CSPPLUS_REQUIRE(launchAfter1.StageCrashCount("channelB.canvasFlip") == 1);
        CSPPLUS_REQUIRE(!launchAfter1.IsStageBlocked("channelB.canvasFlip", ModuleTier::T2)); // Threshold is 2
        CSPPLUS_REQUIRE(!launchAfter1.GlobalSafeMode());
        // Simulate 2nd crash in same stage
        { const bool _csp_ok = static_cast<bool>(launchAfter1.UpdateStage("channelB.canvasFlip")); CSPPLUS_REQUIRE_MSG(_csp_ok, "launchAfter1.UpdateStage"); }
    }

    // 3. After 2nd crash on channelB.canvasFlip -> ONLY channelB.canvasFlip is blocked! Other T2 unaffected!
    {
        CrashGuardSentinel launchAfter2;
        { const bool _csp_ok = static_cast<bool>(launchAfter2.EvaluateOnStartup(lockPath, statePath, 3002, kCreate2, 500, kFake520Sha, 1,
                                              [](uint32_t, uint64_t) { return false; })); CSPPLUS_REQUIRE_MSG(_csp_ok, "launchAfter2.EvaluateOnStartup"); }
        CSPPLUS_REQUIRE(launchAfter2.TotalCrashes() == 2);
        CSPPLUS_REQUIRE(launchAfter2.IsStageBlocked("channelB.canvasFlip", ModuleTier::T2));
        CSPPLUS_REQUIRE(!launchAfter2.IsStageBlocked("channelB.history", ModuleTier::T2));
        CSPPLUS_REQUIRE(!launchAfter2.GlobalSafeMode());
        // Simulate 3rd crash in another stage -> escalates to globalSafeMode!
        { const bool _csp_ok = static_cast<bool>(launchAfter2.UpdateStage("channelB.history")); CSPPLUS_REQUIRE_MSG(_csp_ok, "launchAfter2.UpdateStage"); }
    }

    // 4. After 3rd total crash -> GlobalSafeMode activates (blocks all T2/T3, keeps T1 unblocked)
    {
        CrashGuardSentinel launchAfter3;
        { const bool _csp_ok = static_cast<bool>(launchAfter3.EvaluateOnStartup(lockPath, statePath, 3003, kCreate2, 600, kFake520Sha, 1,
                                              [](uint32_t, uint64_t) { return false; })); CSPPLUS_REQUIRE_MSG(_csp_ok, "launchAfter3.EvaluateOnStartup"); }
        CSPPLUS_REQUIRE(launchAfter3.TotalCrashes() == 3);
        CSPPLUS_REQUIRE(launchAfter3.GlobalSafeMode());
        CSPPLUS_REQUIRE(launchAfter3.IsStageBlocked("channelB.scrollbarHide", ModuleTier::T2));
        CSPPLUS_REQUIRE(launchAfter3.IsStageBlocked("channelA.brushLab", ModuleTier::T3));
        CSPPLUS_REQUIRE(!launchAfter3.IsStageBlocked("channelB.menu", ModuleTier::T1));
        launchAfter3.MarkHealthy();
    }

    // 5. Auto-heal via per-bucket isolation on profileRevision update (1 -> 2): rev 2 starts clean,
    //    AND rev 1 bucket remains preserved (does not wipe rev 1)!
    {
        CrashGuardSentinel healedByRev;
        { const bool _csp_ok = static_cast<bool>(healedByRev.EvaluateOnStartup(lockPath, statePath, 3004, kCreate2, 700, kFake520Sha, 2,
                                             [](uint32_t, uint64_t) { return false; })); CSPPLUS_REQUIRE_MSG(_csp_ok, "healedByRev.EvaluateOnStartup"); }
        CSPPLUS_REQUIRE(!healedByRev.GlobalSafeMode());
        CSPPLUS_REQUIRE(healedByRev.TotalCrashes() == 0);
        CSPPLUS_REQUIRE(!healedByRev.IsStageBlocked("channelB.canvasFlip", ModuleTier::T2));
        { const bool _csp_ok = static_cast<bool>(healedByRev.UpdateStage("channelB.canvasFlip")); CSPPLUS_REQUIRE_MSG(_csp_ok, "healedByRev.UpdateStage"); }
    }

    // 6. Auto-heal via per-bucket isolation on exeSha256 upgrade: clean bucket & late UpdateStage re-arms own lock.
    {
        CrashGuardSentinel healedByExe;
        { const bool _csp_ok = static_cast<bool>(healedByExe.EvaluateOnStartup(lockPath, statePath, 3005, kCreate2, 800, Csp515::Hash, 2,
                                             [](uint32_t, uint64_t) { return false; })); CSPPLUS_REQUIRE_MSG(_csp_ok, "healedByExe.EvaluateOnStartup"); }
        CSPPLUS_REQUIRE(!healedByExe.RecordedCrashOnThisLaunch());
        CSPPLUS_REQUIRE(healedByExe.TotalCrashes() == 0);
        CSPPLUS_REQUIRE(!healedByExe.GlobalSafeMode());
        healedByExe.MarkHealthy();

        const std::wstring ownLock = healedByExe.OwnLockPath();
        { const bool _csp_ok = static_cast<bool>(healedByExe.UpdateStage("channelA.brushLab")); CSPPLUS_REQUIRE_MSG(_csp_ok, "healedByExe.UpdateStage(brushLab)"); }
        CSPPLUS_REQUIRE(GetFileAttributesW(ownLock.c_str()) != INVALID_FILE_ATTRIBUTES);
        healedByExe.MarkHealthy();
        CSPPLUS_REQUIRE(GetFileAttributesW(ownLock.c_str()) == INVALID_FILE_ATTRIBUTES);

        CrashGuardSentinel nextClean;
        { const bool _csp_ok = static_cast<bool>(nextClean.EvaluateOnStartup(lockPath, statePath, 3006, kCreate2, 900, Csp515::Hash, 2,
                                           [](uint32_t, uint64_t) { return false; })); CSPPLUS_REQUIRE_MSG(_csp_ok, "nextClean.EvaluateOnStartup"); }
        CSPPLUS_REQUIRE(!nextClean.RecordedCrashOnThisLaunch() && nextClean.TotalCrashes() == 0);
        nextClean.MarkHealthy();
    }

    // Verify rev 1 bucket was NOT wiped by rev 2 or Csp515 launches (R02 bucket isolation!)
    {
        CrashGuardSentinel verifyRev1Preserved;
        { const bool _csp_ok = verifyRev1Preserved.EvaluateOnStartup(lockPath, statePath, 3007, kCreate2, 950, kFake520Sha, 1,
                                            [](uint32_t, uint64_t) { return false; }); CSPPLUS_REQUIRE_MSG(_csp_ok, "verifyRev1Preserved"); }
        CSPPLUS_REQUIRE(verifyRev1Preserved.TotalCrashes() == 3);
        CSPPLUS_REQUIRE(verifyRev1Preserved.GlobalSafeMode());
        verifyRev1Preserved.MarkHealthy();
    }

    CleanDirFiles(tempDir);
}

static void TestR02MultiInstanceInterleavedAndP07StagePersist(const std::wstring& tempDir) {
    const std::wstring subDir = tempDir + L"\\r02_p07";
    CreateDirectoryW(tempDir.c_str(), nullptr);
    CreateDirectoryW(subDir.c_str(), nullptr);
    CleanDirFiles(subDir);
    const std::wstring lockPath = subDir + L"\\init.lock";
    const std::wstring statePath = subDir + L"\\crash-guard.ini";

    // R02 Exact Multi-Instance Interleaved Crash vs Healthy Exit Scenario
    {
        CrashGuardSentinel instA, instB;
        const bool okA = instA.EvaluateOnStartup(lockPath, statePath, 41001, 1001ULL, 100ULL, kFake520Sha, 7,
            [](uint32_t, uint64_t) { return false; });
        CSPPLUS_REQUIRE(okA);
        const bool okB = instB.EvaluateOnStartup(lockPath, statePath, 41002, 1002ULL, 110ULL, kFake520Sha, 7,
            [](uint32_t pid, uint64_t ct) { return pid == 41001 && ct == 1001ULL; });
        CSPPLUS_REQUIRE(okB);
        CSPPLUS_REQUIRE(instA.OwnLockPath() != instB.OwnLockPath());

        const bool updB = instB.UpdateStage("channelB.canvasFlip");
        CSPPLUS_REQUIRE(updB);
        const bool updA = instA.UpdateStage("channelB.menu");
        CSPPLUS_REQUIRE(updA);

        // A marks healthy -> ONLY A's lock vanishes; B's lock MUST remain!
        instA.MarkHealthy();
        CSPPLUS_REQUIRE(GetFileAttributesW(instA.OwnLockPath().c_str()) == INVALID_FILE_ATTRIBUTES);
        CSPPLUS_REQUIRE(GetFileAttributesW(instB.OwnLockPath().c_str()) != INVALID_FILE_ATTRIBUTES);
        // B crashes without MarkHealthy()
    }

    // Instance C starts after B died -> attributes ONLY B's stage ("channelB.canvasFlip") once!
    {
        CrashGuardSentinel instC;
        const bool okC = instC.EvaluateOnStartup(lockPath, statePath, 41003, 1003ULL, 200ULL, kFake520Sha, 7,
            [](uint32_t, uint64_t) { return false; });
        CSPPLUS_REQUIRE(okC);
        CSPPLUS_REQUIRE(instC.RecordedCrashOnThisLaunch());
        CSPPLUS_REQUIRE(instC.LastCrashedStage() == "channelB.canvasFlip");
        CSPPLUS_REQUIRE(instC.TotalCrashes() == 1);
        CSPPLUS_REQUIRE(instC.StageCrashCount("channelB.canvasFlip") == 1);
        CSPPLUS_REQUIRE(instC.StageCrashCount("channelB.menu") == 0);
        instC.MarkHealthy();
    }

    // Instance D starts cleanly -> dead lock already consumed once; verify P07 coalescing & FlushFileBuffers check!
    {
        CrashGuardSentinel instD;
        const bool okD = instD.EvaluateOnStartup(lockPath, statePath, 41004, 1004ULL, 300ULL, kFake520Sha, 7,
            [](uint32_t, uint64_t) { return false; });
        CSPPLUS_REQUIRE(okD);
        CSPPLUS_REQUIRE(!instD.RecordedCrashOnThisLaunch());
        CSPPLUS_REQUIRE(instD.TotalCrashes() == 1);

        // P07: Coalescing duplicate UpdateStage calls eliminates redundant synchronous disk flushes
        const uint32_t writesBefore = instD.StageWriteCount();
        const bool u1 = instD.UpdateStage("channelB.menu");
        CSPPLUS_REQUIRE(u1);
        for (int i = 0; i < 9; ++i) {
            const bool dup = instD.UpdateStage("channelB.menu");
            CSPPLUS_REQUIRE(dup);
        }
        CSPPLUS_REQUIRE(instD.StageWriteCount() == writesBefore + 1);
        CSPPLUS_REQUIRE(instD.CoalescedStageWrites() == 9);

        // P07: FlushFileBuffers failure MUST be detected, leave zero .tmp residue, preserve prior persisted stage,
        //      and RETRYING the exact same stage after recovery MUST write to disk (never falsely coalesce)!
        const uint32_t writesBeforeFail = instD.StageWriteCount();
        const uint32_t coalescedBeforeFail = instD.CoalescedStageWrites();
        instD.SetSimulateFlushFailureForTests(true);
        const bool badFlush = instD.UpdateStage("channelB.retryAfterFlushFail");
        CSPPLUS_REQUIRE(!badFlush);
        CSPPLUS_REQUIRE(instD.LastFlushFailed());
        CSPPLUS_REQUIRE(instD.PersistedStage() == "channelB.menu");
        instD.SetSimulateFlushFailureForTests(false);

        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((subDir + L"\\*.tmp.*").c_str(), &fd);
        CSPPLUS_REQUIRE(h == INVALID_HANDLE_VALUE);

        // Retry the exact same stage -> MUST actually write to disk (NOT coalesce!)
        const bool retryOk = instD.UpdateStage("channelB.retryAfterFlushFail");
        CSPPLUS_REQUIRE(retryOk);
        CSPPLUS_REQUIRE(instD.StageWriteCount() == writesBeforeFail + 1u);
        CSPPLUS_REQUIRE(instD.CoalescedStageWrites() == coalescedBeforeFail);
        CSPPLUS_REQUIRE(instD.PersistedStage() == "channelB.retryAfterFlushFail");

        // P07: Replace (MoveFileExW) failure must also fail cleanly, leave zero .tmp, and retry properly!
        instD.SetSimulateReplaceFailureForTests(true);
        const bool badReplace = instD.UpdateStage("channelB.retryAfterReplaceFail");
        CSPPLUS_REQUIRE(!badReplace);
        CSPPLUS_REQUIRE(instD.PersistedStage() == "channelB.retryAfterFlushFail");
        instD.SetSimulateReplaceFailureForTests(false);
        HANDLE hTmp2 = FindFirstFileW((subDir + L"\\*.tmp.*").c_str(), &fd);
        CSPPLUS_REQUIRE(hTmp2 == INVALID_HANDLE_VALUE);
        const bool retryReplaceOk = instD.UpdateStage("channelB.retryAfterReplaceFail");
        CSPPLUS_REQUIRE(retryReplaceOk);
        CSPPLUS_REQUIRE(instD.PersistedStage() == "channelB.retryAfterReplaceFail");

        std::printf("[P07] CrashGuard stage persist: actualWrites=%u coalesced=%u totalWriteUs=%llu lastFlushChecked=YES\n",
                    instD.StageWriteCount(), instD.CoalescedStageWrites(),
                    static_cast<unsigned long long>(instD.TotalStageWriteUs()));
        // Intentionally crash instD (no MarkHealthy) so next instance verifies persisted stage on disk!
    }

    // Verify P07 retry actually hit disk (next instance reads "channelB.retryAfterReplaceFail", NOT "channelB.menu"!)
    {
        CrashGuardSentinel instE;
        const bool okE = instE.EvaluateOnStartup(lockPath, statePath, 41005, 1005ULL, 350ULL, kFake520Sha, 7,
            [](uint32_t, uint64_t) { return false; });
        CSPPLUS_REQUIRE(okE);
        CSPPLUS_REQUIRE(instE.RecordedCrashOnThisLaunch());
        CSPPLUS_REQUIRE(instE.LastCrashedStage() == "channelB.retryAfterReplaceFail");
        CSPPLUS_REQUIRE(instE.TotalCrashes() == 2u);
        instE.MarkHealthy();
    }

    // R02 Round-2: Persist crash count + consumed instance ID BEFORE deleting dead lock!
    // Subcase A: SaveState flush failure MUST keep dead lock on disk so next healthy startup never loses the crash!
    {
        const std::string shaR02(64, 'c');
        CrashGuardSentinel crashedInst;
        CSPPLUS_REQUIRE(crashedInst.EvaluateOnStartup(lockPath, statePath, 42001, 2001ULL, 400ULL, shaR02, 9,
            [](uint32_t, uint64_t) { return false; }));
        CSPPLUS_REQUIRE(crashedInst.UpdateStage("r02.lost_if_deleted_early"));
        const std::wstring crashedLockPath = crashedInst.OwnLockPath();
        // crashedInst dies without MarkHealthy

        CrashGuardSentinel failSaveInst;
        failSaveInst.SetSimulateFlushFailureForTests(true);
        const bool savedOk = failSaveInst.EvaluateOnStartup(lockPath, statePath, 42002, 2002ULL, 410ULL, shaR02, 9,
            [](uint32_t, uint64_t) { return false; });
        CSPPLUS_REQUIRE(!savedOk);
        // Dead lock MUST STILL EXIST on disk because SaveState failed!
        CSPPLUS_REQUIRE(GetFileAttributesW(crashedLockPath.c_str()) != INVALID_FILE_ATTRIBUTES);

        // Next healthy instance MUST recover & durably persist the crash count = 1, then delete dead lock!
        CrashGuardSentinel recoverInst;
        CSPPLUS_REQUIRE(recoverInst.EvaluateOnStartup(lockPath, statePath, 42003, 2003ULL, 420ULL, shaR02, 9,
            [](uint32_t, uint64_t) { return false; }));
        CSPPLUS_REQUIRE(recoverInst.RecordedCrashOnThisLaunch());
        CSPPLUS_REQUIRE(recoverInst.TotalCrashes() == 1u);
        CSPPLUS_REQUIRE(recoverInst.StageCrashCount("r02.lost_if_deleted_early") == 1u);
        CSPPLUS_REQUIRE(GetFileAttributesW(crashedLockPath.c_str()) == INVALID_FILE_ATTRIBUTES);
        recoverInst.MarkHealthy();

        // Subcase B: SaveState succeeds, but deleting dead lock fails -> restart MUST NOT double-count!
        CrashGuardSentinel crashed2;
        CSPPLUS_REQUIRE(crashed2.EvaluateOnStartup(lockPath, statePath, 42004, 2004ULL, 430ULL, shaR02, 9,
            [](uint32_t, uint64_t) { return false; }));
        CSPPLUS_REQUIRE(crashed2.UpdateStage("r02.delete_lock_failed"));
        const std::wstring crashed2LockPath = crashed2.OwnLockPath();

        CrashGuardSentinel delFailInst;
        delFailInst.SetSimulateDeleteLockFailureForTests(true);
        CSPPLUS_REQUIRE(delFailInst.EvaluateOnStartup(lockPath, statePath, 42005, 2005ULL, 440ULL, shaR02, 9,
            [](uint32_t, uint64_t) { return false; }));
        CSPPLUS_REQUIRE(delFailInst.RecordedCrashOnThisLaunch());
        CSPPLUS_REQUIRE(delFailInst.TotalCrashes() == 2u);
        CSPPLUS_REQUIRE(delFailInst.StageCrashCount("r02.delete_lock_failed") == 1u);
        // Dead lock lingers on disk because DeleteFileW failed!
        CSPPLUS_REQUIRE(GetFileAttributesW(crashed2LockPath.c_str()) != INVALID_FILE_ATTRIBUTES);
        delFailInst.SetSimulateDeleteLockFailureForTests(false);
        delFailInst.MarkHealthy();

        // Next startup sees lingering lock, recognizes consumed ID 42004:2004 -> NO double-count, cleans up lock!
        CrashGuardSentinel dedupInst;
        CSPPLUS_REQUIRE(dedupInst.EvaluateOnStartup(lockPath, statePath, 42006, 2006ULL, 450ULL, shaR02, 9,
            [](uint32_t, uint64_t) { return false; }));
        CSPPLUS_REQUIRE(!dedupInst.RecordedCrashOnThisLaunch());
        CSPPLUS_REQUIRE(dedupInst.TotalCrashes() == 2u);
        CSPPLUS_REQUIRE(dedupInst.StageCrashCount("r02.delete_lock_failed") == 1u);
        CSPPLUS_REQUIRE(GetFileAttributesW(crashed2LockPath.c_str()) == INVALID_FILE_ATTRIBUTES);
        dedupInst.MarkHealthy();
    }

    CleanDirFiles(subDir);
    RemoveDirectoryW(subDir.c_str());
}

static void TestR06LocaleIndependentJsonNumbers() {
    struct LocaleRestorer {
        std::string prev;
        explicit LocaleRestorer() {
            const char* p = std::setlocale(LC_NUMERIC, nullptr);
            if (p) prev = p;
        }
        ~LocaleRestorer() {
            if (!prev.empty()) std::setlocale(LC_NUMERIC, prev.c_str());
            else std::setlocale(LC_NUMERIC, "C");
        }
    } restorer;

    const char* locales[] = {"C", "de-DE", "German_Germany.1252", "zh-CN"};
    int testedLocales = 0;
    for (const char* loc : locales) {
        if (!std::setlocale(LC_NUMERIC, loc)) continue;
        ++testedLocales;
        JsonValue root;
        std::string err;
        const std::string doc = R"({"i":0,"pos":42,"neg":-9876543210,"d1":1.5,"d2":-0.0025,"sci1":1.5e-3,"sci2":-2.75E+4})";
        JsonParser p(doc);
        const bool ok = p.Parse(root, &err);
        CSPPLUS_REQUIRE(ok);
        CSPPLUS_REQUIRE(root.Field("i")->IsInt() && root.Field("i")->intVal == 0);
        CSPPLUS_REQUIRE(root.Field("pos")->IsInt() && root.Field("pos")->intVal == 42);
        CSPPLUS_REQUIRE(root.Field("neg")->IsInt() && root.Field("neg")->intVal == -9876543210LL);
        CSPPLUS_REQUIRE(root.Field("d1")->type == JsonValue::Type::Double && std::fabs(root.Field("d1")->doubleVal - 1.5) < 1e-12);
        CSPPLUS_REQUIRE(root.Field("d2")->type == JsonValue::Type::Double && std::fabs(root.Field("d2")->doubleVal - (-0.0025)) < 1e-12);
        CSPPLUS_REQUIRE(root.Field("sci1")->type == JsonValue::Type::Double && std::fabs(root.Field("sci1")->doubleVal - 0.0015) < 1e-12);
        CSPPLUS_REQUIRE(root.Field("sci2")->type == JsonValue::Type::Double && std::fabs(root.Field("sci2")->doubleVal - (-27500.0)) < 1e-9);
    }
    CSPPLUS_REQUIRE(testedLocales >= 2);
}

static void TestR07Utf16SurrogatesAndUtf8() {
    // 1. Valid supplementary plane surrogate pair -> valid 4-byte UTF-8 U+1F600
    // Also exercises const char*, std::string&& temporary, and std::string_view parser lifetimes (no dangling ref UB).
    {
        JsonValue v;
        std::string err;
        JsonParser p(R"("\uD83D\uDE00")");
        const bool ok = p.Parse(v, &err);
        CSPPLUS_REQUIRE(ok && v.IsString());
        CSPPLUS_REQUIRE(v.strVal == std::string("\xF0\x9F\x98\x80", 4));
        CSPPLUS_REQUIRE(IsValidUtf8(v.strVal));
        const int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, v.strVal.data(),
                                             static_cast<int>(v.strVal.size()), nullptr, 0);
        CSPPLUS_REQUIRE(wlen == 2);

        JsonValue vTmp;
        JsonParser pTmp(std::string(R"("\uD83D\uDE00")"));
        CSPPLUS_REQUIRE(pTmp.Parse(vTmp, &err) && vTmp.IsString() && vTmp.strVal == v.strVal);

        JsonValue vSv;
        constexpr std::string_view svLit = R"("\uD83D\uDE00")";
        JsonParser pSv(svLit);
        CSPPLUS_REQUIRE(pSv.Parse(vSv, &err) && vSv.IsString() && vSv.strVal == v.strVal);
    }

    // 2. Valid raw UTF-8 string
    {
        JsonValue v;
        std::string err;
        const std::string raw = std::string("\"") + "\xE6\xB8\x85\xE6\xBC\x86\xF0\x9F\x98\x80" + "\"";
        JsonParser p(raw);
        const bool ok = p.Parse(v, &err);
        CSPPLUS_REQUIRE(ok && v.IsString() && IsValidUtf8(v.strVal));
    }

    // 3. Reject ALL invalid UTF-16 surrogate escapes and malformed raw UTF-8
    const std::string badInputs[] = {
        R"("\uD800")",
        R"("\uD83Dabc")",
        R"("\uDC00")",
        R"("\uDE00\uD83D")",
        R"("\uD800\uD801")",
        R"("\uD83D\u0041")",
        R"("\uD83D\uDE")",
        std::string("\"") + "\xED\xA0\x80" + "\"",
        std::string("\"") + "\xC0\xAF" + "\"",
        std::string("\"") + "\x80" + "\"",
        std::string("\"") + "\xE4\xB8" + "\"",
    };
    for (const auto& bad : badInputs) {
        JsonValue v;
        std::string err;
        JsonParser p(bad);
        const bool ok = p.Parse(v, &err);
        CSPPLUS_REQUIRE(!ok);
    }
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
        { const bool _csp_ok = static_cast<bool>(ExtractNativePrefBinding(p, nb) && nb.present && !nb.hasPopup && !nb.hasEditBox); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractNativePrefBinding(p, nb) && nb.present && !nb.hasPopup && !nb.hasEditBox"); }
        CSPPLUS_REQUIRE(nb.prefDialogResId == 0x00c00001u && nb.prefPopupBtnResId == 0x00c00003u);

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

        { const bool _csp_ok = static_cast<bool>(ExtractNativePrefBinding(p, nb) && nb.present && nb.hasPopup && nb.hasEditBox); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractNativePrefBinding(p, nb) && nb.present && nb.hasPopup && nb.hasEditBox"); }
        CSPPLUS_REQUIRE(nb.rvaVtPopupButton == 0x4777000u && nb.rvaVtEditBox == 0x4778000u);

        // Unverified shell MUST be rejected
        p.modules["channelB.nativePrefHost"].verified = false;
        { const bool _csp_ok = static_cast<bool>(!ExtractNativePrefBinding(p, nb)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!ExtractNativePrefBinding(p, nb)"); }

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
        { const bool _csp_ok = static_cast<bool>(ExtractNativeAboutBinding(p, ab) && ab.present && ab.aboutDialogResId == 0x000c0001u); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractNativeAboutBinding(p, ab) && ab.present && ab.aboutDialogResId == 0x000c0001u"); }
        CSPPLUS_REQUIRE(ab.hostDisplayName == "CLIP STUDIO PAINT 5.2.0");
        p.modules[abt.name].rvas.erase("scrollText");
        { const bool _csp_ok = static_cast<bool>(!ExtractNativeAboutBinding(p, ab)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!ExtractNativeAboutBinding(p, ab)"); }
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
        { const bool _csp_ok = static_cast<bool>(!ExtractVhsvBinding(p, vb)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!ExtractVhsvBinding(p, vb)"); } // missing guards & symbols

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

        { const bool _csp_ok = static_cast<bool>(ExtractVhsvBinding(p, vb) && vb.present); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractVhsvBinding(p, vb) && vb.present"); }
        CSPPLUS_REQUIRE(vb.rowConfigTables[2] == 0x5b00080u);
        CSPPLUS_REQUIRE(vb.guards.size() == 1);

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
        CSPPLUS_REQUIRE(VerifyGuards(fakeBase, vb.guards, reader) == ModuleStatus::Ready);
        mem[0x101] ^= 0x04; // shift call target
        CSPPLUS_REQUIRE(VerifyGuards(fakeBase, vb.guards, reader) == ModuleStatus::GuardMismatch);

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
        { const bool _csp_ok = static_cast<bool>(ExtractVhsvBinding(p, vb) && vb.present); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractVhsvBinding(p, vb) && vb.present"); }
        CSPPLUS_REQUIRE(vb.fnColorCommit == 0 && vb.fnSliderColorSync == 0);
        CSPPLUS_REQUIRE(vb.dialogCommitReturnPcs[7] == 0x1017u && vb.dialogCommitReturnPcs[8] == 0 && vb.dialogCommitReturnPcs[9] == 0);
        CSPPLUS_REQUIRE(vb.offSelectionViewModel == 0x2c0u && vb.offSelectionViewSliders == 0x330u);
        CSPPLUS_REQUIRE(vb.offSlidersViewVec == 0x278u && vb.offSlidersViewFlags == 0x290u);
        CSPPLUS_REQUIRE(vb.offDialogHsv == 0x90u && vb.offDialogMode == 0x194u && vb.offDialogGuard == 0x1e0u && vb.offDialogRoot == 0x1e8u);
        CSPPLUS_REQUIRE(vb.offColorSingletonMarker == 0x180u && vb.colorRecordSize == 0x58u);
        // Invalid colorRecordSize must be rejected.
        vm.intConstants["colorRecordSize"] = 0x50;
        { const bool _csp_ok = static_cast<bool>(!ExtractVhsvBinding(p, vb)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!ExtractVhsvBinding(p, vb)"); }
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
        { const bool _csp_ok = static_cast<bool>(ScanTextBufferForT1Fallback(text.data(), text.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ScanTextBufferForT1Fallback(text.data(), text.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag)"); }
        CSPPLUS_REQUIRE(!diag.timedOut && diag.foundIdleGate && diag.foundColorPreview);
        CSPPLUS_REQUIRE(diag.idleCompareHits == 1 && diag.resetTimerHits == 1);
        CSPPLUS_REQUIRE(diag.refreshPreviewHits == 1 && diag.nativeHwndHits == 1);
        CSPPLUS_REQUIRE(prof.source == ProfileSource::ScanCache);
        CSPPLUS_REQUIRE(prof.Module("channelB.vhsv") == nullptr); // T2 NEVER emitted!

        IdleGateBinding ig{};
        { const bool _csp_ok = static_cast<bool>(ExtractIdleGateBinding(prof, ig) && ig.present); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractIdleGateBinding(prof, ig) && ig.present"); }
        CSPPLUS_REQUIRE(ig.rvaResetTimer == 0x1360u && ig.rvaIdleCompare == 0x1200u && ig.guardReset.len == 14);

        ColorPreviewDebounceBinding cp{};
        { const bool _csp_ok = static_cast<bool>(ExtractColorPreviewDebounceBinding(prof, cp) && cp.present); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractColorPreviewDebounceBinding(prof, cp) && cp.present"); }
        CSPPLUS_REQUIRE(cp.rvaRefreshPreview == 0x2000u && cp.rvaNativeWindowHandleGlobal == expectedDataRva);

        // Verify live guard checks pass against our synthetic text buffer!
        const uintptr_t fakeBase = 0x40000000ull;
        auto reader = [&](uintptr_t addr, void* out, size_t sz) -> bool {
            if (addr < fakeBase + kTextBase) return false;
            const size_t off = static_cast<size_t>(addr - (fakeBase + kTextBase));
            if (off + sz > text.size()) return false;
            std::memcpy(out, text.data() + off, sz);
            return true;
        };
        { const bool _csp_ok = static_cast<bool>(VerifyGuardAndRead(fakeBase, ig.guardReset, reader) == ModuleStatus::Ready); CSPPLUS_REQUIRE_MSG(_csp_ok, "VerifyGuardAndRead(fakeBase, ig.guardReset, reader) == ModuleStatus::Ready"); }
        { const bool _csp_ok = static_cast<bool>(VerifyGuardAndRead(fakeBase, ig.guardCompare, reader) == ModuleStatus::Ready); CSPPLUS_REQUIRE_MSG(_csp_ok, "VerifyGuardAndRead(fakeBase, ig.guardCompare, reader) == ModuleStatus::Ready"); }
        { const bool _csp_ok = static_cast<bool>(VerifyGuardAndRead(fakeBase, cp.guardRefreshPreview, reader) == ModuleStatus::Ready); CSPPLUS_REQUIRE_MSG(_csp_ok, "VerifyGuardAndRead(fakeBase, cp.guardRefreshPreview, reader) == ModuleStatus::Ready"); }
        { const bool _csp_ok = static_cast<bool>(VerifyGuardAndRead(fakeBase, cp.guardNativeWindowHandle, reader) == ModuleStatus::Ready); CSPPLUS_REQUIRE_MSG(_csp_ok, "VerifyGuardAndRead(fakeBase, cp.guardNativeWindowHandle, reader) == ModuleStatus::Ready"); }

        // Case A2: Atomic scan-cache write + reload round-trip
        const std::wstring cacheDir = tempDir + L"\\scan-cache";
        std::wstring savedPath;
        { const bool _csp_ok = static_cast<bool>(WriteScanCacheJsonAtomic(cacheDir, kFake520Sha, json, &savedPath)); CSPPLUS_REQUIRE_MSG(_csp_ok, "WriteScanCacheJsonAtomic(cacheDir, kFake520Sha, json, &savedPath)"); }
        HANDLE f = CreateFileW(savedPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CSPPLUS_REQUIRE(f != INVALID_HANDLE_VALUE);
        char buf[8192]{};
        DWORD rd = 0;
        { const bool _csp_ok = static_cast<bool>(ReadFile(f, buf, sizeof(buf) - 1, &rd, nullptr) && rd == json.size()); CSPPLUS_REQUIRE_MSG(_csp_ok, "ReadFile(f, buf, sizeof(buf) - 1, &rd, nullptr) && rd == json.size()"); }
        CloseHandle(f);
        HostProfileV2 reloaded{};
        { const bool _csp_ok = static_cast<bool>(ParseHostProfileV2Json(std::string(buf, rd), reloaded)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ParseHostProfileV2Json(std::string(buf, rd), reloaded)"); }
        IdleGateBinding ig2{};
        { const bool _csp_ok = static_cast<bool>(ExtractIdleGateBinding(reloaded, ig2) && ig2.rvaResetTimer == 0x1360u); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractIdleGateBinding(reloaded, ig2) && ig2.rvaResetTimer == 0x1360u"); }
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
        { const bool _csp_ok = static_cast<bool>(ScanTextBufferForT1Fallback(t515.data(), t515.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ScanTextBufferForT1Fallback(t515.data(), t515.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag)"); }
        IdleGateBinding ig{};
        { const bool _csp_ok = static_cast<bool>(ExtractIdleGateBinding(prof, ig) && ig.guardReset.len == 13); CSPPLUS_REQUIRE_MSG(_csp_ok, "ExtractIdleGateBinding(prof, ig) && ig.guardReset.len == 13"); }
    }

    // Case C: Strict uniqueness gate — duplicate idleCompare (2 hits) MUST reject idleGate!
    {
        std::vector<uint8_t> dup = text;
        std::memcpy(dup.data() + 0x3000, idleCmp, sizeof(idleCmp)); // 2nd occurrence
        HostProfileV2 prof{};
        std::string json;
        T1ScanDiagnostics diag{};
        { const bool _csp_ok = static_cast<bool>(ScanTextBufferForT1Fallback(dup.data(), dup.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag)); CSPPLUS_REQUIRE_MSG(_csp_ok, "ScanTextBufferForT1Fallback(dup.data(), dup.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag)"); }
        CSPPLUS_REQUIRE(diag.idleCompareHits == 2 && !diag.foundIdleGate);
        CSPPLUS_REQUIRE(diag.foundColorPreview);
        CSPPLUS_REQUIRE(prof.Module("channelB.idleGate") == nullptr);
        CSPPLUS_REQUIRE(prof.Module("channelB.colorPreviewDebounce") != nullptr);
    }

    // Case D: Budget=0 and simulated mid-scan timeout MUST abort cleanly with timedOut=true!
    {
        HostProfileV2 prof{};
        std::string json;
        T1ScanDiagnostics diag{};
        { const bool _csp_ok = static_cast<bool>(!ScanTextBufferForT1Fallback(text.data(), text.size(), kTextBase, pdata, kFake520Sha, 0, prof, json, &diag)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!ScanTextBufferForT1Fallback(text.data(), text.size(), kTextBase, pdata, kFake520Sha, 0, prof, json, &diag)"); }
        CSPPLUS_REQUIRE(diag.timedOut);

        static uint64_t fakeTick = 1000;
        fakeTick = 1000;
        auto jumpClock = []() -> uint64_t {
            const uint64_t cur = fakeTick;
            fakeTick += 200; // exceeds 150ms budget immediately on first chunk check
            return cur;
        };
        { const bool _csp_ok = static_cast<bool>(!ScanTextBufferForT1Fallback(text.data(), text.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag, jumpClock)); CSPPLUS_REQUIRE_MSG(_csp_ok, "!ScanTextBufferForT1Fallback(text.data(), text.size(), kTextBase, pdata, kFake520Sha, 150, prof, json, &diag, jumpClock)"); }
        CSPPLUS_REQUIRE(diag.timedOut);
    }
}

int wmain(int argc, wchar_t** argv) {
    const std::wstring tempDir = (argc >= 2 && argv[1] && argv[1][0])
        ? std::wstring(argv[1])
        : L"host-profile-v2-test-tmp";
    TestJsonParsingAndSchemaValidation();
    TestCandidateSelectionAntiShadow();
    TestS02ProfileIndexAndThreeStateCodeHash();
    TestR06LocaleIndependentJsonNumbers();
    TestR07Utf16SurrogatesAndUtf8();
    TestAllFiveGuardKinds();
    TestBuiltinProfileParity();
    TestCrashGuardSentinel(tempDir);
    TestR02MultiInstanceInterleavedAndP07StagePersist(tempDir);
    TestChannelBBindingsAndGuardTamper();
    TestT1RuntimeScannerAndScanCache(tempDir);
    puts("PASS host_profile_v2_tests: JSON schema v2, R06 locale-free numbers, R07 strict UTF-16/UTF-8, S02 index+dev-isolation+3-state codeHash, R02 per-bucket/per-instance CrashGuard, P07 coalesce+flush check, 5 GuardKinds, built-in parity, bindings & T1 scanner");
    return 0;
}
