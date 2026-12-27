/* Consensus: Glickman's worked Glicko-2 example, the trust-to-deviation mapping, signed trust, and a witness's series
 * solved as one update. */
#include "laplace/laplace.h"
#include "laplace/consensus.h"
#include "check.h"
#include <math.h>
#include <string.h>
#include <errno.h>
#include <float.h>

static int standing_equal(const lp_standing *a, const lp_standing *b){
    return !memcmp(&a->rating, &b->rating, sizeof(double))
        && !memcmp(&a->deviation, &b->deviation, sizeof(double))
        && !memcmp(&a->volatility, &b->volatility, sizeof(double))
        && a->matches == b->matches && a->witnesses == b->witnesses && a->iterations == b->iterations;
}

static lp_series_entry observation(unsigned root, uint64_t games, double wins, double trust){
    lp_id id; lp_id_codepoint(root, &id); return lp_series_observation(id, games, wins, trust);
}

static void relabelled_roots(void){
    lp_series_entry entries[64];
    for(unsigned i=0;i<32;i++){
        uint64_t first=8*(i+1)*17,second=8*(i+1)*100;
        entries[2*i]=observation('a'+i,first,(double)first*(i%9)/8,.3+.1*(i%6));
        entries[2*i+1]=observation('a'+i,second,(double)second*((i*3+1)%9)/8,.6+.05*(i%7));
        entries[2*i].opponent.rating=entries[2*i+1].opponent.rating=1200+19*i;
        entries[2*i].opponent.deviation=entries[2*i+1].opponent.deviation=30+4*i;
    }
    lp_standing expected={0};int ready=lp_series(entries,64,&expected);
    CHECK(ready,"mixed dependence partitions solve before relabeling");
    if(!ready)return;
    for(unsigned pass=0;pass<128;pass++){
        for(unsigned i=0;i<32;i++){
            lp_id root;lp_id_codepoint(0x400+((i*(2*pass+1)+pass)%32),&root);
            entries[2*i].dependence_root=entries[2*i+1].dependence_root=root;
        }
        lp_standing actual={0};
        int equal=lp_series(entries,64,&actual) && standing_equal(&expected,&actual);
        CHECK(equal,"root labels preserve standing bits (pass %u): %.17g/%.17g/%.17g iterations %u versus %.17g/%.17g/%.17g iterations %u",
              pass,actual.rating,actual.deviation,actual.volatility,actual.iterations,
              expected.rating,expected.deviation,expected.volatility,expected.iterations);
        if(!equal)return;
    }
}

static void series_information(void){
    lp_rating prior=lp_rating_stock();
    lp_series_entry entries[]={observation('a',2,1,.8),observation('b',2,1,.8),observation('c',100,100,0)};
    lp_standing expected,actual;lp_series_information information[3];size_t count=99;
    CHECK(lp_series_update(&prior,entries,3,&expected),"reference posterior solves");
    CHECK(lp_series_evaluate(&prior,entries,3,&actual,information,3,&count),"posterior exposes root information");
    CHECK(standing_equal(&expected,&actual) && count==2 && actual.witnesses==count,
          "inspection preserves every standing bit and omits uninformative roots");
    double precision=lp_witness_precision(.8,LP_ATTEST_FLOOR);
    double one=.5/(1+.5/precision),sum=0;
    for(size_t i=0;i<count;i++){
        CHECK(information[i].games==2 && fabs(information[i].information-one)<1e-13,
              "balanced root reports its analytic profile Fisher information");
        sum+=information[i].information;
    }
    CHECK(lp_id_cmp(&information[0].dependence_root,&information[1].dependence_root)<0,
          "root information has canonical ID order");
    double phi=prior.deviation/LP_GLICKO_SCALE,rd=actual.deviation/LP_GLICKO_SCALE;
    CHECK(fabs(1/(rd*rd)-1/(phi*phi+actual.volatility*actual.volatility)-sum)<1e-12,
          "reported information is the actual posterior precision contribution");
    lp_series_entry reverse[]={entries[2],entries[1],entries[0]};
    lp_series_information reordered[3];size_t reordered_count=0;lp_standing reordered_standing;
    CHECK(lp_series_evaluate(&prior,reverse,3,&reordered_standing,reordered,3,&reordered_count)
          && standing_equal(&actual,&reordered_standing) && reordered_count==count,
          "information evaluation retains input permutation invariance");
    for(size_t i=0;i<count;i++)
        CHECK(lp_id_eq(&information[i].dependence_root,&reordered[i].dependence_root)
              && information[i].games==reordered[i].games
              && !memcmp(&information[i].information,&reordered[i].information,sizeof(double)),
              "root information bits and identity are independent of input order");
    entries[1].dependence_root=entries[0].dependence_root;
    CHECK(lp_series_evaluate(&prior,entries,3,&actual,information,3,&count)
          && count==1 && information[0].games==4
          && fabs(information[0].information-1/(1+1/precision))<1e-13
          && information[0].information<sum,
          "copies in one root do not manufacture independent information");
    entries[1].dependence_root=observation('b',0,0,0).dependence_root;
    lp_standing saved=actual;lp_series_information untouched[3];
    memset(information,0xA5,sizeof information);memcpy(untouched,information,sizeof information);count=77;
    CHECK(!lp_series_evaluate(&prior,entries,3,&actual,information,1,&count) && errno==ENOSPC
          && count==2 && standing_equal(&saved,&actual) && !memcmp(information,untouched,sizeof information),
          "insufficient output capacity reports its size without partial results");
    entries[0].trust=NAN;count=77;
    CHECK(!lp_series_evaluate(&prior,entries,3,&actual,information,3,&count) && errno==EINVAL
          && count==77 && standing_equal(&saved,&actual) && !memcmp(information,untouched,sizeof information),
          "invalid evidence leaves all outputs untouched");
    count=77;
    CHECK(lp_series_evaluate(&prior,NULL,0,&actual,NULL,0,&count) && count==0
          && actual.rating==prior.rating && actual.deviation==prior.deviation,
          "empty evidence needs no output storage and retains the prior");
}

static void rooted_series(void){
    series_information();
    relabelled_roots();
    const double trusts[] = {0.5,0.85,0.99};
    const uint64_t counts[] = {1,10,1000,1000000};
    for (size_t t = 0; t < 3; t++) {
        double precision = lp_witness_precision(trusts[t], LP_ATTEST_FLOOR);
        double phi = LP_GLICKO_DEVIATION / LP_GLICKO_SCALE;
        double performance = log((1 + trusts[t]) / (1 - trusts[t]));
        double asymptote = LP_GLICKO_RATING + LP_GLICKO_SCALE * precision * performance / (1 / (phi * phi) + precision);
        double last = LP_GLICKO_RATING, last_rd = LP_GLICKO_DEVIATION + 1; lp_standing out = {0};
        for (size_t c = 0; c < 4; c++) {
            lp_series_entry e = observation('a', counts[c], (double)counts[c], trusts[t]);
            bool ok = lp_series(&e, 1, &out);
            CHECK(ok && isfinite(out.rating) && isfinite(out.deviation) && isfinite(out.volatility),
                  "rooted series t=%g n=%llu converges", trusts[t], (unsigned long long)counts[c]);
            CHECK(out.rating > last && out.rating <= asymptote + 1e-9 && out.deviation < last_rd,
                  "more games approach the joint-posterior ceiling %.9f: %.9f / %.9f", asymptote, out.rating, out.deviation);
            CHECK(out.iterations <= 64 && out.matches == counts[c] && out.witnesses == 1,
                  "series is solved in bounded iterations, not per game");
            printf("series: trust=%.2f roots=1 games=%llu rating=%.9f RD=%.9f iterations=%u limit=%.9f\n",
                   trusts[t], (unsigned long long)counts[c], out.rating, out.deviation, out.iterations, asymptote);
            last = out.rating; last_rd = out.deviation;
        }
        CHECK(fabs(out.rating - asymptote) < 0.05, "million-game result matches the analytical source/prior asymptote");
        lp_series_entry e[2] = {observation('a', 1000000, 1000000, trusts[t]), observation('b', 1000000, 1000000, trusts[t])};
        lp_standing corroborated;
        CHECK(lp_series(e, 2, &corroborated), "independent corroboration solves");
        CHECK(corroborated.rating > asymptote && corroborated.deviation < out.deviation && corroborated.witnesses == 2,
              "independent sources exceed one source's certainty-limited rating ceiling: %.9f > %.9f, RD %.9f < %.9f",
              corroborated.rating, asymptote, corroborated.deviation, out.deviation);
        double independent_limit = LP_GLICKO_RATING + LP_GLICKO_SCALE * 2 * precision * performance / (1 / (phi * phi) + 2 * precision);
        CHECK(fabs(corroborated.rating - independent_limit) < 0.05, "two-root asymptote follows summed independent precision");
        printf("series: trust=%.2f roots=2 games=2000000 rating=%.9f RD=%.9f iterations=%u limit=%.9f\n",
               trusts[t], corroborated.rating, corroborated.deviation, corroborated.iterations, independent_limit);
        if (trusts[t] == .85) {
            /* Independent 28-digit decimal solution of the joint stationary
             * equations and volatility root, using bisection throughout. */
            CHECK(fabs(out.rating - 1832.827344606) < 1e-8 && fabs(out.deviation - 170.547513798) < 1e-8
                  && fabs(corroborated.rating - 1877.652957569) < 1e-8 && fabs(corroborated.deviation - 128.453983205) < 1e-8,
                  "Native matches independently computed decimal reference standings");
        }
    }
    lp_series_entry dependent[] = {observation('a', 1000, 600, .5), observation('a', 10000, 10000, .85)};
    lp_series_entry combined = observation('a', 11000, 10600, .85);
    lp_standing folded, one;
    CHECK(lp_series(dependent, 2, &folded) && lp_series(&combined, 1, &one) && standing_equal(&folded, &one),
          "one dependence root is bit-identical to summed games/wins and maximum trust");
    lp_series_entry entries[] = {observation('a', 1000, 600, .5), observation('b', 17, 4.5, .9),
                               observation('a', 2000, 1500, .85), observation('c', 200, 175, .95)};
    lp_standing expected; CHECK(lp_series(entries, 4, &expected), "mixed source result solves");
    unsigned random = 17;
    for (int pass = 0; pass < 128; pass++) {
        for (size_t i = 3; i > 0; i--) {
            random = random * 1664525u + 1013904223u; size_t j = random % (i + 1);
            lp_series_entry tmp = entries[i]; entries[i] = entries[j]; entries[j] = tmp;
        }
        lp_standing actual;
        CHECK(lp_series(entries, 4, &actual) && standing_equal(&expected, &actual), "permutation %d has identical standing bits", pass);
    }
    lp_series_entry zero = observation('a', 1000000, 1000000, 0); lp_standing out;
    CHECK(lp_series(&zero, 1, &out) && out.rating == LP_GLICKO_RATING && out.deviation == LP_GLICKO_DEVIATION
          && out.volatility == LP_GLICKO_VOLATILITY && out.witnesses == 0, "zero trust carries no information however many games");
    lp_series_entry good[4];
    for (unsigned i = 0; i < 3; i++) good[i] = observation('a' + i, 1000, 1000, .85);
    CHECK(lp_series(good, 3, &expected), "three independent curated sources solve");
    good[3] = observation('z', 1000000, 0, .001);
    CHECK(lp_series(good, 4, &out) && fabs(out.rating - expected.rating) < .01,
          "one low-trust dependence root cannot overwhelm independent corroboration by repeating a million times");
    lp_series_entry hard = observation('a', 1000000, 1000000, 1);
    CHECK(lp_series(&hard, 1, &out) && isfinite(out.rating) && out.rating > LP_GLICKO_RATING, "fully trusted decisive evidence stays finite without a rating clamp");
    lp_standing win = out; hard.wins = 0;
    CHECK(lp_series(&hard, 1, &out) && fabs(win.rating + out.rating - 2 * LP_GLICKO_RATING) < 1e-8
          && fabs(win.deviation - out.deviation) < 1e-8, "affirmation/refutation symmetry: %.17g / %.17g vs %.17g / %.17g",
          win.rating, win.deviation, out.rating, out.deviation);
    lp_standing sentinel = {123,456,.07,89,10,11}; out = sentinel;
    lp_series_entry bad = observation('a', 1, 2, .85);
    CHECK(!lp_series(&bad, 1, &out) && standing_equal(&out, &sentinel), "invalid outcomes do not mutate the output");
    bad.wins = 1; bad.trust = NAN;
    CHECK(!lp_series(&bad, 1, &out) && standing_equal(&out, &sentinel), "NaN trust is rejected");
    bad.trust = -.5;
    CHECK(!lp_series(&bad, 1, &out) && standing_equal(&out, &sentinel), "rooted reliability is validated in [0,1]");
    lp_series_entry inconsistent[] = {observation('a',10,10,.85),observation('a',10,10,.85)};
    inconsistent[1].opponent.rating = 1600; out = sentinel;
    CHECK(!lp_series(inconsistent, 2, &out) && standing_equal(&out, &sentinel),
          "one dependence root cannot silently mix different comparison anchors");
    lp_series_entry wide = observation('a',1000000,1000000,.85); wide.opponent.deviation = DBL_MAX;
    CHECK(lp_series(&wide,1,&out) && out.rating == LP_GLICKO_RATING && out.deviation == LP_GLICKO_DEVIATION,
          "an uninformative comparison contributes no numerical artifact");
    CHECK(lp_series(NULL, 0, &out) && out.rating == LP_GLICKO_RATING && !out.matches && !out.witnesses,
          "an empty witness set is the stock unknown standing");
    CHECK(lp_witness_precision(0,30) == 0 && lp_witness_precision(.1,30) < lp_witness_precision(.5,30)
          && lp_witness_precision(.5,30) < lp_witness_precision(.85,30) && isfinite(lp_witness_precision(1,30)),
          "source certainty increases with trust and always has a nonzero deviation floor");
    /* Large exact-50% and near-50% series (e.g. 500..11827 chess transitions with equal wins and losses) must
     * converge cleanly without stalling on sub-ULP slope quantization plateaus during bracket probing. */
    const uint64_t bal_counts[] = {500, 1000, 5000, 11827};
    const double bal_trusts[] = {0.5, 0.7, 0.85, 1.0};
    for (size_t bc = 0; bc < 4; bc++) {
        for (size_t bt = 0; bt < 4; bt++) {
            uint64_t ng = bal_counts[bc];
            lp_series_entry b1 = observation('a', ng, 0.5 * (double)ng, bal_trusts[bt]);
            CHECK(lp_series(&b1, 1, &out) && fabs(out.rating - LP_GLICKO_RATING) < 1e-9 && out.deviation < LP_GLICKO_DEVIATION,
                  "balanced series n=%llu t=%g converges", (unsigned long long)ng, bal_trusts[bt]);
            lp_series_entry b2[2] = {b1, observation('b', 500, 250.0, 0.85)};
            b2[0].wins = 0.0;
            CHECK(lp_series(b2, 2, &out) && isfinite(out.rating) && out.rating < LP_GLICKO_RATING,
                  "decisive + balanced two-root series n=%llu t=%g converges", (unsigned long long)ng, bal_trusts[bt]);
            /* Three-witness chess transition profile (SubstrateMandate 1.0 + Openings 0.85 + Chess.com 0.70 at 23,500 games) */
            lp_series_entry b3[3] = {
                observation('a', 21, 10.5, 1.0),
                observation('b', 3500, 1750.0, 0.85),
                observation('c', ng + 12000, 0.52137 * (double)(ng + 12000), bal_trusts[bt])
            };
            CHECK(lp_series(b3, 3, &out) && isfinite(out.rating) && isfinite(out.deviation) && isfinite(out.volatility),
                  "three-witness high-precision + high-volume series n=%llu t=%g converges", (unsigned long long)ng, bal_trusts[bt]);
        }
    }
}

/* A stock claim (1500/350) after one witness's series. */
static lp_rating series(double t, uint32_t n, double s){ lp_rating r = lp_rating_stock(); lp_attest_series(&r, t, n, s, LP_ATTEST_FLOOR); return r; }

/* lp_series_attested: one law for every reader of an attestation row. A negative trust reverses the outcomes and
 * weighs |trust|; anything outside the row's domain is refused. */
static void attested_rows(void){
    lp_id root; lp_id_codepoint('a', &root); lp_series_entry e, same;
    CHECK(lp_series_attested(root, 4, 3, 0.8, &e) && e.games == 4 && e.wins == 3 && e.trust == 0.8, "a plain row");
    CHECK(lp_series_attested(root, 4, 3, -0.8, &e) && e.games == 4 && e.wins == 1 && e.trust == 0.8, "negative trust reverses");
    same = lp_series_observation(root, 4, 1, 0.8);
    CHECK(!memcmp(&e.dependence_root, &same.dependence_root, sizeof e.dependence_root) && e.wins == same.wins
          && e.opponent.rating == same.opponent.rating, "the same entry as a direct observation");
    CHECK(!lp_series_attested(root, 0, 0, 0.5, &e), "no games");
    CHECK(!lp_series_attested(root, 2.5, 1, 0.5, &e), "fractional games");
    CHECK(!lp_series_attested(root, 4, 5, 0.5, &e), "more wins than games");
    CHECK(!lp_series_attested(root, 4, -1, 0.5, &e), "negative wins");
    CHECK(!lp_series_attested(root, 4, 2, 1.5, &e), "trust beyond 1");
    CHECK(!lp_series_attested(root, 4, NAN, 0.5, &e), "non-finite wins");
}

/* One testimony law: multiplicity under a trunk, then games/tokens/wins per edge (a record vertex's run is games, a
 * claim said several times in one record is tokens). DAG: 0 -> 1 (x2), 0 -> 2, 1 -> 3 (x3), 2 -> 3. */
typedef struct { size_t from[4], to[4]; uint64_t times[4]; } TinyDag;
static int tiny_edge(void *context, size_t node, size_t *cursor, size_t *child, uint64_t *times){
    const TinyDag *d = context;
    while (*cursor < 4) { size_t k = (*cursor)++; if (d->from[k] == node) { *child = d->to[k]; *times = d->times[k]; return 0; } }
    return 1;
}
static void testimony_law(void){
    TinyDag d = { {0, 0, 1, 2}, {1, 2, 3, 3}, {2, 1, 3, 1} }; double counts[4];
    CHECK(lp_dag_multiplicity(4, tiny_edge, &d, 0, counts), "multiplicity walks");
    CHECK(counts[0] == 1 && counts[1] == 2 && counts[2] == 1 && counts[3] == 7, "3 stands 2x3 + 1 = 7 times (%g)", counts[3]);
    size_t order[4]; double again[4];
    CHECK(lp_dag_order(4, tiny_edge, &d, order) && lp_dag_count(4, tiny_edge, &d, order, 0, again)
          && !memcmp(again, counts, sizeof counts), "order once, count per top: the same counts");
    CHECK(lp_dag_count(4, tiny_edge, &d, order, 1, again) && again[0] == 0 && again[1] == 1 && again[3] == 3, "under 1: 3 stands 3 times");
    size_t rank[4], reach[4], stack[4]; uint8_t mark[4] = {0}; double each[4] = {0};
    for (size_t i = 0; i < 4; i++) rank[order[i]] = i;
    for (size_t top = 0; top < 4; top++) {                        /* under every top, its reach alone: lp_dag_count's counts */
        CHECK(lp_dag_count(4, tiny_edge, &d, order, top, again), "count under %zu", top);
        size_t k = lp_dag_count_reach(4, tiny_edge, &d, order, rank, top, each, mark, reach, stack);
        CHECK(k != (size_t)-1 && !memcmp(each, again, sizeof again), "under %zu its reach counts as the whole DAG does", top);
        for (size_t i = 1; i < k; i++) CHECK(rank[reach[i - 1]] < rank[reach[i]], "the reach in the order's order");
        lp_dag_reach_clear(reach, k, each, mark);
        CHECK(!each[0] && !each[1] && !each[2] && !each[3] && !mark[0] && !mark[1] && !mark[2] && !mark[3], "cleared for the next top");
    }
    CHECK(lp_dag_count_reach(4, tiny_edge, &d, order, rank, 1, each, mark, reach, stack) == 2, "1 reaches itself and 3");
    lp_dag_reach_clear(reach, 2, each, mark);
    uint64_t exact[4];
    CHECK(lp_dag_count_exact(4, tiny_edge, &d, order, 0, exact) && exact[3] == 7 && exact[1] == 2, "exact count: 7");
    TinyDag big = { {0, 0, 1, 2}, {1, 2, 3, 3}, {UINT64_MAX, 1, 2, 1} };
    CHECK(lp_dag_order(4, tiny_edge, &big, order) && !lp_dag_count_exact(4, tiny_edge, &big, order, 0, exact) && errno == EOVERFLOW, "exact overflow refused");
    lp_tally said = {0}, recorded = {0};
    lp_tally_edge(&said, 2, 38, false, LP_OUTCOME_WIN, 0, 5);
    lp_tally_edge(&recorded, 2, 38, true, LP_OUTCOME_WIN, 0, 5);
    CHECK(said.games == 2 && said.tokens == 76 && said.wins == 2, "repeats in a record are tokens");
    CHECK(recorded.games == 76 && recorded.tokens == 76 && recorded.wins == 76, "a stated count is games");
    lp_tally_add(&said, 1, 1, 0.5, 3); lp_tally_add(&said, 1, 1, 0, 0);
    CHECK(said.games == 4 && said.position == 3, "least positive position kept");
    TinyDag cyc = { {0, 1, 2, 3}, {1, 2, 1, 0}, {1, 1, 1, 1} };
    CHECK(!lp_dag_multiplicity(4, tiny_edge, &cyc, 0, counts) && !lp_dag_order(4, tiny_edge, &cyc, order), "a cycle is refused");
    printf("testimony law: ok\n");
}
int main(void){
    rooted_series();
    testimony_law();
    attested_rows();
    /* Glickman, "Example of the Glicko-2 system": 1500/200/0.06 plays 1400/30 (win), 1550/100 (loss),
     * 1700/300 (loss) with tau 0.5, and ends at 1464.06 / 151.52 / 0.05999. */
    lp_rating r = { 1500, 200, 0.06 };
    lp_rating opp[3] = { { 1400, 30, 0.06 }, { 1550, 100, 0.06 }, { 1700, 300, 0.06 } };
    double s[3] = { 1, 0, 0 };
    lp_glicko2(&r, opp, s, 3, 0.5);
    CHECK(fabs(r.rating - 1464.06) < 0.01, "rating %.4f", r.rating);
    CHECK(fabs(r.deviation - 151.52) < 0.01, "deviation %.4f", r.deviation);
    CHECK(fabs(r.volatility - 0.05999) < 0.00001, "volatility %.6f", r.volatility);

    /* Trust t plays with the deviation whose weight g equals |t|; 0.669 is Glicko's unrated 350. */
    CHECK(lp_trust_deviation(1.0) == 0.0, "trust 1 plays with deviation 0");
    CHECK(fabs(lp_trust_deviation(0.9) - 152.6) < 0.5, "trust 0.9 -> %.1f", lp_trust_deviation(0.9));
    CHECK(fabs(lp_trust_deviation(0.669) - 350) < 1, "trust 0.669 -> %.1f", lp_trust_deviation(0.669));
    CHECK(isinf(lp_trust_deviation(0.0)), "trust 0 carries no information");

    /* Signed trust: a loss from a witness at -t equals a win from one at +t; trust 0 changes nothing. */
    lp_rating a = { 1500, 350, 0.06 }, b = a, c = a;
    lp_attest(&a, 0.8, 1.0, 1500, 0.5, 30); lp_attest(&b, -0.8, 0.0, 1500, 0.5, 30); lp_attest(&c, 0.0, 1.0, 1500, 0.5, 30);
    CHECK(a.rating == b.rating && a.deviation == b.deviation, "flip: %.6f vs %.6f", a.rating, b.rating);
    CHECK(c.rating == 1500 && c.deviation == 350, "trust 0 changes nothing");
    CHECK(a.rating > 1500, "a win raises the standing");
    lp_rating lo = { 1500, 350, 0.06 }; lp_attest(&lo, 0.3, 1.0, 1500, 0.5, 30);
    CHECK(lo.rating - 1500 < a.rating - 1500, "low trust moves the standing less");
    /* A witness's series, solved as one update from a stock claim (1500/350), against Python's computation of the same
     * rule: s_eff = 0.5 + t (s - 0.5) against the anchor, the posterior mode by bisection, the deviation from the
     * information, floored by the witness's own trust deviation. */
    lp_rating s1 = series(0.9, 1, 1.0), s30 = series(0.9, 30, 1.0), s1k = series(0.9, 1000, 1.0), s1m = series(0.9, 1000000, 1.0);
    CHECK(fabs(s1.rating - 1663.04) < 0.05 && fabs(s1.deviation - 259.40) < 0.05, "0.9 x1 -> %.2f / %.2f", s1.rating, s1.deviation);
    CHECK(fabs(s30.rating - 1946.43) < 0.05, "0.9 x30 -> %.2f", s30.rating);
    CHECK(fabs(s1k.rating - 2008.88) < 0.05, "0.9 x1000 -> %.2f", s1k.rating);
    CHECK(fabs(s1m.rating - 2011.50) < 0.05 && s1m.rating < 1500 + LP_GLICKO_SCALE * log(0.95 / 0.05), "0.9 x10^6 -> %.2f, under the ceiling 2011.5", s1m.rating);
    CHECK(fabs(s1m.deviation - 152.60) < 0.05 && s1m.deviation == lp_trust_deviation(0.9), "0.9 x10^6 stops at its trust's deviation: %.2f", s1m.deviation);
    CHECK(s30.deviation == s1m.deviation && s1k.deviation == s1m.deviation, "the floor holds however many games");
    lp_rating w1k = series(0.2, 1000, 1.0), w1m = series(0.2, 1000000, 1.0);
    CHECK(fabs(w1k.rating - 1570.36) < 0.05 && w1m.rating < 1500 + LP_GLICKO_SCALE * log(0.6 / 0.4), "0.2 x1000 -> %.2f, ceiling 1570.4", w1k.rating);
    CHECK(w1k.deviation == 350.0 && w1m.deviation == 350.0, "trust 0.2 is noted: no added certainty (%.2f)", w1m.deviation);
    lp_rating t3 = series(0.3, 1000000, 1.0);
    CHECK(t3.deviation >= 350.0 && t3.rating <= 1608.0 && t3.rating > 1607.0, "0.3 x10^6 -> %.2f / %.2f: at most its ceiling 1608, no certainty", t3.rating, t3.deviation);
    /* symmetric: a refuting series mirrors an affirming one about the anchor; a flipped trust is the other's mirror */
    lp_rating rf = series(0.9, 1000000, 0.0), nf = series(-0.9, 1000000, 1.0);
    CHECK(fabs(rf.rating - 988.50) < 0.05 && fabs((rf.rating - 1500) + (s1m.rating - 1500)) < 1e-6 && rf.deviation == s1m.deviation, "refuted -> %.2f", rf.rating);
    CHECK(nf.rating == rf.rating && nf.deviation == rf.deviation, "trust -0.9 affirming = trust 0.9 refuting");
    lp_rating z = series(0.0, 1000, 1.0), z0 = series(0.9, 0, 1.0), dr = series(0.9, 1000, 0.5);
    CHECK(z.rating == 1500 && z.deviation == 350 && z0.rating == 1500 && z0.deviation == 350, "trust 0 or no games changes nothing");
    CHECK(fabs(dr.rating - 1500) < 1e-9, "a drawn series leaves the rating at the anchor (%.6f)", dr.rating);
    /* monotone in games and in trust */
    double last = 1500; int mono = 1;
    for (uint32_t n = 1; n <= 1u << 20; n *= 2) { lp_rating x = series(0.9, n, 1.0); if (!(x.rating > last)) mono = 0; last = x.rating; }
    CHECK(mono, "more games raise an affirmed claim, never past the ceiling");
    last = 1500; double lastd = 351; mono = 1;
    for (int k = 1; k <= 19; k++) { lp_rating x = series(k / 20.0, 1000, 1.0); if (!(x.rating > last) || !(x.deviation <= lastd)) mono = 0; last = x.rating; lastd = x.deviation; }
    CHECK(mono, "higher trust stands higher and no less certain, at equal games");
    /* the per-witness floor: its trust deviation, between 30 and 350 */
    CHECK(fabs(lp_series_floor(0.95, LP_ATTEST_FLOOR) - 103.56) < 0.01 && fabs(lp_series_floor(0.9, LP_ATTEST_FLOOR) - 152.60) < 0.01
          && fabs(lp_series_floor(0.85, LP_ATTEST_FLOOR) - 195.27) < 0.01, "floors %.2f %.2f %.2f", lp_series_floor(0.95, 30), lp_series_floor(0.9, 30), lp_series_floor(0.85, 30));
    CHECK(lp_series_floor(0.669, 30) == 350 && lp_series_floor(0.1, 30) == 350 && lp_series_floor(1.0, 30) == 30 && lp_series_floor(0.999, 30) == 30, "clamped to [30, 350]");
    lp_rating h95 = series(0.95, 1000000, 1.0), h85 = series(0.85, 1000000, 1.0);
    CHECK(h95.deviation == lp_series_floor(0.95, 30) && h85.deviation == lp_series_floor(0.85, 30), "x10^6 stops at RD %.2f (0.95), %.2f (0.85)", h95.deviation, h85.deviation);
    /* certainty beyond one witness comes from others; a series never raises a deviation others took below its floor */
    lp_rating m = s1m; lp_attest_series(&m, 0.95, 1000, 1.0, LP_ATTEST_FLOOR);
    CHECK(m.deviation == lp_series_floor(0.95, 30), "a second, more trusted witness takes 152.6 to %.2f", m.deviation);
    double before = m.deviation; lp_attest_series(&m, 0.9, 1000000, 1.0, LP_ATTEST_FLOOR);
    CHECK(m.deviation == before, "a 0.9 series leaves a deviation of %.2f where it is", m.deviation);
    lp_attest_series(&m, 0.3, 1000000, 0.0, LP_ATTEST_FLOOR);
    CHECK(m.deviation == before && m.rating < 2136.42, "a low-trust refutation moves the rating (%.2f), not the certainty", m.rating);
    /* volatility is left as it was; lp_attest still plays one matchup */
    CHECK(s1m.volatility == LP_GLICKO_VOLATILITY, "volatility unchanged");
    /* The trust classes: the registry's sixteen, in its order; an undeclared label is no class. */
    CHECK(lp_trust_class_count() == 16, "%zu classes", lp_trust_class_count());
    CHECK(!strcmp(lp_trust_class_at(0)->label, "SubstrateMandate") && lp_trust_class_at(0)->prior == 1.0, "the first class is the mandate at 1");
    CHECK(lp_trust_class_named("StandardsDerived") && lp_trust_class_named("StandardsDerived")->prior == 0.95, "StandardsDerived plays at 0.95");
    CHECK(lp_trust_class_named("ToolchainVerification") && lp_trust_class_named("ToolchainVerification")->prior == 0.90, "ToolchainVerification plays at 0.90");
    CHECK(lp_trust_class_named("AcademicCurated")->prior > lp_trust_class_named("UserCuratedResource")->prior, "an academic curation ranks above a user-curated wiki");
    CHECK(lp_trust_class_named("AIModelProbe")->prior > lp_trust_class_named("UserPromptContent")->prior, "a model ranks above a user prompt");
    CHECK(lp_trust_class_named("ResponseContent")->prior < lp_trust_class_named("UserPromptContent")->prior, "Laplace's own output ranks below a user prompt");
    CHECK(lp_trust_class_named("InternalMonologue") && lp_trust_class_named("InternalMonologue")->prior == 0.10
          && lp_trust_class_named("InternalMonologue")->prior < lp_trust_class_named("ResponseContent")->prior,
          "InternalMonologue plays at 0.10, below ResponseContent");
    CHECK(lp_trust_class_named("academiccurated") == NULL && lp_trust_class_named("") == NULL, "an undeclared label is no class");

    /* Witness-allowlist scoped consensus (#1708) & Fisher basis-point shares. */
    {
        lp_id w_a = {{1}}, w_b = {{2}}, w_c = {{3}};
        lp_witness_series ws[2];
        lp_series_attested(w_a, 100.0, 100.0, 0.9, &ws[0].entry); ws[0].witness = w_a; ws[0].trust = 0.9;
        lp_series_attested(w_b, 100.0, 0.0, 0.9, &ws[1].entry);   ws[1].witness = w_b; ws[1].trust = 0.9;

        lp_standing st_all, st_only_a, st_empty;
        lp_authority_scope unscoped = { .scoped = false };
        lp_authority_scope only_a = { .witnesses = &w_a, .witness_count = 1, .scoped = true, .capabilities = LP_CAP_READ, .min_trust = 0.5 };
        lp_authority_scope deny_all = { .witnesses = NULL, .witness_count = 0, .scoped = true };

        CHECK(lp_witness_allowed(&unscoped, &w_c, 0.0), "unscoped allows any witness");
        CHECK(lp_witness_allowed(&only_a, &w_a, 0.9) && !lp_witness_allowed(&only_a, &w_b, 0.9) && !lp_witness_allowed(&only_a, &w_a, 0.2), "allowlist + trust floor");
        CHECK(!lp_witness_allowed(&deny_all, &w_a, 1.0), "empty scoped allowlist denies all");

        CHECK(lp_series_scoped(ws, 2, &unscoped, &st_all) && lp_series_scoped(ws, 2, &only_a, &st_only_a) && lp_series_scoped(ws, 2, &deny_all, &st_empty), "scoped solves");
        CHECK(st_only_a.rating > st_all.rating && st_only_a.matches == 100 && st_empty.matches == 0, "scoped isolation filters opponent testimony");

        const double weights[3] = { 1.0, 1.0, 1.0 };
        const lp_id ids[3] = { w_c, w_a, w_b };
        int32_t bp[3];
        CHECK(lp_fisher_shares_bp(weights, ids, 3, bp), "fisher shares_bp");
        CHECK(bp[0] + bp[1] + bp[2] == 10000 && bp[1] == 3334 && bp[0] == 3333 && bp[2] == 3333,
              "fisher 10000bp conserved with lowest-id tie-break: %d %d %d", bp[0], bp[1], bp[2]);

        CHECK(lp_claim_verdict(1500.0, 350.0, 0) == LP_VERDICT_UNRATED, "verdict unrated");
        CHECK(lp_claim_verdict(1750.0, 150.0, 2) == LP_VERDICT_CONFIRMED, "verdict confirmed");
        CHECK(lp_claim_verdict(1505.0, 200.0, 2) == LP_VERDICT_CONTESTED, "verdict contested");
        CHECK(lp_claim_verdict(1420.0, 220.0, 1) == LP_VERDICT_REFUTED, "verdict refuted");
    }

    /* Slot-rivalry Glicko-2 evaluation: prominence vs functional exclusive slots. */
    {
        lp_id c1 = {{0x10}}, c2 = {{0x20}}, c3 = {{0x30}};
        /* 1. Single-claim / LP_RIVALRY_NONE bit-identity with lp_series_evaluate */
        lp_series_entry e_solo[2] = { observation('a', 42, 42, 0.85), observation('b', 5, 5, 0.70) };
        lp_rivalry_claim rc_solo = { .claim = c1, .first = 0, .count = 2 };
        lp_standing st_ref = {0}, st_riv = {0};
        lp_series_information info_ref[2], info_riv[2];
        size_t n_ref = 0, offs_riv[2] = {0};
        lp_rating stock = lp_rating_stock();
        CHECK(lp_series_evaluate(&stock, e_solo, 2, &st_ref, info_ref, 2, &n_ref), "solo ref");
        CHECK(lp_series_rivalry(&stock, LP_RIVALRY_EXCLUSIVE, &rc_solo, 1, e_solo, 2,
                                &st_riv, info_riv, 2, offs_riv), "solo rivalry");
        CHECK(standing_equal(&st_ref, &st_riv) && offs_riv[1] == n_ref &&
              !memcmp(info_ref, info_riv, n_ref * sizeof(lp_series_information)),
              "uncontested 1-claim slot is bit-identical to lp_series_evaluate");

        /* 2. Prominence rivalry (e.g. [\"dog\", \"eng\", *]): dominant sense vs minor sense both stay > 1500
         *    while separating cleanly, and Fisher attribution covers only direct attesting roots. */
        lp_series_entry e_prom[4] = {
            observation('a', 1, 1, 0.85),   /* c1: OEWN */
            observation('b', 42, 42, 0.85), /* c1: cntlist */
            observation('c', 12, 12, 0.70), /* c1: ConceptNet */
            observation('a', 1, 1, 0.85)    /* c2: OEWN only (minor sense 'andiron') */
        };
        lp_rivalry_claim rc_prom[2] = {
            { .claim = c1, .first = 0, .count = 3 },
            { .claim = c2, .first = 3, .count = 1 }
        };
        lp_standing st_prom[2] = {{0}};
        lp_series_information info_prom[4];
        size_t offs_prom[3] = {0};
        CHECK(lp_series_rivalry(&stock, LP_RIVALRY_PROMINENCE, rc_prom, 2, e_prom, 4,
                                st_prom, info_prom, 4, offs_prom), "prominence rivalry solves");
        CHECK(lp_claim_verdict(st_prom[0].rating, st_prom[0].deviation, st_prom[0].matches) == LP_VERDICT_CONFIRMED &&
              st_prom[0].rating > 1750.0 && st_prom[1].rating > LP_GLICKO_RATING &&
              lp_claim_verdict(st_prom[1].rating, st_prom[1].deviation, st_prom[1].matches) != LP_VERDICT_REFUTED &&
              st_prom[0].rating - st_prom[1].rating > 240.0 &&
              st_prom[0].matches == 55 && st_prom[1].matches == 1,
              "prominence confirms dominant (%.2f) and keeps minor (%.2f > 1500) unrefuted while preserving direct matches",
              st_prom[0].rating, st_prom[1].rating);
        CHECK(offs_prom[0] == 0 && offs_prom[1] == 3 && offs_prom[2] == 4,
              "only direct attesting roots receive Fisher attribution (%zu, %zu)",
              offs_prom[1], offs_prom[2] - offs_prom[1]);

        /* Reversed claim order must produce bit-identical standings. */
        lp_rivalry_claim rc_prom_rev[2] = { rc_prom[1], rc_prom[0] };
        lp_standing st_prom_rev[2] = {{0}};
        CHECK(lp_series_rivalry(&stock, LP_RIVALRY_PROMINENCE, rc_prom_rev, 2, e_prom, 4,
                                st_prom_rev, NULL, 0, NULL) &&
              standing_equal(&st_prom[0], &st_prom_rev[1]) &&
              standing_equal(&st_prom[1], &st_prom_rev[0]),
              "prominence rivalry is bit-identical across claim permutations");

        /* 3. Exclusive functional rivalry (e.g. [France, capital, Paris] vs [France, capital, Lyon]):
         *    4 curated witnesses on Paris refute 1 noisy witness on Lyon; 1v1 tie is CONTESTED (1500.0). */
        lp_series_entry e_excl[5] = {
            observation('a', 3, 3, 0.85),
            observation('b', 3, 3, 0.85),
            observation('c', 2, 2, 0.70),
            observation('d', 2, 2, 0.70),
            observation('z', 1, 1, 0.60)
        };
        lp_rivalry_claim rc_excl[2] = {
            { .claim = c1, .first = 0, .count = 4 },
            { .claim = c2, .first = 4, .count = 1 }
        };
        lp_standing st_excl[2] = {{0}};
        CHECK(lp_series_rivalry(&stock, LP_RIVALRY_EXCLUSIVE, rc_excl, 2, e_excl, 5,
                                st_excl, NULL, 0, NULL), "exclusive rivalry solves");
        CHECK(fabs(st_excl[0].rating + st_excl[1].rating - 2.0 * LP_GLICKO_RATING) < 1e-8 &&
              lp_claim_verdict(st_excl[0].rating, st_excl[0].deviation, st_excl[0].matches) == LP_VERDICT_CONFIRMED &&
              lp_claim_verdict(st_excl[1].rating, st_excl[1].deviation, st_excl[1].matches) == LP_VERDICT_REFUTED,
              "4 curated roots confirm winner (%.2f/RD=%.2f) and refute 1-root rival (%.2f/RD=%.2f) symmetrically",
              st_excl[0].rating, st_excl[0].deviation, st_excl[1].rating, st_excl[1].deviation);

        /* Balanced 1v1 dispute between equal-trust roots settles at exact 1500 CONTESTED. */
        lp_series_entry e_tie[2] = { observation('a', 5, 5, 0.85), observation('b', 5, 5, 0.85) };
        lp_rivalry_claim rc_tie[2] = {
            { .claim = c1, .first = 0, .count = 1 },
            { .claim = c3, .first = 1, .count = 1 }
        };
        lp_standing st_tie[2] = {{0}};
        CHECK(lp_series_rivalry(&stock, LP_RIVALRY_EXCLUSIVE, rc_tie, 2, e_tie, 2,
                                st_tie, NULL, 0, NULL) &&
              fabs(st_tie[0].rating - LP_GLICKO_RATING) < 1e-9 &&
              fabs(st_tie[1].rating - LP_GLICKO_RATING) < 1e-9 &&
              lp_claim_verdict(st_tie[0].rating, st_tie[0].deviation, st_tie[0].matches) == LP_VERDICT_CONTESTED,
              "balanced 1v1 exclusive rivalry settles at 1500 CONTESTED (%.6f, %.6f)",
              st_tie[0].rating, st_tie[1].rating);

        /* Single low-trust source spamming 1,000,000 rival games cannot overturn 3 curated sources. */
        lp_series_entry e_spam[4] = {
            observation('a', 10, 10, 0.85),
            observation('b', 10, 10, 0.85),
            observation('c', 10, 10, 0.85),
            observation('z', 1000000, 1000000, 0.05)
        };
        lp_rivalry_claim rc_spam[2] = {
            { .claim = c1, .first = 0, .count = 3 },
            { .claim = c2, .first = 3, .count = 1 }
        };
        lp_standing st_spam[2] = {{0}};
        CHECK(lp_series_rivalry(&stock, LP_RIVALRY_EXCLUSIVE, rc_spam, 2, e_spam, 4,
                                st_spam, NULL, 0, NULL) &&
              st_spam[0].rating > 1850.0 && st_spam[1].rating < 1150.0,
              "per-root 1/omega^2 saturation blocks million-game low-trust rival spam (%.2f vs %.2f)",
              st_spam[0].rating, st_spam[1].rating);

        /* 4. Pairwise 4-way taxonomic competition (synonym side=1, antonym side=2, X<Y side=3, Y<X side=4):
         *    Allied converse claims [dog, hypernym, mammal] and [mammal, hyponym, dog] share side=3 and never
         *    penalize each other, while jointly refuting noisy [dog, antonym, mammal] (side=2) and cyclic
         *    [mammal, hypernym, dog] (side=4). */
        lp_id c4 = {{0x40}};
        lp_series_entry e_tax[4] = {
            observation('a', 3, 3, 0.85), /* c1: [dog, hypernym, mammal] (side 3) */
            observation('b', 3, 3, 0.85), /* c2: [mammal, hyponym, dog]  (side 3 ally!) */
            observation('x', 1, 1, 0.60), /* c3: [dog, antonym, mammal]  (side 2 rival) */
            observation('y', 1, 1, 0.60)  /* c4: [mammal, hypernym, dog] (side 4 cyclic rival) */
        };
        lp_rivalry_claim rc_tax[4] = {
            { .claim = c1, .first = 0, .count = 1, .side = 3 },
            { .claim = c2, .first = 1, .count = 1, .side = 3 },
            { .claim = c3, .first = 2, .count = 1, .side = 2 },
            { .claim = c4, .first = 3, .count = 1, .side = 4 }
        };
        lp_standing st_tax[4] = {{0}};
        CHECK(lp_series_rivalry(&stock, LP_RIVALRY_EXCLUSIVE, rc_tax, 4, e_tax, 4,
                                st_tax, NULL, 0, NULL), "4-way taxonomic rivalry solves");
        CHECK(st_tax[0].rating > 1650.0 && standing_equal(&st_tax[0], &st_tax[1]) &&
              lp_claim_verdict(st_tax[2].rating, st_tax[2].deviation, st_tax[2].matches) == LP_VERDICT_REFUTED &&
              lp_claim_verdict(st_tax[3].rating, st_tax[3].deviation, st_tax[3].matches) == LP_VERDICT_REFUTED,
              "converse hypernym/hyponym allies stand at %.2f while refuting antonym (%.2f) and cycle (%.2f)",
              st_tax[0].rating, st_tax[2].rating, st_tax[3].rating);
    }
    DONE("consensus");
}
