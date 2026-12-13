/* The search frontier, and the cost of a claim from its standing (Research: Relations, measured rows). */
#include "laplace/laplace.h"
#include "check.h"
#include <math.h>
#include <string.h>

/* B can be popped in the same batch as A. A cheaper route via A must
 * propagate through B even if B's expensive outgoing edge ran first. */
static void compare_batches(void){
    enum { S, A, B, C, D, E, N };
    static const int edges[][3] = {
        { S,A,1 }, { S,B,9 }, { A,B,1 }, { B,C,1 }, { C,A,1 },
        { S,D,3 }, { D,C,0 }, { B,B,0 }, { B,E,1 }
    };
    const int ne = (int)(sizeof edges / sizeof edges[0]);
    lp_id ids[N], claims[sizeof edges / sizeof edges[0]];
    double reference[N];
    for (int i = 0; i < N; i++) { lp_id_codepoint('a'+i, &ids[i]); reference[i] = INFINITY; }
    for (int i = 0; i < ne; i++) lp_id_codepoint('0'+i, &claims[i]);
    reference[S] = 0;
    for (int j = 1; j < N; j++)
        for (int k = 0; k < ne; k++) {
            const int *e = edges[k];
            double d = reference[e[0]] + e[2];
            if (d < reference[e[1]]) reference[e[1]] = d;
        }
    for (int width = 1; width <= 16; width *= 2) {
        lp_frontier *f = lp_frontier_new();
        lp_frontier_reach(f, &ids[S], NULL, NULL, 0, 0, 0);
        int pops = 0;
        while (isfinite(lp_frontier_least(f)) && pops <= N * N) {
            lp_reached batch[16]; int n = 0; const lp_reached *next;
            while (n < width && (next = lp_frontier_next(f))) batch[n++] = *next;
            pops += n;
            for (int i = n - 1; i >= 0; i--) {
                for (int k = 0; k < ne; k++) {
                    const int *e = edges[k];
                    if (lp_id_eq(&batch[i].id, &ids[e[0]]))
                        lp_frontier_reach(f, &ids[e[1]], &batch[i].id, &claims[k],
                                          batch[i].cost + e[2], 0, batch[i].hops + 1);
                }
            }
        }
        CHECK(pops <= N * N && isinf(lp_frontier_least(f)), "termination width=%d", width);
        for (int i = 0; i < N; i++) {
            const lp_reached *r = lp_frontier_find(f, &ids[i]);
            CHECK(r && r->cost == reference[i], "width=%d vertex=%d expected=%g actual=%g",
                  width, i, reference[i], r ? r->cost : INFINITY);
        }
        const lp_reached *r = lp_frontier_find(f, &ids[B]);
        CHECK(r && r->hops == 2 && lp_id_eq(&r->from, &ids[A]) && lp_id_eq(&r->claim, &claims[2]),
              "B predecessor and claim width=%d", width);
        lp_frontier_free(f);
    }
}

int main(void){
    compare_batches();
    lp_rating well = { 1774.3, 93.3, 0.06 }, copies = { 1675.1, 247.2, 0.06 };
    CHECK(fabs(lp_confidence(&well, 2) - 0.624) < 0.001, "12 witnesses, 1 contradiction: %g", lp_confidence(&well, 2));
    CHECK(fabs(lp_cost(&well, 2, 0) - 0.472) < 0.001, "its cost: %g", lp_cost(&well, 2, 0));
    CHECK(fabs(lp_cost(&copies, 2, 0) - 1.986) < 0.002, "copies counted once: %g", lp_cost(&copies, 2, 0));
    CHECK(fabs(lp_confidence(&well, 0) - 0.829) < 0.011, "the rating alone: %g", lp_confidence(&well, 0));

    lp_frontier *f = lp_frontier_new(); lp_id id[5000];
    for (uint32_t i = 0; i < 5000; i++) lp_id_codepoint(i + 0x4E00, &id[i]);
    for (uint32_t i = 0; i < 5000; i++) CHECK(lp_frontier_reach(f, &id[i], NULL, NULL, (double)((i * 7919u) % 5000u) + 10, 0, 1), "reach %u", i);
    CHECK(!lp_frontier_reach(f, &id[7], NULL, NULL, 1e9, 0, 2), "a dearer chain is not kept");
    CHECK(lp_frontier_reach(f, &id[7], &id[1], &id[2], 1.5, 0, 2), "a cheaper chain is");
    const lp_reached *r = lp_frontier_next(f);
    CHECK(r && !memcmp(&r->id, &id[7], 16) && r->cost == 1.5 && r->hops == 2 && !memcmp(&r->from, &id[1], 16), "the cheapest comes first");
    CHECK(!lp_frontier_reach(f, &id[7], NULL, NULL, 1.5, 0, 2), "an equal path cannot duplicate work");
    CHECK(lp_frontier_reach(f, &id[7], NULL, NULL, 0.5, 0, 1), "a cheaper path reopens a popped vertex");
    r = lp_frontier_next(f);
    CHECK(r && lp_id_eq(&r->id, &id[7]) && r->cost == 0.5 && r->hops == 1, "reopened path");
    double last = 0; size_t n = 1;
    while ((r = lp_frontier_next(f))) { CHECK(r->cost >= last, "order: %g after %g", r->cost, last); last = r->cost; n++; }
    CHECK(n == 5000 && lp_frontier_count(f) == 5000, "every entity once (%zu)", n);
    lp_frontier_free(f);
    DONE("pull");
}
