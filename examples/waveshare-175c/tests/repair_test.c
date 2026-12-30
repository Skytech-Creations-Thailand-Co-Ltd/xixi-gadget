/*
 * test_repair.c - standalone host unit tests for the forthcoming repair.h
 *
 * Build (from the directory that holds repair.h):
 *   cc -std=c11 -Wall -Wextra -I. -o test_repair test_repair.c
 *
 * API under test:
 *
 *   repair_t r = {0};
 *   bool repair_request(repair_t *r, const uint8_t peer[7], int64_t now_us);
 *   bool repair_pending (repair_t *r, int64_t now_us);
 *   bool repair_confirm (repair_t *r, int64_t now_us);
 *   void  repair_reset   (repair_t *r);
 *
 * Contract exercised here:
 *
 *   1. repair_request() returns false and marks the request pending when
 *      there is no prior approval for that peer.  It never silently
 *      approves, and never approves a peer that was not approved.
 *   2. repair_confirm() converts a live pending request into an approval
 *      that stays bound to the peer of that pending request; it fails when
 *      there is no live pending request.
 *   3. With a live approval for peer P, repair_request() for exactly P
 *      inside the 60 s window returns true exactly once - the approval is
 *      consumed by that request.  The following request returns false again.
 *   4. A request for any other peer is never approved.
 *   5. A pending request expires 60 s after it was raised.
 *   6. repair_reset() cancels a pending request and an approval.
 *
 * Time boundaries are probed with a 1 s margin (59 s / 61 s) so the tests do
 * not depend on whether the implementation treats exactly 60 s as expired
 * (>) or still live (>=).
 */

#include <stdint.h>
#include <stdio.h>

#include "repair.h"

/* ------------------------------------------------------------------ */
/* tiny self-contained harness (no external test framework needed)     */
/* ------------------------------------------------------------------ */

static unsigned long g_checks;
static unsigned long g_failures;
static const char *g_case = "";

#define CHECK_BOOL(actual, expected)                                            \
    do {                                                                        \
        int _a = (actual) ? 1 : 0;                                              \
        int _e = (expected) ? 1 : 0;                                            \
        g_checks++;                                                             \
        if (_a != _e) {                                                        \
            g_failures++;                                                       \
            printf("FAIL %s:%d [%s] %s => %s, expected %s\n", __FILE__,         \
                   __LINE__, g_case, #actual, _a ? "true" : "false",            \
                   _e ? "true" : "false");                                     \
        }                                                                       \
    } while (0)

#define CHECK(cond)                                                             \
    do {                                                                        \
        g_checks++;                                                             \
        if (!(cond)) {                                                          \
            g_failures++;                                                       \
            printf("FAIL %s:%d [%s] %s\n", __FILE__, __LINE__, g_case, #cond);  \
        }                                                                       \
    } while (0)

/* ------------------------------------------------------------------ */
/* fixtures                                                            */
/* ------------------------------------------------------------------ */

#define US_PER_SEC 1000000LL
#define TTL_US (60LL * US_PER_SEC)

#define T0 1700000000000000LL

/* Two distinct 7-byte peer identities; they differ in the last byte. */
static const uint8_t PEER_A[7] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07};
static const uint8_t PEER_B[7] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x08};

/* ------------------------------------------------------------------ */
/* tests                                                               */
/* ------------------------------------------------------------------ */

/* A zeroed struct carries no state: nothing pending, nothing approved. */
static void test_fresh_state_is_empty(void)
{
    repair_t r = {0};

    g_case = "fresh_state_is_empty";
    CHECK_BOOL(repair_pending(&r, T0), false);
}

/* No prior approval -> request is refused and the request is pending. */
static void test_no_silent_approval(void)
{
    repair_t r = {0};

    g_case = "no_silent_approval";
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
    CHECK_BOOL(repair_pending(&r, T0), true);
    /* Still no approval: a second request must not be granted either. */
    CHECK_BOOL(repair_request(&r, PEER_A, T0 + US_PER_SEC), false);
}

/* Confirming nothing must not create an approval out of thin air. */
static void test_confirm_without_pending_fails(void)
{
    repair_t r = {0};

    g_case = "confirm_without_pending_fails";
    CHECK_BOOL(repair_confirm(&r, T0), false);
    /* No approval was conjured, so the request is still refused. */
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
}

/* Confirm a live pending request -> the approval is bound to that peer. */
static void test_confirm_approval_bound_to_peer(void)
{
    repair_t r = {0};

    g_case = "confirm_approval_bound_to_peer";
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
    CHECK_BOOL(repair_pending(&r, T0), true);
    CHECK_BOOL(repair_confirm(&r, T0), true);
    /* The pending request belonged to PEER_A, so PEER_A is now approved. */
    CHECK_BOOL(repair_request(&r, PEER_A, T0 + US_PER_SEC), true);
}

/* An approval is good for exactly one request: consume once. */
static void test_approval_consumed_once(void)
{
    repair_t r = {0};

    g_case = "approval_consumed_once";
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
    CHECK_BOOL(repair_confirm(&r, T0), true);

    /* First request inside the window: granted. */
    CHECK_BOOL(repair_request(&r, PEER_A, T0 + US_PER_SEC), true);
    /* The approval was consumed: the next request is refused again and
     * becomes pending once more. */
    CHECK_BOOL(repair_request(&r, PEER_A, T0 + 2 * US_PER_SEC), false);
    CHECK_BOOL(repair_pending(&r, T0 + 2 * US_PER_SEC), true);
}

/* An approval for PEER_A must never authorise PEER_B. */
static void test_other_peer_never_approved(void)
{
    repair_t r = {0};

    g_case = "other_peer_never_approved";
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
    CHECK_BOOL(repair_confirm(&r, T0), true);

    /* Different peer: refused even though PEER_A is approved and live. */
    CHECK_BOOL(repair_request(&r, PEER_B, T0 + US_PER_SEC), false);
    /* And PEER_B is not silently approved by that refusal. */
    CHECK_BOOL(repair_request(&r, PEER_B, T0 + 2 * US_PER_SEC), false);
}

/* A request for an unknown peer while nothing is approved is refused. */
static void test_unknown_peer_refused(void)
{
    repair_t r = {0};

    g_case = "unknown_peer_refused";
    CHECK_BOOL(repair_request(&r, PEER_B, T0), false);
    CHECK_BOOL(repair_pending(&r, T0), true);
}

/* A pending request lives for 60 s and then expires. */
static void test_pending_expires(void)
{
    repair_t r = {0};

    g_case = "pending_expires";
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
    CHECK_BOOL(repair_pending(&r, T0), true);
    /* Inside the window it is still pending. */
    CHECK_BOOL(repair_pending(&r, T0 + 59 * US_PER_SEC), true);
    /* Past 60 s it is gone. */
    CHECK_BOOL(repair_pending(&r, T0 + 61 * US_PER_SEC), false);
}

/* An expired pending request cannot be turned into an approval. */
static void test_expired_pending_cannot_be_confirmed(void)
{
    repair_t r = {0};

    g_case = "expired_pending_cannot_be_confirmed";
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
    CHECK_BOOL(repair_pending(&r, T0), true);
    /* Past the 60 s lifetime the pending request no longer exists, so it
     * cannot be confirmed and no approval may result from it. */
    CHECK_BOOL(repair_confirm(&r, T0 + 61 * US_PER_SEC), false);
    CHECK_BOOL(repair_request(&r, PEER_A, T0 + 61 * US_PER_SEC), false);
}

/* An approval also stops working after 60 s. */
static void test_approval_expires(void)
{
    repair_t r = {0};

    g_case = "approval_expires";
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
    CHECK_BOOL(repair_confirm(&r, T0), true);
    /* Still inside the window: granted once. */
    CHECK_BOOL(repair_request(&r, PEER_A, T0 + 59 * US_PER_SEC), true);
}

/* Approval used late (after the window) is refused. */
static void test_late_request_refused(void)
{
    repair_t r = {0};

    g_case = "late_request_refused";
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
    CHECK_BOOL(repair_confirm(&r, T0), true);
    /* 61 s after the request/confirm: the approval has expired. */
    CHECK_BOOL(repair_request(&r, PEER_A, T0 + 61 * US_PER_SEC), false);
}

/* repair_reset() cancels a pending request. */
static void test_reset_cancels_pending(void)
{
    repair_t r = {0};

    g_case = "reset_cancels_pending";
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
    CHECK_BOOL(repair_pending(&r, T0), true);

    repair_reset(&r);

    CHECK_BOOL(repair_pending(&r, T0), false);
    /* The cancelled request cannot be confirmed any more. */
    CHECK_BOOL(repair_confirm(&r, T0), false);
    /* And it did not leave an approval behind. */
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
}

/* repair_reset() also drops an existing approval. */
static void test_reset_cancels_approval(void)
{
    repair_t r = {0};

    g_case = "reset_cancels_approval";
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
    CHECK_BOOL(repair_confirm(&r, T0), true);

    repair_reset(&r);

    /* No approval survives the reset. */
    CHECK_BOOL(repair_request(&r, PEER_A, T0 + US_PER_SEC), false);
}

/* After a reset the struct is reusable for a fresh request cycle. */
static void test_reuse_after_reset(void)
{
    repair_t r = {0};

    g_case = "reuse_after_reset";
    CHECK_BOOL(repair_request(&r, PEER_A, T0), false);
    CHECK_BOOL(repair_confirm(&r, T0), true);
    CHECK_BOOL(repair_request(&r, PEER_A, T0 + US_PER_SEC), true);

    repair_reset(&r);

    CHECK_BOOL(repair_request(&r, PEER_B, T0 + 2 * US_PER_SEC), false);
    CHECK_BOOL(repair_pending(&r, T0 + 2 * US_PER_SEC), true);
    CHECK_BOOL(repair_confirm(&r, T0 + 2 * US_PER_SEC), true);
    CHECK_BOOL(repair_request(&r, PEER_B, T0 + 3 * US_PER_SEC), true);
}

/* ------------------------------------------------------------------ */

int main(void)
{
    test_fresh_state_is_empty();
    test_no_silent_approval();
    test_confirm_without_pending_fails();
    test_confirm_approval_bound_to_peer();
    test_approval_consumed_once();
    test_other_peer_never_approved();
    test_unknown_peer_refused();
    test_pending_expires();
    test_expired_pending_cannot_be_confirmed();
    test_approval_expires();
    test_late_request_refused();
    test_reset_cancels_pending();
    test_reset_cancels_approval();
    test_reuse_after_reset();

    printf("%s: %lu checks, %lu failures\n",
           g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
