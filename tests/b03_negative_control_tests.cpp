/*
 * b03_negative_control_tests.cpp — B03 Negative Control Harness
 *
 * Intentionally evaluates one passing check followed by one known-false check
 * under Release optimization (/O2 /UNDEBUG). Must fail with non-zero exit code
 * and report [FAIL] plus executed assertion count.
 */

#include "TestAssert.h"

#include <cstdio>

int main() {
    volatile int lhs = 2 + 2;
    volatile int rhs = 4;
    CSPPLUS_REQUIRE(lhs == rhs);

    volatile int badLhs = 1;
    volatile int badRhs = 2;
    CSPPLUS_REQUIRE_MSG(badLhs == badRhs, "expected B03 negative-control failure");

    std::puts("UNEXPECTED PASS: B03 negative control did not abort on failed requirement!");
    return 0;
}
