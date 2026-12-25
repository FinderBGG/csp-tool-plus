/*
 * NativeAboutDialog.cpp — Host-native About dialog migrated to CspPlusCoreApi.h
 */

#include "NativeAboutDialog.h"
#include "NativeAboutProfile.h"
#include "ToolPlusAboutContent.h"
#include "CspPlusCoreApi.h"
#include "CspPlusInternal.h"
#include "ChannelBBindings.h"
#include "HostProfileSession.h"

#include <HostProfile.h>
#include <HostProfileV2.h>

#include <array>
#include <cstring>
#include <stdexcept>
#include <string>

namespace NativeAboutDialog {
namespace {

struct Shared {
    void* object = nullptr;
    void* control = nullptr;
};

using Unary = void (*)(void*);
using UnaryInt = void (*)(void*, int);
using TextFn = void (*)(void*, void*);

struct Api {
    Unary releaseControl = nullptr;
    Unary stringDtor = nullptr;
    void* (*stringCtor)(void*) = nullptr;
    wchar_t* (*stringResize)(void*, int) = nullptr;
    Shared* (*create)(void*, Shared*) = nullptr;
    Shared* (*resourceCtor)(Shared*) = nullptr;
    Shared* (*windowFactory)(Shared*, unsigned, Shared*) = nullptr;
    Shared* (*find)(void*, Shared*, unsigned) = nullptr;
    TextFn staticText = nullptr;
    TextFn scrollText = nullptr;
    TextFn title = nullptr;
    UnaryInt editable = nullptr;
    UnaryInt fontSize = nullptr;
    UnaryInt visible = nullptr;
    UnaryInt enabled = nullptr;
    UnaryInt show = nullptr;
    Unary center = nullptr;
    Unary close = nullptr;
    int (*modal)(void*) = nullptr;
    unsigned idBase = 0xb0000u;
    bool resourceOnly = false;
};

Api gApi{};
bool gPrepared = false;
thread_local bool gShowing = false;

template <class T>
T AddrFromHostRva(uintptr_t hostRva) noexcept {
    const uintptr_t base = CspPlus::CspPlusHooks::GetBaseAddr();
    return (base && hostRva) ? reinterpret_cast<T>(base + hostRva) : nullptr;
}

template <class T>
T AddrFromCanonical(uintptr_t canonicalRva) {
    const uintptr_t base = CspPlus::CspPlusHooks::GetBaseAddr();
    if (!base) return nullptr;
    if (CspHost::IsCsp501() || CspHost::IsCsp515()) {
        return reinterpret_cast<T>(base + CspHost::Rva(canonicalRva));
    }
    if (const uint32_t mapped = CspPlusInternal::LookupCanonical510Rva(static_cast<uint32_t>(canonicalRva))) {
        return reinterpret_cast<T>(base + mapped);
    }
    return reinterpret_cast<T>(base + canonicalRva);
}

template <size_t N>
bool VerifyProfileGuards(const NativeAboutProfile::Guard (&guards)[N]) noexcept {
    const uintptr_t base = CspPlus::CspPlusHooks::GetBaseAddr();
    if (!base) return false;
    for (const auto& g : guards) {
        std::array<unsigned char, 24> b{};
        if (!CspPlus::CspPlusHooks::SafeRead(base + g.rva, b.data(), g.size) ||
            std::memcmp(b.data(), g.bytes, g.size) != 0) {
            return false;
        }
    }
    return true;
}

bool PrepareFromProfileV2() noexcept {
    const auto* profile = CspPlus::CspPlusAddresses::Profile();
    if (!profile || !CspPlus::CspPlusAddresses::IsStageBValid()) return false;
    CspProfileV2::NativeAboutBinding ab{};
    if (!CspProfileV2::ExtractNativeAboutBinding(*profile, ab)) return false;
    const uintptr_t base = CspPlus::CspPlusHooks::GetBaseAddr();
    if (!base) return false;
    if (!ab.guards.empty() &&
        CspProfileV2::VerifyGuards(base, ab.guards, CspProfileV2::DefaultProcessMemReader) != CspProfileV2::ModuleStatus::Ready) {
        return false;
    }
    gApi = {};
    gApi.releaseControl = AddrFromHostRva<decltype(gApi.releaseControl)>(ab.rvaReleaseControl);
    gApi.stringCtor     = AddrFromHostRva<decltype(gApi.stringCtor)>(ab.rvaStringCtor);
    gApi.stringDtor     = AddrFromHostRva<decltype(gApi.stringDtor)>(ab.rvaStringDtor);
    gApi.stringResize   = AddrFromHostRva<decltype(gApi.stringResize)>(ab.rvaStringResize);
    gApi.resourceCtor   = AddrFromHostRva<decltype(gApi.resourceCtor)>(ab.rvaResourceCtor);
    gApi.windowFactory  = AddrFromHostRva<decltype(gApi.windowFactory)>(ab.rvaWindowFactory);
    gApi.find           = AddrFromHostRva<decltype(gApi.find)>(ab.rvaWindowFindChild);
    gApi.staticText     = AddrFromHostRva<decltype(gApi.staticText)>(ab.rvaStaticText);
    gApi.fontSize       = AddrFromHostRva<decltype(gApi.fontSize)>(ab.rvaFontSize);
    gApi.editable       = AddrFromHostRva<decltype(gApi.editable)>(ab.rvaEditable);
    gApi.scrollText     = AddrFromHostRva<decltype(gApi.scrollText)>(ab.rvaScrollText);
    gApi.visible        = AddrFromHostRva<decltype(gApi.visible)>(ab.rvaViewSetVisible);
    gApi.enabled        = AddrFromHostRva<decltype(gApi.enabled)>(ab.rvaViewSetEnabled);
    gApi.title          = AddrFromHostRva<decltype(gApi.title)>(ab.rvaWindowSetTitle);
    gApi.center         = AddrFromHostRva<decltype(gApi.center)>(ab.rvaWindowCenter);
    gApi.show           = AddrFromHostRva<decltype(gApi.show)>(ab.rvaWindowShow);
    gApi.modal          = AddrFromHostRva<decltype(gApi.modal)>(ab.rvaWindowRunModal);
    gApi.close          = AddrFromHostRva<decltype(gApi.close)>(ab.rvaWindowClose);
    gApi.idBase         = ab.aboutDialogResId ? (ab.aboutDialogResId & ~0xFFFFu) : 0xc0000u;
    gApi.resourceOnly   = true;
    return gApi.releaseControl && gApi.stringCtor && gApi.stringDtor && gApi.stringResize &&
           gApi.resourceCtor && gApi.windowFactory && gApi.find && gApi.staticText &&
           gApi.scrollText && gApi.title && gApi.editable && gApi.fontSize && gApi.visible &&
           gApi.enabled && gApi.center && gApi.show && gApi.modal && gApi.close;
}

bool Prepare() {
    if (gPrepared) return true;
    const uintptr_t base = CspPlus::CspPlusHooks::GetBaseAddr();
    if (!base) return false;

    if (PrepareFromProfileV2()) {
        gPrepared = true;
        return true;
    }

    if (!CspHost::IsSelected()) return false;
    const bool udm = CspHost::IsUdm405();
    auto safeRead = [](uintptr_t p, void* b, size_t n) noexcept {
        return CspPlus::CspPlusHooks::SafeRead(p, b, n);
    };
    if (CspHost::IsCsp515()) {
        if (!Csp515::Check(base, Csp515::Group::About, safeRead)) return false;
    } else if (CspHost::IsCsp501()) {
        if (!Csp501::Check(base, Csp501::Group::About, safeRead)) return false;
    } else if (udm ? !VerifyProfileGuards(NativeAboutProfile::Udm::Guards)
                   : !VerifyProfileGuards(NativeAboutProfile::Csp::Guards)) {
        return false;
    }

    gApi = {};
#define BIND(field, name) gApi.field = AddrFromCanonical<decltype(gApi.field)>(udm ? NativeAboutProfile::Udm::name : NativeAboutProfile::Csp::name)
    BIND(releaseControl, ReleaseControl);
    BIND(stringCtor, StringCtor);
    BIND(stringDtor, StringDtor);
    BIND(stringResize, StringResize);
    BIND(find, Find);
    if (CspHost::IsCsp515()) {
        gApi.resourceCtor = AddrFromCanonical<decltype(gApi.resourceCtor)>(0x1bc6e10);
        gApi.windowFactory = AddrFromCanonical<decltype(gApi.windowFactory)>(0x19db380);
        gApi.resourceOnly = true;
        gApi.idBase = 0xc0000u;
    } else {
        BIND(create, Create);
        gApi.resourceOnly = false;
        gApi.idBase = 0xb0000u;
    }
    BIND(staticText, StaticText);
    BIND(scrollText, ScrollText);
    BIND(title, Title);
    BIND(editable, Editable);
    BIND(fontSize, FontSize);
    BIND(visible, Visible);
    BIND(enabled, Enabled);
    BIND(center, Center);
    BIND(show, Show);
    BIND(modal, Modal);
    BIND(close, Close);
#undef BIND
    gPrepared = true;
    return true;
}

struct Owned {
    Shared p{};
    Owned() = default;
    Owned(const Owned&) = delete;
    ~Owned() {
        if (p.control) gApi.releaseControl(&p.control);
    }
    Shared Copy() const {
        Shared q = p;
        if (q.control) {
            InterlockedIncrement(reinterpret_cast<LONG*>(static_cast<unsigned char*>(q.control) + 8));
        }
        return q;
    }
};

struct String {
    alignas(16) unsigned char bytes[0x30]{};
    String() { gApi.stringCtor(bytes); }
    String(const String&) = delete;
    ~String() { gApi.stringDtor(bytes); }
    void Set(const std::wstring& value) {
        if (value.size() > 32767) throw std::length_error("about text exceeds native length");
        auto* p = gApi.stringResize(bytes, static_cast<int>(value.size()));
        if (!p) throw std::runtime_error("native string allocation failed");
        std::memcpy(p, value.data(), value.size() * sizeof(wchar_t));
    }
};

void SetText(const Owned& view, const std::wstring& value, TextFn fn) {
    String text;
    text.Set(value);
    auto copy = view.Copy();
    fn(&copy, text.bytes);
}

void SetInt(const Owned& view, int value, UnaryInt fn) {
    auto copy = view.Copy();
    fn(&copy, value);
}

struct WindowLifetime {
    void* window = nullptr;
    bool closed = false;
    ~WindowLifetime() {
        if (window && !closed) {
            try {
                gApi.close(window);
            } catch (...) {
                CspPlus::CspPlusHost::Log("NativeAbout", "Native about cleanup failed.");
            }
        }
    }
    void Close() {
        if (!closed) {
            closed = true;
            gApi.close(window);
        }
    }
};

std::wstring HostDisplayNameWide() {
    const auto name = CspPlus::CspPlusAddresses::DisplayName();
    if (!name.empty()) {
        const int wn = MultiByteToWideChar(CP_UTF8, 0, name.data(), static_cast<int>(name.size()), nullptr, 0);
        if (wn > 0) {
            std::wstring out(static_cast<size_t>(wn), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, name.data(), static_cast<int>(name.size()), out.data(), wn);
            return out;
        }
    }
    if (CspHost::IsCsp515()) return L"CLIP STUDIO PAINT 5.1.5";
    if (CspHost::IsCsp501()) return L"CLIP STUDIO PAINT 5.0.1";
    if (CspHost::IsUdm405()) return CspPlus::UiLanguage::Pick(L"优动漫 PAINT", L"UDM PAINT");
    return L"CLIP STUDIO PAINT";
}

bool ShowPrepared() {
    String diagnostic;
    Owned window;
    const unsigned idBase = gApi.idBase;
    if (gApi.resourceOnly) {
        Shared resource{};
        gApi.resourceCtor(&resource);
        if (!resource.object) {
            if (resource.control) gApi.releaseControl(&resource.control);
            return false;
        }
        gApi.windowFactory(&window.p, idBase + 1u, &resource);
    } else {
        gApi.create(diagnostic.bytes, &window.p);
    }
    if (!window.p.object) return false;
    WindowLifetime lifetime{window.p.object};

    Owned header, credit, body, diagnostics, extraDiagnostics;
    gApi.find(window.p.object, &header.p, idBase + 3u);
    gApi.find(window.p.object, &credit.p, idBase + 4u);
    gApi.find(window.p.object, &body.p, idBase + 6u);
    gApi.find(window.p.object, &diagnostics.p, idBase + 8u);
    if (!header.p.object || !credit.p.object || !body.p.object || !diagnostics.p.object) {
        return false;
    }
    gApi.visible(diagnostics.p.object, 0);
    gApi.enabled(diagnostics.p.object, 0);
    if (gApi.resourceOnly) {
        gApi.find(window.p.object, &extraDiagnostics.p, idBase + 10u);
        if (extraDiagnostics.p.object) {
            gApi.visible(extraDiagnostics.p.object, 0);
            gApi.enabled(extraDiagnostics.p.object, 0);
        }
    }

    std::wstring headline = ToolPlusAboutContent::LocalizedName();
    headline += L"\r\n";
    headline += ToolPlusAboutContent::Version;
    if (CspProfileV2::HostProfileSession::Instance().DevOverrideActive()) {
        headline += L" [DEV PROFILE OVERRIDE]";
    }
    headline += L"\r\n";
    headline += HostDisplayNameWide();
    SetText(header, headline, gApi.staticText);

    SetText(credit, ToolPlusAboutContent::LocalizedVersionNotesLabel(), gApi.staticText);
    gApi.visible(credit.p.object, 1);

    SetInt(body, 0, gApi.editable);
    std::wstring text = ToolPlusAboutContent::LocalizedCredit();
    if (ToolPlusAboutContent::ProjectUrl[0] != L'\0') {
        text += L"\r\n";
        text += ToolPlusAboutContent::ProjectUrl;
    }
    text += L"\r\n\r\n";
    text += ToolPlusAboutContent::LocalizedText();
    SetText(body, text, gApi.scrollText);
    SetInt(body, 10, gApi.fontSize);

    String title;
    title.Set(ToolPlusAboutContent::LocalizedTitle());
    gApi.title(window.p.object, title.bytes);

    gApi.center(window.p.object);
    gApi.show(window.p.object, 1);
    gApi.modal(window.p.object);
    lifetime.Close();
    return true;
}

} // namespace

bool Show() {
    if (gShowing) return false;
    HWND owner = CspPlus::CspPlusHost::GetNativeWindowHandle();
    DWORD pid = 0;
    const DWORD tid = owner ? GetWindowThreadProcessId(owner, &pid) : 0;
    if (!owner || pid != GetCurrentProcessId() || tid != GetCurrentThreadId()) {
        return false;
    }
    try {
        if (!Prepare()) {
            CspPlus::CspPlusHost::Log("NativeAbout", "Native about unavailable: host guard failed.");
            return false;
        }
        struct Scope {
            Scope() { gShowing = true; }
            ~Scope() { gShowing = false; }
        } scope;
        const bool result = ShowPrepared();
        CspPlus::CspPlusHost::Logf("NativeAbout", "Native about result=%s", result ? "closed" : "unavailable");
        return result;
    } catch (...) {
        CspPlus::CspPlusHost::Log("NativeAbout", "Native about dialog raised an exception.");
        return false;
    }
}

} // namespace NativeAboutDialog
