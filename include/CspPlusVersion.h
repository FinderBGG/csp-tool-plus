#pragma once
/*
 * CspPlusVersion.h — Single Source of Product Version & Protocol Identity (B08)
 *
 * Ownership: Integrator / Release Gate (Wave 0 micro-contract).
 *
 * Product version defaults to the repository VERSION file value and may be
 * overridden by build scripts / CI via /DCSPPLUS_PRODUCT_VERSION="26w51c".
 * Trial startup receipt protocol ID is intentionally decoupled from product version.
 */

#ifndef CSPPLUS_PRODUCT_VERSION
#define CSPPLUS_PRODUCT_VERSION "26w51c"
#endif

#define CSPPLUS_WSTRINGIFY_IMPL(x) L##x
#define CSPPLUS_WSTRINGIFY(x)      CSPPLUS_WSTRINGIFY_IMPL(x)

#define CSPPLUS_PRODUCT_VERSION_A   CSPPLUS_PRODUCT_VERSION
#define CSPPLUS_PRODUCT_VERSION_W   CSPPLUS_WSTRINGIFY(CSPPLUS_PRODUCT_VERSION)
#define CSPPLUS_PROJECT_URL_A       "https://github.com/FinderBGG/csp-tool-plus"
#define CSPPLUS_PROJECT_URL_W       L"https://github.com/FinderBGG/csp-tool-plus"
#define CSPPLUS_RELEASES_URL_A      "https://github.com/FinderBGG/csp-tool-plus/releases"
#define CSPPLUS_RELEASES_URL_W      L"https://github.com/FinderBGG/csp-tool-plus/releases"
#define CSPPLUS_UPDATE_FEED_PRIMARY_W  L"https://github.com/FinderBGG/csp-tool-plus/releases/latest/download/latest.json"
#define CSPPLUS_UPDATE_FEED_FALLBACK_W L"https://finderbgg.github.io/csp-tool-plus/latest.json"

/* Stable startup receipt protocol identifier (decoupled from product version). */
#define CSPPLUS_TRIAL_PROTOCOL_ID_A "CSPPlus-ui-trial-20261008"
